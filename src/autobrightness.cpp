#include "autobrightness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <utility>

#include "base/file.h"
#include "base/paths.h"
#include "base/strings.h"

using namespace std::chrono_literals;
using namespace cutefish::base;
namespace fs = std::filesystem;

// One adjustment four times a second; the manager's 250 ms fade stretches
// each step, so the panel only ever drifts.
static constexpr std::chrono::milliseconds kActiveInterval = 250ms;
// The IIO fallback has no push channel, so it is polled once a second.
static constexpr std::chrono::milliseconds kPollInterval = 1s;
// Below this the target equals what is shown; stepping is skipped.
static constexpr double kDeadbandPercent = 1.0;
// Clamp learned offset so extreme adjustments stay recoverable.
static constexpr double kMaxOffset = 60.0;
// Safe minimum hardware floor when auto-brightness is active.
static constexpr int kMinAutoPercent = 2;

static constexpr const char *kBrightnessService = "org.cutefish.Services";
static constexpr const char *kBrightnessPath = "/org/cutefish/Services/Brightness";
static constexpr const char *kBrightnessInterface = "org.cutefish.Services.Brightness";

static constexpr const char *kSensorService = "net.hadess.SensorProxy";
static constexpr const char *kSensorPath = "/net/hadess/SensorProxy";
static constexpr const char *kSensorInterface = "net.hadess.SensorProxy";

static constexpr const char *kOwnPath = "/org/cutefish/AutoBrightness";
static constexpr const char *kOwnInterface = "org.cutefish.AutoBrightness";

struct CurvePoint
{
    double lux;
    int percent;
};

// MacBook-like perceptual luminance curve for linear/sysfs backlights:
// ~4% in pitch darkness, ~22% in a typical 100-lux room, 100% in bright sun.
static constexpr CurvePoint kScreenCurve[] = {
    {0, 4},    {1, 6},    {5, 9},    {20, 13},  {50, 17},
    {100, 22}, {200, 35}, {400, 55}, {700, 80}, {1000, 100},
};

int AutoBrightness::basePercentForLux(double lux)
{
    if (!std::isfinite(lux) || lux <= kScreenCurve[0].lux)
        return kScreenCurve[0].percent;
    const int last = int(std::size(kScreenCurve)) - 1;
    if (lux >= kScreenCurve[last].lux)
        return kScreenCurve[last].percent;
    for (int i = 1; i <= last; ++i) {
        if (lux <= kScreenCurve[i].lux) {
            const CurvePoint &lo = kScreenCurve[i - 1];
            const CurvePoint &hi = kScreenCurve[i];
            const double t = (lux - lo.lux) / (hi.lux - lo.lux);
            return int(std::lround(lo.percent + t * (hi.percent - lo.percent)));
        }
    }
    return kScreenCurve[last].percent;
}

int AutoBrightness::targetPercentForLux(double lux) const
{
    const double base = double(basePercentForLux(lux));
    double effectiveOffset = m_offsetPercent;

    // Taper the offset near full sun (above 700 lux) so bright outdoor light
    // can still reach 100% even if the user prefers a dimmer indoor screen.
    if (effectiveOffset < 0.0 && lux > 700.0) {
        const double fade = std::clamp((1000.0 - lux) / 300.0, 0.0, 1.0);
        effectiveOffset *= fade;
    }

    const int adjusted = int(std::lround(base + effectiveOffset));
    return std::clamp(adjusted, kMinAutoPercent, 100);
}

static std::optional<double> parseLux(const std::string &text)
{
    const auto value = strings::toDouble(strings::trimmed(text));
    return value && std::isfinite(*value) && *value >= 0 ? value : std::nullopt;
}

AutoBrightness::AutoBrightness()
    : m_settings(paths::cutefishConfig("cute-brightness"))
    , m_session(dbus::Connection::session())
    , m_system(dbus::Connection::system())
    , m_brightness(m_session, kBrightnessService, kBrightnessPath, kBrightnessInterface)
    , m_sensorProxy(m_system, kSensorService, kSensorPath, kSensorInterface)
{
    m_brightness.setTimeout(std::chrono::seconds(2));
    m_sensorProxy.setTimeout(std::chrono::seconds(2));
    m_enabled = m_settings.boolValue("AutoBrightness/Enabled", false);
    m_offsetPercent = std::clamp(
            double(m_settings.intValue("AutoBrightness/Offset", 0)),
            -kMaxOffset, kMaxOffset);
}

