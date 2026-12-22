#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "autobrightness.h"
#include "base/dbus.h"
#include "base/event_loop.h"
#include "base/i18n.h"
#include "base/signal.h"
#include "status_icon.h"
#include "ui/application.h"
#include "ui/label.h"
#include "ui/layout.h"
#include "ui/keys.h"
#include "ui/menu.h"
#include "ui/painter.h"
#include "ui/popup_glass.h"
#include "ui/slider.h"
#include "ui/status_item.h"
#include "ui/switch.h"
#include "ui/theme.h"
#include "ui/window.h"

using namespace cutefish::ui;
using namespace cutefish::base;
namespace i18n = cutefish::i18n;

static constexpr const char *kService = "org.cutefish.AutoBrightness";
static constexpr const char *kPath = "/org/cutefish/AutoBrightness";
static constexpr double kItemWidth = 28;

static void printHelp(const char *program)
{
    printf("Usage: %s [options]\n"
           "Ambient-light auto brightness for Cutefish (top-bar item only;\n"
           "run it at login -- see --install-service)\n"
           "\n"
           "Options:\n"
           "  -h, --help              Displays help on commandline options.\n"
           "  --enable                Turn auto brightness on and exit\n"
           "  --disable               Turn auto brightness off and exit\n"
           "  --toggle                Flip it (from the keyboard, a script, ...)\n"
           "  --popup                 Open the top-bar popup when already running\n"
           "  --install-service       Install + enable the systemd user service\n"
           "  --headless              Run with no compositor (tests); still serves D-Bus\n",
           program);
}

