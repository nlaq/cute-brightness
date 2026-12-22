#pragma once

#include <cstdint>
#include <functional>
#include <memory>

#include "ui/status_item.h"
#include "ui/view.h"

namespace cutefish::ui {
class Icon;
}

class StatusIconView final : public cutefish::ui::View
{
public:
    explicit StatusIconView(cutefish::ui::StatusItem &item);

    // Called when the bar's appearance or initial surface configuration arrives.
    void appearanceChanged();

    void stateChanged(bool enabled, bool available, bool customOffset);

    std::function<void(bool popupOpen)> onPrimaryPress;
    std::function<void()> onSecondaryPress;

    bool acceptsPointer() const override { return true; }

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;
    void pointerPress(const cutefish::ui::PointerEvent &event) override;
    void pointerRelease(const cutefish::ui::PointerEvent &event) override;

private:
    void applyColor();
    void paintPlate(cutefish::ui::Painter &painter);

    cutefish::ui::StatusItem &m_item;
    cutefish::ui::Icon *m_glyph = nullptr;
    bool m_enabled = false;
    bool m_available = false;
    bool m_customOffset = false;
    bool m_pressed = false;
    bool m_pressInside = false;
    cutefish::ui::MouseButton m_pressedButton = cutefish::ui::MouseButton::Left;
};