void AutoBrightness::start()
{
    if (m_session) {
        m_brightnessWatch = m_session->watchName(kBrightnessService, [this](const std::string &owner) {
            m_displays.clear();
            m_lastSent.clear();
            m_currentPercent.reset();
            if (!owner.empty()) {
                refreshDisplays();
                discoverSensor();
            }
            updateAvailable();
        });
        m_displaysChanged = m_brightness.onSignal("displaysChanged", [this](const dbus::Message &) {
            m_lastSent.clear();
            m_currentPercent.reset();
            refreshDisplays();
        });
        // Any brightness change not sent by us is a manual adjustment from the user
        // (brightness keys, system slider, brightnessctl) -- learn from it.
        m_displayBrightnessChanged =
                m_brightness.onSignal("displayBrightnessChanged", [this](const dbus::Message &message) {
                    std::string display;
                    int32_t value = 0;
                    if (!message.read(display, value))
                        return;
                    const auto sent = m_lastSent.find(display);
                    if (sent != m_lastSent.end() && sent->second == value)
                        return;
                    if (sent != m_lastSent.end() && std::abs(sent->second - value) <= 1) {
                        m_lastSent[display] = value;
                        return;
                    }
                    m_lastSent.erase(display);
                    m_currentPercent = value;
                    percentChanged.emit(value);
                    if (m_enabled)
                        learnOffsetForPercent(value);
                });
    }

    if (m_system) {
        m_sensorWatch = m_system->watchName(kSensorService, [this](const std::string &owner) {
            if (owner.empty()) {
                m_sensorAvailable = false;
                m_proxyLux.reset();
                if (m_claimed)
                    releaseLight();
                discoverSensor();
                return;
            }
            m_sensorLoad = m_sensorProxy.getAllAsync([this](const dbus::Reply &reply) {
                if (const auto values = reply.value<dbus::VariantMap>())
                    readSensorProxy(*values);
                if (m_enabled)
                    claimLight();
                discoverSensor();
            });
        });
        m_sensorPropertiesChanged = m_sensorProxy.onPropertiesChanged(
                [this](const dbus::VariantMap &changed, const std::vector<std::string> &) {
                    readSensorProxy(changed);
                    tick();
                });
    }
    discoverSensor();

    m_timer.setSingleShot(false);
    m_timer.onTimeout = [this] { tick(); };
    if (m_enabled)
        armTimer(kActiveInterval);
}

AutoBrightness::~AutoBrightness()
{
    if (m_claimed)
        releaseLight();
}

bool AutoBrightness::publish()
{
    if (!m_session)
        return false;
    m_object = std::make_unique<dbus::Object>(m_session, kOwnPath, kOwnInterface);
    dbus::Object &object = *m_object;
    object.addProperty("enabled", [this] { return enabled(); });
    object.addProperty("available", [this] { return available(); });
    object.addProperty("lux", [this] { return lux(); });
    object.addProperty("offset", [this] { return offset(); });
    object.addMethod("setEnabled", [this](bool value) { setEnabled(value); }, {{"enabled"}, {}});
    object.addMethod("resetOffset", [this]() { resetOffset(); }, {{}, {}});
    object.addMethod("activate", [this](const std::string &token) {
        if (onActivate)
            onActivate(token);
    }, {{"token"}, {}});
    object.addMethod("hide", [this](const std::string &token) {
        if (onHide)
            onHide(token);
    }, {{"token"}, {}});
    object.addSignal("enabledChanged", "b", {"enabled"});
    object.addSignal("availableChanged", "b", {"available"});
    object.addSignal("luxChanged", "d", {"lux"});
    object.addSignal("offsetChanged", "i", {"offset"});

    const bool ok = object.publish();
    updateAvailable();
    return ok;
}

bool AutoBrightness::available()
{
    return m_sensorAvailable && !m_displays.empty();
}

void AutoBrightness::setEnabled(bool enabled)
{
    if (enabled == m_enabled)
        return;
    m_enabled = enabled;
    m_settings.setValue("AutoBrightness/Enabled", enabled);
    m_settings.sync();
    m_pendingOffsetPercent.reset();
    m_currentPercent.reset();
    enabledChanged.emit(enabled);
    if (m_object)
        m_object->emitSignal("enabledChanged", enabled);
    if (enabled) {
        claimLight();
        tick();
        armTimer(kActiveInterval);
    } else {
        releaseLight();
        m_timer.stop();
        const std::vector<std::string> targets = targetDisplays(m_displays);
        if (!targets.empty())
            seedPercent(targets.front(), std::nullopt);
    }
}

