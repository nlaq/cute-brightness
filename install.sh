#!/usr/bin/env bash
# Builds and installs cute-brightness against the installed
# CutefishToolkit (and CutefishClients when present), then enables it
# as a systemd *user* service so it starts with the graphical session
# and puts its icon in the top bar. Nothing upstream is patched or
# rebuilt -- no window, no .desktop launcher, no installed icons: the
# binary is the only thing installed, plus its D-Bus interface doc and
# the (uninstalled-by-default) service template under share/.
#
# Run on the Cutefish machine itself; this host (macOS) has no toolkit,
# Wayland compositor or D-Bus to build against.
set -euo pipefail
cd "$(dirname "$0")"

prefix="${PREFIX:-/usr/local}"
build_dir="${BUILD_DIR:-build}"
unit_dir="${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user"

cmake -S . -B "$build_dir" -DCMAKE_INSTALL_PREFIX="$prefix"
cmake --build "$build_dir" -j"$(nproc 2>/dev/null || echo 2)"
cmake --install "$build_dir"

# The service is per-user: copy the rendered template (with this
# prefix's binary path in it) into ~/.config/systemd/user/ and enable
# it. No root, no system unit, nothing in /etc.
mkdir -p "$unit_dir"
cp "$build_dir/cute-brightness.service" "$unit_dir/cute-brightness.service"
if command -v systemctl >/dev/null 2>&1; then
    systemctl --user daemon-reload
    systemctl --user enable --now cute-brightness.service
    echo "cute-brightness.service enabled (starts with the graphical session)."
else
    echo "systemctl not found; start it by hand:"
    echo "  $prefix/bin/cute-brightness"
fi

echo
echo "Installed. The icon appears in the top bar."
echo "Toggle from the shell:"
echo "  cute-brightness --enable / --disable / --toggle / --popup"
echo "Stop it:  systemctl --user stop cute-brightness"
echo "Disable autostart:  systemctl --user disable --now cute-brightness"
