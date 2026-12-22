# cute-brightness — auto brightness

Ambient-light auto brightness for Cutefish, as a **top-bar item only**.

There is no app window, no `.desktop` launcher and no installed icon.
The app puts one sun glyph in the menu bar (a `ui::StatusItem`), tinted
with the bar's own foreground colour and plated while on — exactly how
the compositor's own widgets look — and starts itself with the session
as a systemd **user** service. Press the icon for the toggle.

Built only on already-installed pieces: it links the installed
CutefishToolkit (and CutefishClients when present), and talks D-Bus to
the already-running cutefish-services and to iio-sensor-proxy. Nothing
in cutefish-core, cutefish-framework, settings or the compositor is
rebuilt or patched.

## The top-bar widget

- One `StatusItem` (`src/status_icon.{h,cpp}`), identifier
  `cute-brightness`, width 28 logical px, drawn from the compositor's
  own `brightness.svg` artwork registered as a toolkit glyph
  (`Icon::registerGlyph`) — a string compiled into the binary, so no
  icon file is installed and nothing is looked up in the icon theme.
- **Appearance follows the bar.** The glyph is tinted with
  `StatusItem::foregroundColor()` (the colour the bar draws its own
  text and symbols in) and repaints on `onAppearanceChanged`, so it
  tracks a dark bar, a light wallpaper and theme changes like every
  other widget. While on, the same plate the shell draws behind a
  checked item is drawn behind the glyph (height − 8, white 51 on a
  dark bar, black 26 on a light one); while its popup is open the bar
  draws that plate itself. When there is nothing to follow (no sensor,
  or no display cutefish-services can drive) the glyph is dimmed; while
  a manual brightness is being held it is faded a little.