void AutoBrightness::resetOffset()
{
    m_pendingOffsetPercent.reset();
    if (std::lround(m_offsetPercent) == 0) {
        m_offsetPercent = 0.0;
        return;
    }
    m_offsetPercent = 0.0;
    m_settings.setValue("AutoBrightness/Offset", 0);
    m_settings.sync();
    offsetChanged.emit(0);
    if (m_object)
        m_object->emitSignal("offsetChanged", int32_t(0));
    if (m_enabled)
        step();
}

void AutoBrightness::learnOffsetForPercent(int targetPercent)
{
    if (!m_smoothedLux) {
        m_pendingOffsetPercent = targetPercent;
        return;
    }
    m_pendingOffsetPercent.reset();
    const int base = basePercentForLux(*m_smoothedLux);
    const double newOffset = std::clamp(double(targetPercent - base), -kMaxOffset, kMaxOffset);
    const int oldRounded = int(std::lround(m_offsetPercent));
    const int newRounded = int(std::lround(newOffset));
    m_offsetPercent = newOffset;
    if (oldRounded != newRounded) {
        m_settings.setValue("AutoBrightness/Offset", newRounded);
        m_settings.sync();
        offsetChanged.emit(newRounded);
        if (m_object)
            m_object->emitSignal("offsetChanged", int32_t(newRounded));
    }
}

void AutoBrightness::setManualPercent(int percent)
{
    const int clamped = std::clamp(percent, 0, 100);
    const std::vector<std::string> displays = targetDisplays(m_displays);
    if (displays.empty())
        return;
    for (const std::string &display : displays) {
        requestBrightness(display, clamped);
        m_lastSent[display] = clamped;
    }
    m_currentPercent = clamped;
    percentChanged.emit(clamped);
    if (m_enabled)
        learnOffsetForPercent(clamped);
}

void AutoBrightness::refreshDisplays()
{
    m_displaysLoad = m_brightness.callAsync("displays", [this](const dbus::Reply &reply) {
        m_displays = reply.value<std::vector<std::string>>().value_or(std::vector<std::string>{});
        updateAvailable();
        const std::vector<std::string> targets = targetDisplays(m_displays);
        if (!targets.empty() && !m_currentPercent) {
            std::optional<int> fallback = m_smoothedLux
                    ? std::optional<int>(targetPercentForLux(*m_smoothedLux))
                    : std::nullopt;
            seedPercent(targets.front(), fallback);
        }
        tick();
    });
}

void AutoBrightness::seedPercent(const std::string &display, std::optional<int> fallbackTarget)
{
    if (m_seeding)
        return;
    m_seeding = true;
    m_seedLoad = m_brightness.callAsync("displayBrightness", [this, fallbackTarget](const dbus::Reply &reply) {
        m_seeding = false;
        if (m_currentPercent)
            return;
        const int shown = reply.value<int32_t>().value_or(-1);
        if (shown >= 0) {
            m_currentPercent = shown;
            percentChanged.emit(shown);
        } else if (fallbackTarget) {
            m_currentPercent = *fallbackTarget;
            percentChanged.emit(*fallbackTarget);
        }
        if (m_enabled && m_currentPercent)
            step();
    }, display);
}

void AutoBrightness::requestBrightness(const std::string &display, int percent)
{
    m_brightness.send("setDisplayBrightness", display, int32_t(percent));
}

std::vector<std::string> AutoBrightness::targetDisplays(const std::vector<std::string> &all) const
{
    std::vector<std::string> internal;
    for (const std::string &connector : all) {
        if (strings::contains(connector, "-eDP") || strings::contains(connector, "-LVDS")
            || strings::contains(connector, "-DSI"))
            internal.push_back(connector);
    }
    return internal.empty() ? all : internal;
}

void AutoBrightness::updateAvailable()
{
    const bool now = available();
    if (now == m_available)
        return;
    m_available = now;
    availableChanged.emit(now);
    if (m_object)
        m_object->emitSignal("availableChanged", now);
}

