#include "status_icon.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "ui/icon.h"
#include "ui/painter.h"
#include "ui/theme.h"

// A single-colour sun: a disc with eight rays. The toolkit tints glyphs with
// the colour it is given, so the drawing only has to cover the right pixels.
// The xmlns must be the real SVG namespace or Skia's parser draws nothing.
static constexpr const char *kSunGlyphSvg =
    R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16" fill="none">)SVG"
    R"SVG(<circle cx="8" cy="8" r="2.9" fill="currentColor"/>)SVG"
    R"SVG(<g stroke="currentColor" stroke-width="1.3" stroke-linecap="round">)SVG"
    R"SVG(<path d="M8 1.2v1.6M8 13.2v1.6M1.2 8h1.6M13.2 8h1.6"/>)SVG"
    R"SVG(<path d="M3.2 3.2l1.1 1.1M11.7 11.7l1.1 1.1M3.2 12.8l1.1-1.1M11.7 4.3l1.1-1.1"/>)SVG"
    R"SVG(</g></svg>)SVG";

static constexpr const char *kGlyphName = "cute-brightness-sun";
static constexpr double kIconSize = 16;
static constexpr double kDimmedAlpha = 0.4;

using namespace cutefish::ui;

StatusIconView::StatusIconView(StatusItem &item)
    : m_item(item)
{
    Icon::registerGlyph(kGlyphName, kSunGlyphSvg);
    m_glyph = addChild<Icon>(kGlyphName, kIconSize);
    applyColor();
}

void StatusIconView::applyColor()
{
    if (!m_glyph)
        return;
    Color color = m_item.foregroundColor();
    if (color.a == 0)
        color = m_item.darkAppearance() ? Color{255, 255, 255, 255} : Color{0, 0, 0, 224};
    if (!m_available)
        color.a = uint8_t(std::lround(color.a * kDimmedAlpha));
    m_glyph->setColor(ColorRecipe(color));
}

void StatusIconView::appearanceChanged()
{
    applyColor();
    requestPaint();
}

void StatusIconView::stateChanged(bool enabled, bool available, bool customOffset)
{
    if (enabled == m_enabled && available == m_available && customOffset == m_customOffset)
        return;
    m_enabled = enabled;
    m_available = available;
    m_customOffset = customOffset;
    applyColor();
    requestPaint();
}

void StatusIconView::layout()
{
    const RectF bounds = localRect();
    if (m_glyph) {
        const double size = std::min(kIconSize, bounds.height);
        m_glyph->setSize(size);
        // Whole logical pixels, so the glyph stays crisp on the bar.
        m_glyph->setGeometry({std::round((bounds.width - size) / 2), std::round((bounds.height - size) / 2),
                              size, size});
    }
}

void StatusIconView::paintPlate(Painter &painter)
{
    if (m_item.isHighlighted() || !m_enabled)
        return;
    const RectF bounds = localRect();
    const double width = std::min(bounds.width, kIconSize + 2 * 6);
    const RectF plate{bounds.x + (bounds.width - width) / 2, 4, width, bounds.height - 8};
    if (plate.width <= 0 || plate.height <= 0)
        return;
    const Color color = m_item.darkAppearance() ? Color{255, 255, 255, 51} : Color{0, 0, 0, 26};
    painter.drawRoundedRect(plate, {Theme::current().smallRadius, 0, Corners::Circular}, color);
}

void StatusIconView::paint(Painter &painter)
{
    paintPlate(painter);
}

void StatusIconView::pointerPress(const PointerEvent &event)
{
    m_pressed = true;
    m_pressedButton = event.button;
    m_pressInside = localRect().contains(event.position);
    requestPaint();
}

void StatusIconView::pointerRelease(const PointerEvent &event)
{
    const bool click = m_pressed && m_pressInside && localRect().contains(event.position);
    m_pressed = false;
    m_pressInside = false;
    requestPaint();
    if (!click)
        return;
    if (m_pressedButton == MouseButton::Right) {
        if (onSecondaryPress)
            onSecondaryPress();
    } else if (m_pressedButton == MouseButton::Left) {
        if (onPrimaryPress)
            onPrimaryPress(m_item.isHighlighted());
    }
}