static bool residentRunning(dbus::Connection *bus)
{
    if (!bus)
        return false;
    dbus::Proxy daemon(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus");
    daemon.setTimeout(std::chrono::seconds(2));
    return !daemon.call("GetNameOwner", std::string(kService)).isError();
}

static bool setEnabledOnce(dbus::Connection *bus, bool enabled)
{
    if (!bus)
        return false;
    dbus::Proxy service(bus, kService, kPath, kService);
    if (residentRunning(bus)) {
        service.setTimeout(std::chrono::seconds(2));
        return !service.call("setEnabled", enabled).isError();
    }
    AutoBrightness direct;
    direct.setEnabled(enabled);
    return true;
}

static bool callToggle(dbus::Connection *bus)
{
    if (!bus || !residentRunning(bus))
        return false;
    dbus::Proxy service(bus, kService, kPath, kService);
    service.setTimeout(std::chrono::seconds(2));
    dbus::Reply reply = service.getProperty("enabled");
    if (reply.isError())
        return false;
    const bool current = reply.value<bool>().value_or(false);
    return !service.call("setEnabled", !current).isError();
}

static bool callActivate(dbus::Connection *bus, const std::string &action, const std::string &token)
{
    if (!bus)
        return false;
    if (!residentRunning(bus))
        return false;
    dbus::Proxy service(bus, kService, kPath, kService);
    service.setTimeout(std::chrono::seconds(2));
    if (action == "show")
        return !service.call("activate", token).isError();
    return !service.call("hide", token).isError();
}

class PopupPanel final : public View
{
public:
    explicit PopupPanel(AutoBrightness &brightness)
    {
        auto *column = addChild<Column>();
        column->setMargins({16, 14, 16, 14});
        column->setSpacing(10);
        m_column = column;

        auto *heading = column->addChild<Label>(i18n::tr("Auto brightness"));
        heading->setFontSize(13);
        heading->setWeight(600);

        auto *toggleRow = column->addChild<Row>();
        toggleRow->setSpacing(12);
        toggleRow->setLayoutHints({.fillWidth = true});
        m_switch = toggleRow->addChild<Switch>(i18n::tr("Adjust brightness automatically"));
        m_switch->setLayoutHints({.fillWidth = true});
        m_switch->onToggled = [&brightness](bool checked) { brightness.setEnabled(checked); };

        auto *manualRow = column->addChild<Row>();
        manualRow->setSpacing(12);
        manualRow->setLayoutHints({.fillWidth = true});
        auto *brightnessLabel = manualRow->addChild<Label>(i18n::tr("Brightness:"));
        (void)brightnessLabel;
        m_slider = manualRow->addChild<Slider>();
        m_slider->setLayoutHints({.fillWidth = true});
        m_slider->setRange(0, 100);
        m_slider->setStepSize(1);
        m_slider->setStepped(false);
        m_slider->setSnapMode(Slider::SnapMode::SnapOnRelease);
        m_slider->setValueToolTip([](double v) { return std::to_string(int(std::lround(v))) + "%"; });
        m_slider->onMoved = [&brightness](double value) {
            brightness.setManualPercent(int(std::lround(value)));
        };

        m_status = column->addChild<Label>();
        m_status->setWrap(true);
        m_status->setLayoutHints({.fillWidth = true});

        refresh(brightness);
        m_enabledSub = brightness.enabledChanged.connect([this, &brightness](bool) { refresh(brightness); });
        m_availableSub = brightness.availableChanged.connect([this, &brightness](bool) { refresh(brightness); });
        m_luxSub = brightness.luxChanged.connect([this, &brightness](double) { refreshStatus(brightness); });
        m_offsetSub = brightness.offsetChanged.connect([this, &brightness](int) { refreshStatus(brightness); });
        m_percentSub = brightness.percentChanged.connect([this](int pct) {
            if (pct >= 0 && std::lround(m_slider->value()) != pct)
                m_slider->setValue(pct);
        });
    }

    void refresh(AutoBrightness &brightness)
    {
        m_switch->setChecked(brightness.enabled());
        m_switch->setEnabled(brightness.available());
        if (brightness.percent() >= 0 && std::lround(m_slider->value()) != brightness.percent())
            m_slider->setValue(brightness.percent());
        refreshStatus(brightness);
    }

private:
    void refreshStatus(AutoBrightness &brightness)
    {
        std::string text;
        if (!brightness.available()) {
            text = i18n::tr("No ambient light sensor was found, so there is nothing to follow.");
        } else if (brightness.lux() >= 0) {
            const long lux = std::lround(brightness.lux());
            text = i18n::format(i18n::tr("Room light: {lux} lux"), {{"lux", std::to_string(lux)}});
            const int off = brightness.offset();
            if (off != 0) {
                const std::string sign = off > 0 ? "+" : "";
                text += i18n::format(i18n::tr("  (Curve bias: {offset}%)"),
                                     {{"offset", sign + std::to_string(off)}});
            }
        } else {
            text = i18n::tr("Waiting for ambient light sensor...");
        }
        if (m_status->text() != text)
            m_status->setText(text);
    }

public:
    // Escape puts the popup away, as it does a menu or a drop-down.
    std::function<void()> onEscape;

    bool acceptsFocus() const override { return true; }

protected:
    bool keyPress(const KeyEvent &event) override
    {
        if (event.key != key::Escape || event.modifiers != NoModifier)
            return false;
        if (onEscape)
            onEscape();
        return true;
    }

    void paint(Painter &painter) override
    {
        // The compositor draws the glass, as it does behind the toolkit's own
        // popups; without it, an opaque surface in the window radius.
        if (!window() || m_glass.update(*window()))
            return;
        const Theme &theme = Theme::current();
        painter.fillRoundedRect(localRect(), theme.windowRadius, theme.secondBackground);
    }

    void layout() override
    {
        if (m_column)
            m_column->setGeometry(localRect());
    }

private:
    PopupGlass m_glass;
    Column *m_column = nullptr;
    Switch *m_switch = nullptr;
    Slider *m_slider = nullptr;
    Label *m_status = nullptr;
    Subscription m_enabledSub;
    Subscription m_availableSub;
    Subscription m_luxSub;
    Subscription m_offsetSub;
    Subscription m_percentSub;
};

int main(int argc, char **argv)
{
    std::string command;
    bool headless = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "-h" || argument == "--help") {
            printHelp(argv[0]);
            return 0;
        } else if (argument == "--enable")
            command = "enable";
        else if (argument == "--disable")
            command = "disable";
        else if (argument == "--toggle")
            command = "toggle";
        else if (argument == "--popup")
            command = "popup";
        else if (argument == "--install-service")
            command = "install-service";
        else if (argument == "--headless")
            headless = true;
        else {
            fprintf(stderr, "Unknown option '%s'.\n", argument.c_str());
            return 1;
        }
    }

    if (headless)
        Application::setHeadlessSessionBus(true);
    Application application(argc, argv, headless ? Application::Platform::Headless
                                                 : Application::Platform::Wayland);
    application.setApplicationId("cute-brightness");
    i18n::setDomain("cute-brightness");

    dbus::Connection *bus = application.sessionBus();
    const std::string token = application.takeActivationToken();

    if (command == "enable" || command == "disable")
        return setEnabledOnce(bus, command == "enable") ? 0 : 1;
    if (command == "toggle") {
        if (callToggle(bus))
            return 0;
        command = "enable";
    }
    if (command == "install-service") {
        printf("Install with: ./install.sh (or copy share/cute-brightness.service "
               "to ~/.config/systemd/user/ and `systemctl --user enable --now cute-brightness`)\n");
        return 0;
    }

    if (bus && !bus->requestName(kService))
        return callActivate(bus, "show", token) ? 0 : 1;

    AutoBrightness brightness;
    if (command == "enable")
        brightness.setEnabled(true);
    brightness.publish();
    brightness.start();

    StatusItem item;
    item.setIdentifier("cute-brightness");
    item.setWidth(kItemWidth);
    auto iconView = std::make_unique<StatusIconView>(item);
    StatusIconView *icon = iconView.get();
    item.setContentView(std::move(iconView));

    Menu menu;
    // A popup of the item lives from one opening to the next dismissal: on
    // Wayland the compositor ends it (a press elsewhere, Escape) and
    // Window::hide() does not unmap it, so each opening makes a new one.
    std::unique_ptr<Window> panel;
    PopupPanel *panelViewPtr = nullptr;
    bool panelOpen = false;

    auto closePanel = [&]() {
        if (!panelOpen)
            return;
        panelOpen = false;
        // Not from inside the popup's own input or dismissal handling.
        application.loop().post([&panel, &panelOpen, &panelViewPtr] {
            if (!panelOpen) {
                panelViewPtr = nullptr;
                panel.reset();
            }
        });
    };

    auto openPanel = [&]() {
        if (!StatusItem::isSupported())
            return;
        if (panel) {
            panelViewPtr = nullptr;
            panel.reset();
        }
        constexpr SizeF panelSize{300, 176};
        panel = Window::createPopup(&item.window(), item.popupPlacement(6), true);
        panel->setTitle(i18n::tr("Auto Brightness"));
        panel->setSkipTaskbar(true);
        auto panelView = std::make_unique<PopupPanel>(brightness);
        panelViewPtr = panelView.get();
        panelView->onEscape = [&closePanel] { closePanel(); };
        panel->setContentView(std::move(panelView));
        PopupGlass::prepare(*panel);
        panel->resize(panelSize);
        panel->setBackgroundBlur({0, 0, panelSize.width, panelSize.height},
                                 Theme::current().windowRadius);
        panel->onCloseRequested = [&closePanel] { closePanel(); };
        panelOpen = true;
        panelViewPtr->setFocus(FocusReason::Other);
        panel->show();
    };

    icon->onPrimaryPress = [&](bool popupOpen) {
        if (popupOpen || panelOpen)
            closePanel();
        else
            openPanel();
    };
    icon->onSecondaryPress = [&]() {
        closePanel();
        if (!brightness.available()) {
            menu.clear();
            const size_t row = menu.addItem(i18n::tr("Auto brightness unavailable"), [] {});
            menu.setItemEnabled(row, false);
            menu.popupFor(icon, 3);
            return;
        }
        menu.clear();
        const size_t row = menu.addItem(i18n::tr("Adjust brightness automatically"), [&brightness] {
            brightness.setEnabled(!brightness.enabled());
        });
        menu.setItemChecked(row, brightness.enabled());

        if (brightness.offset() != 0) {
            const size_t resetRow = menu.addItem(i18n::tr("Reset brightness curve"), [&brightness] {
                brightness.resetOffset();
            });
            (void)resetRow;
        }
        menu.popupFor(icon, 3);
    };

    item.onAppearanceChanged = [icon, &panelViewPtr, &panelOpen] {
        icon->appearanceChanged();
        if (panelOpen && panelViewPtr)
            panelViewPtr->requestPaint();
    };
    item.onHighlightChanged = [icon] { icon->requestPaint(); };
    item.onConfigured = [icon] { icon->appearanceChanged(); };

    auto refreshIcon = [icon, &brightness] {
        icon->stateChanged(brightness.enabled(), brightness.available(), brightness.offset() != 0);
    };
    Subscription enabledSub = brightness.enabledChanged.connect([refreshIcon](bool) { refreshIcon(); });
    Subscription availableSub = brightness.availableChanged.connect([refreshIcon](bool) { refreshIcon(); });
    Subscription offsetSub = brightness.offsetChanged.connect([refreshIcon](int) { refreshIcon(); });
    refreshIcon();

    brightness.onActivate = [&openPanel, &closePanel, &panelOpen](const std::string &) {
        if (panelOpen)
            closePanel();
        else
            openPanel();
    };
    brightness.onHide = [&closePanel](const std::string &) { closePanel(); };

    if (!headless && StatusItem::isSupported()) {
        item.show();
        if (command == "popup")
            openPanel();
    }

    return application.run();
}
