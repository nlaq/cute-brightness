#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/dbus.h"
#include "base/settings.h"
#include "base/signal.h"
#include "base/timer.h"

// Ambient-light auto brightness as a standalone Cutefish application.
//
// Uses a MacBook-style adaptive curve: manual brightness adjustments shift
// the curve offset according to user preference and persist across sessions,
// rather than pausing auto-brightness.
class AutoBrightness
{
public:
    AutoBrightness();
    ~AutoBrightness();

    AutoBrightness(const AutoBrightness &) = delete;
    AutoBrightness &operator=(const AutoBrightness &) = delete;

    // Owns org.cutefish.AutoBrightness on the session bus. False when the
    // session bus is unreachable. Call before run().
    bool publish();

    // Subscribes to the sensor and to cutefish-services, and arms the
    // timer when enabled.
    void start();

    bool enabled() const { return m_enabled; }
    void setEnabled(bool enabled);

    // A sensor is present and cutefish-services offers a display.
    bool available();

    // Smoothed ambient level in lux; -1 while nothing has been read.
    double lux() const { return m_smoothedLux.value_or(-1.0); }

    // Learned user offset in percentage points (-60..+60).
    int offset() const { return int(std::lround(m_offsetPercent)); }

    // Reset the learned curve offset back to 0.
    void resetOffset();

    // Set the panel brightness to percent now and update the curve offset
    // to match the user's preference at the current light level.
    void setManualPercent(int percent);

    // Brightness, in percent, the feature is currently holding/asking for.
    int percent() const { return int(std::lround(m_currentPercent.value_or(-1))); }

    // Base MacBook-like perceptual curve (without user offset).
    static int basePercentForLux(double lux);

    // Target percent including the user's learned offset, tapered near 0% and 100%.
    int targetPercentForLux(double lux) const;

    cutefish::base::Signal<bool> enabledChanged;
    cutefish::base::Signal<bool> availableChanged;
    cutefish::base::Signal<double> luxChanged;
    cutefish::base::Signal<int> offsetChanged;
    cutefish::base::Signal<int> percentChanged;

    std::function<void(const std::string &)> onActivate;
    std::function<void(const std::string &)> onHide;

private:
    enum class Source {
        None,
        SensorProxy,
        Iio,
    };

    void claimLight();
    void releaseLight();
    void readSensorProxy(const cutefish::base::dbus::VariantMap &values);
    void discoverSensor();
    void discoverIio();
    std::optional<double> readIio() const;

    void refreshDisplays();
    void seedPercent(const std::string &display, std::optional<int> fallbackTarget);
    void requestBrightness(const std::string &display, int percent);
    std::vector<std::string> targetDisplays(const std::vector<std::string> &all) const;

    void armTimer(std::chrono::nanoseconds interval);
    void tick();
    void step();
    void learnOffsetForPercent(int targetPercent);
    void updateAvailable();

    cutefish::base::Settings m_settings;
    cutefish::base::dbus::Connection *m_session = nullptr;
    cutefish::base::dbus::Connection *m_system = nullptr;
    cutefish::base::dbus::Proxy m_brightness;
    cutefish::base::dbus::Proxy m_sensorProxy;
    cutefish::base::dbus::NameWatch m_brightnessWatch;
    cutefish::base::dbus::NameWatch m_sensorWatch;
    cutefish::base::dbus::PendingCall m_sensorLoad;
    cutefish::base::dbus::PendingCall m_displaysLoad;
    cutefish::base::dbus::PendingCall m_seedLoad;
    bool m_seeding = false;
    cutefish::base::dbus::Match m_sensorPropertiesChanged;
    cutefish::base::dbus::Match m_displayBrightnessChanged;
    cutefish::base::dbus::Match m_displaysChanged;
    std::unique_ptr<cutefish::base::dbus::Object> m_object;
    cutefish::base::Timer m_timer;

    Source m_source = Source::None;
    std::string m_sensorUnit;
    std::string m_iioDir;
    bool m_sensorAvailable = false;
    bool m_claimed = false;
    std::optional<double> m_proxyLux;
    std::optional<double> m_smoothedLux;
    std::optional<double> m_currentPercent;

    // Learned offset relative to basePercentForLux().
    double m_offsetPercent = 0.0;
    // If a manual brightness adjustment happened before the first sensor reading,
    // remember the desired percent so we compute the offset on the first tick.
    std::optional<int> m_pendingOffsetPercent;

    std::map<std::string, int> m_lastSent;
    std::vector<std::string> m_displays;
    bool m_enabled = false;
    bool m_available = false;
};