void AutoBrightness::readSensorProxy(const dbus::VariantMap &values)
{
    if (const auto it = values.find("HasAmbientLight"); it != values.end())
        m_sensorAvailable = it->second.value<bool>(false);
    if (const auto it = values.find("LightLevelUnit"); it != values.end())
        m_sensorUnit = it->second.value<std::string>();
    if (const auto it = values.find("LightLevel"); it != values.end()) {
        const double level = it->second.value<double>(-1.0);
        if (level >= 0 && (m_sensorUnit.empty() || m_sensorUnit == "lux"))
            m_proxyLux = level;
    }
    if (m_sensorAvailable)
        m_source = Source::SensorProxy;
    updateAvailable();
}

void AutoBrightness::claimLight()
{
    if (!m_enabled || m_claimed || !m_system || !m_sensorAvailable)
        return;
    m_sensorProxy.send("ClaimLight");
    m_claimed = true;
}

void AutoBrightness::releaseLight()
{
    if (!m_claimed)
        return;
    m_claimed = false;
    m_sensorProxy.send("ReleaseLight");
}

void AutoBrightness::discoverSensor()
{
    if (m_sensorAvailable) {
        m_source = Source::SensorProxy;
        m_smoothedLux = m_proxyLux;
        if (m_smoothedLux && m_pendingOffsetPercent)
            learnOffsetForPercent(*m_pendingOffsetPercent);
    } else {
        discoverIio();
    }
    if (m_enabled && m_source != Source::None)
        tick();
    updateAvailable();
}

void AutoBrightness::discoverIio()
{
    m_iioDir.clear();
    std::error_code error;
    for (const fs::directory_entry &entry : fs::directory_iterator("/sys/bus/iio/devices", error)) {
        const std::string name = file::read(entry.path() / "name").value_or("");
        const std::string base = entry.path().string();
        if (!fs::exists(base + "/in_illuminance_input", error)
            && !fs::exists(base + "/in_illuminance_raw", error))
            continue;
        if (name == "aop-sensors-als" || strings::contains(strings::toAsciiLower(name), "als")) {
            m_iioDir = base;
            m_source = Source::Iio;
            m_sensorAvailable = true;
            return;
        }
    }
    if (m_source == Source::Iio) {
        m_source = Source::None;
        m_sensorAvailable = false;
    }
}

std::optional<double> AutoBrightness::readIio() const
{
    if (m_iioDir.empty())
        return std::nullopt;
    const std::string base = m_iioDir + "/";
    if (const auto lux = parseLux(file::read(base + "in_illuminance_input").value_or("")))
        return lux;
    const auto raw = parseLux(file::read(base + "in_illuminance_raw").value_or(""));
    if (!raw)
        return std::nullopt;
    const double scale = strings::toDouble(strings::trimmed(
        file::read(base + "in_illuminance_scale").value_or(""))).value_or(1.0);
    return *raw * scale;
}

void AutoBrightness::armTimer(std::chrono::nanoseconds interval)
{
    m_timer.setInterval(interval);
    m_timer.start();
}

void AutoBrightness::tick()
{
    if (!m_enabled)
        return;
    std::optional<double> sample;
    if (m_source == Source::SensorProxy)
        sample = m_proxyLux;
    else if (m_source == Source::Iio)
        sample = readIio();
    if (!sample)
        return;

    if (!m_smoothedLux)
        m_smoothedLux = sample;
    else
        *m_smoothedLux += (*sample - *m_smoothedLux) / 16.0;

    if (m_pendingOffsetPercent)
        learnOffsetForPercent(*m_pendingOffsetPercent);

    luxChanged.emit(*m_smoothedLux);
    if (m_object)
        m_object->emitSignal("luxChanged", *m_smoothedLux);
    step();
    armTimer(m_source == Source::Iio ? kPollInterval : kActiveInterval);
}

void AutoBrightness::step()
{
    if (!m_enabled || !m_smoothedLux)
        return;
    const double lux = *m_smoothedLux;
    const std::vector<std::string> displays = targetDisplays(m_displays);
    if (displays.empty())
        return;

    const int target = targetPercentForLux(lux);
    if (!m_currentPercent) {
        seedPercent(displays.front(), target);
        return;
    }
    const double delta = target - *m_currentPercent;
    if (std::abs(delta) < kDeadbandPercent)
        return;
    double step = delta / 16.0;
    if (std::abs(step) < 1.0)
        step = delta > 0 ? 1.0 : -1.0;
    *m_currentPercent += step;
    const int requested = int(std::lround(*m_currentPercent));
    for (const std::string &display : displays) {
        requestBrightness(display, requested);
        m_lastSent[display] = requested;
    }
    percentChanged.emit(requested);
}