- **Primary press** opens a small popup panel hanging under the item
  (a grabbing `Window` popup of the item window, `popupPlacement(6)`):
  the Switch, a manual brightness slider and the live status ("Room
  light: 120 lux", plus a note while your own setting is being kept).
  Moving the slider anchors the current brightness as the manual value.
  Pressing the icon again, or anywhere else, closes it.
- **Secondary press** opens a plain `ui::Menu` with the same toggle
  (checked while on).

On a compositor without status items the item is never shown; the
app still serves D-Bus (see below), so `--enable/--disable` keep
working.

## Starting itself on login

A systemd user service (`share/cute-brightness.service.in`, rendered
with the install prefix at build time):

```sh
./install.sh            # builds, installs, copies the unit to
                        # ~/.config/systemd/user/ and enables it
systemctl --user status cute-brightness
systemctl --user stop cute-brightness      # or: disable to never start again
```

No root, no system unit, no `/etc`, no `.desktop` autostart entry.
The unit is `PartOf=graphical-session.target`, `Restart=on-failure`,
and needs no privileges: cutefish-services writes the backlight over
logind, and the sensor is read over the system bus.

## What it talks to

| Bus | Peer | Use |
|-----|------|-----|
| session | `org.cutefish.Services.Brightness` (`/org/cutefish/Services/Brightness`) | display list, current percent, `setDisplayBrightness(percent)` |
| system | `net.hadess.SensorProxy` (`/net/hadess/SensorProxy`) | lux (ClaimLight/ReleaseLight); falls back to an IIO illuminance device |
| session | `org.cutefish.AutoBrightness` (its own, see below) | the toggle, for other clients |

`share/org.cutefish.AutoBrightness.xml` documents its own object:
`setEnabled(b)`, properties `enabled/available/lux/yielded`, signals
for each, plus `activate(s)/hide(s)` (toggle/close the popup; the
token is unused).

## How brightness follows light

The logic is unchanged from the window version; only the face moved.

- **Curve** from asahi-brightnessd: 25% in darkness, 40% at 100 lux,
  100% at 1000 lux (`AutoBrightness::percentForLux`).
- **Smoothing**: the lux is smoothed exponentially (1/16 per tick) and
  the percent itself walks toward the curve in ≥1% steps, 4×/sec. The
  manager's own 250 ms gamma fade stretches each step, so the panel
  only ever drifts — imperceptible, and indistinguishable from a user
  dragging the slider.
- **Manual override yields**: any brightness the manager reports that
  this app did not send (slider, hotkey, brightnessctl) is left alone
  until the ambient light shifts by at least 5 lux *and* moves at least 40%
  relative to the last manual value, sustained continuously for more than
  10 seconds. A brief dip back inside that band restarts the clock, so a
  passing shadow or a hand over the sensor never steals the setting back;
  the manual value is also released at the next login (service restart).
  The manager emits its target percent immediately, so a coarse scale's
  off-by-one is still recognised as ours.
- **Never blocks the loop**: display reads are `callAsync` (a blocking
  `call` inside a signal handler would freeze the app for up to 25 s),
  and proxy timeouts are 2 s. One timer, no threads.
- Keyboard backlight is deliberately out of scope (the shell already
  drives it through UPower).

## From the shell

```
cute-brightness --enable     # on (talks to the running item, else persists)
cute-brightness --disable    # off
cute-brightness --toggle     # flip (hotkey-friendly)
cute-brightness --popup      # open the top-bar popup
cute-brightness              # second launch: opens the popup too
```

State lives in `~/.config/cutefish/cute-brightness.conf`
(`AutoBrightness/Enabled`), this app's own file — not services.conf.

### Apple Silicon (Asahi) machines: illuminance can look alive while uncalibrated

On Asahi, `aop-sensors-als` (the IIO fallback this app polls -- that
driver exposes only `in_illuminance_raw`, no `_input`/`_scale`, because
the calibration is applied in the AOP firmware; this app's fallback
reads `_raw * _scale` for such drivers) can report plausible-looking lux even
without the per-unit factory calibration (`/lib/firmware/apple/aop-als-cal.bin`,
extracted from the machine's own macOS install with
`juicecultus/asahi-auto-brightness`'s `extract-als-cal.py`, then copied
there + initramfs rebuild + reboot; the Asahi fairydust `aop_als` driver
is what consumes it). Neither that daemon nor this app reads the file --
but `asahi-brightnessd` refuses to run without it, because uncalibrated
readings can't be trusted even when non-zero.

cute-brightness deliberately does **not** gate on the file: it consumes
whatever lux the driver (or iio-sensor-proxy) reports. So on an
uncalibrated Mac the top-bar item will happily "work" -- just on wrong
lux. Install the calibration file for readings you can actually trust.
On non-Apple hardware this whole section is irrelevant.


## Build

On the Cutefish machine (needs the installed CutefishToolkit):

```sh
./install.sh            # PREFIX=… overrides /usr/local
# or by hand:
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=/usr/local
cmake --build build -j
cmake --install build   # binary + D-Bus doc + service template under share/
```

This host (macOS) has no toolkit/compositor/D-Bus, so the build there
is not possible; the sources are checked against the upstream headers
instead. `--headless` runs with no compositor (tests) and still serves
D-Bus.

## Fedora / COPR

`specs/cute-brightness.spec` plus `.copr/Makefile` build this through
Fedora COPR (build method **SCM → make_srpm**, spec
`specs/cute-brightness.spec`), the same pattern as cute-browser:
`make-tarball.sh` produces `cute-brightness-1.0.tar.gz` in the repo
root, `rpmbuild -bs` makes the src.rpm, and COPR builds it per Fedora
release.

The toolkit comes from the same COPR project as the other Cutefish
components: the spec just `BuildRequires: cutefish-toolkit-devel`
(libraries via the usual Fedora `-devel` packages) and
`Requires: cutefish-toolkit`. With that repo enabled,
`dnf install cute-brightness` works.

The package installs the binary, the D-Bus interface doc and the
rendered systemd *user* unit under `/usr/share/cute-brightness/`
(template only -- enable it per user, see "Starting itself on
login"). There is still no `.desktop` and no icon.

## Upstream notes that shaped this

- Cutefish is the C++20/Skia rewrite (`cutefishos/cutefish-*`): own
  toolkit, no Qt. Top-bar widgets live in cutefish-compositor
  `src/shell/menubar/`; external items arrive through
  `cutefish_status_item_v1` and the toolkit's `ui::StatusItem` client.
- `StatusItem::foregroundColor()` is "the colour the bar draws its own
  text and symbols in" — the supported way for an external item to
  follow the bar. The shell's `BarIcon` tints monochrome SVGs the same
  way, and `BarItem`'s plate is what a checked widget looks like.
- Display writes go through cutefish-services'
  `org.cutefish.Services.Brightness` (logind `SetBrightness`), never
  sysfs, so fades, DDC and the shell OSD stay truthful.
- Settings has no plugin API (compile-time page registrations), which
  is why the toggle lives here, not in a Display page.
