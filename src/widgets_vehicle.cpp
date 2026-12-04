// Vehicle cockpit widgets: <steeringwheel>, <pedal> and <speedometer>.
//
// These are ordinary ogui widgets -- geometry, style, visual-state overlays,
// tooltips and id lookups all come from the base class. What they add is the
// vocabulary of a driving HUD: an angle that can be grabbed and turned, a
// travel that is held down, a value that becomes a needle. The vehicle model
// stays outside: a script reads `angle`/`value` through the property registry
// and writes `value` back, so nothing here assumes a gearbox or a motor.
#include "ogui/widgets.hpp"
#include "ogui/rasterizer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace ogui {

namespace {

constexpr float kPi = 3.14159265358979323846f;

float degToRad(float deg) { return deg * kPi / 180.0f; }

// Angle of a point around (cx, cy) in degrees, 0 = right, y growing down.
float angleOf(float dx, float dy) { return std::atan2(dy, dx) * 180.0f / kPi; }

// Shortest signed difference between two angles, in (-180, 180].
float angleDelta(float from, float to) {
    float d = std::fmod(to - from + 540.0f, 360.0f) - 180.0f;
    return d;
}

// A circle stroke built from line segments: the rasterizer has no arc
// primitive, and a thick polyline is what a rim is anyway.
void drawRing(Rasterizer& r, float cx, float cy, float radius, float thickness,
              const Color& col) {
    if (radius <= 0.0f || thickness <= 0.0f || col.a == 0) return;
    constexpr int kSegments = 48;
    Offset2D prev{cx + radius, cy};
    for (int i = 1; i <= kSegments; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) /
                        static_cast<float>(kSegments);
        const Offset2D cur{cx + std::cos(a) * radius, cy + std::sin(a) * radius};
        r.drawLine(prev, cur, col, thickness);
        prev = cur;
    }
}

// Filled circle (a rounded rect with a radius of half its side).
void drawDisc(Rasterizer& r, float cx, float cy, float radius, const Color& col) {
    if (radius <= 0.0f || col.a == 0) return;
    r.drawRoundedRect(Rect{cx - radius, cy - radius, radius * 2.0f, radius * 2.0f},
                      col, radius);
}

 // Tapered structural spoke for the tractor-style steering wheel.
void drawSpoke(Rasterizer& r, float cx, float cy, float angleDeg,
               float innerRadius, float outerRadius, float innerWidth,
               float outerWidth, const Color& col, const Color& highlight) {
    const float a = degToRad(angleDeg);
    const float ux = std::cos(a), uy = std::sin(a);
    const float px = -uy, py = ux;
    const Offset2D il{cx + ux * innerRadius + px * innerWidth * 0.5f,
                      cy + uy * innerRadius + py * innerWidth * 0.5f};
    const Offset2D ir{cx + ux * innerRadius - px * innerWidth * 0.5f,
                      cy + uy * innerRadius - py * innerWidth * 0.5f};
    const Offset2D ol{cx + ux * outerRadius + px * outerWidth * 0.5f,
                      cy + uy * outerRadius + py * outerWidth * 0.5f};
    const Offset2D or_{cx + ux * outerRadius - px * outerWidth * 0.5f,
                       cy + uy * outerRadius - py * outerWidth * 0.5f};
    r.drawTriangle(il, ol, or_, col);
    r.drawTriangle(il, or_, ir, col);
    const Offset2D h0{cx + ux * (innerRadius + 3.0f) + px * innerWidth * 0.18f,
                      cy + uy * (innerRadius + 3.0f) + py * innerWidth * 0.18f};
    const Offset2D h1{cx + ux * (outerRadius - 3.0f) + px * outerWidth * 0.18f,
                      cy + uy * (outerRadius - 3.0f) + py * outerWidth * 0.18f};
    r.drawLine(h0, h1, highlight, std::max(1.0f, outerWidth * 0.10f));
}

}  // namespace

// ------------------------------------------------------------------
// Gearbox controls
// ------------------------------------------------------------------
namespace {

std::vector<std::string> splitGearTokens(const std::string& csv) {
    std::vector<std::string> out;
    std::string token;
    auto flush = [&]() {
        const auto first = token.find_first_not_of(" \\t\\r\\n");
        if (first != std::string::npos) {
            const auto last = token.find_last_not_of(" \\t\\r\\n");
            out.push_back(token.substr(first, last - first + 1));
        }
        token.clear();
    };
    for (char c : csv) {
        if (c == ',' || c == ';' || c == '|') flush();
        else token.push_back(c);
    }
    flush();
    return out;
}

Offset2D gearLocalPoint(const Widget& widget, const Offset2D& point) {
    const Offset2D origin = widget.absoluteOrigin();
    return {point.x - origin.x, point.y - origin.y};
}

} // namespace

void GearWidgetBase::commitSelection(const std::string& value) {
    if (m_onChanged) m_onChanged(value);
    announceChange();
    if (Kernel* k = kernel()) k->invalidate();
}

void GearWidgetBase::drawShell(Rasterizer& r, const char* title) const {
    const Rect b = bounds();
    const float radius = std::max(3.0f, std::min(b.w, b.h) * 0.06f);
    r.drawRoundedRect(b, m_background, radius);
    r.drawRectBorder(b, shade(m_background, 1.65f), 1.0f, radius);
    if (!m_label.empty()) {
        drawText(r, m_label, Rect{b.x + 5.0f, b.y + 2.0f, b.w - 10.0f,
                                  std::max(14.0f, b.h * 0.16f)},
                 std::max(9, m_fontSize - 2), &m_text);
    } else if (title && *title) {
        drawText(r, title, Rect{b.x + 5.0f, b.y + 2.0f, b.w - 10.0f,
                                std::max(14.0f, b.h * 0.16f)},
                 std::max(9, m_fontSize - 2), &m_text);
    }
}

void GearWidgetBase::drawText(Rasterizer& r, const std::string& text,
                              const Rect& rect, int size,
                              const Color* color) const {
    if (text.empty()) return;
    r.drawText(text.c_str(), rect.x + rect.w * 0.5f,
               rect.y + rect.h * 0.5f, size > 0 ? size : m_fontSize,
               m_fontFamily, color ? *color : m_text,
               Align::Center, VertAlign::Middle);
}

void GearWidgetBase::drawButton(Rasterizer& r, const Rect& rect,
                                const std::string& text, bool active) const {
    const Color fill = active ? shade(m_accent, 0.72f)
                              : shade(m_background, 1.35f);
    r.drawRoundedRect(rect, fill, std::max(2.0f, std::min(rect.w, rect.h) * 0.12f));
    r.drawRectBorder(rect, active ? m_accent : shade(m_background, 1.9f),
                     active ? 1.8f : 1.0f, 3.0f);
    drawText(r, text, rect, m_fontSize, active ? &m_text : nullptr);
}

void DiscreteGearWidget::setForwardGears(int count) {
    m_forwardGears = std::clamp(count, 1, 32);
    setGear(m_gear);
}

void DiscreteGearWidget::setReverseEnabled(bool enabled) {
    m_reverseEnabled = enabled;
    if (!enabled && m_gear < 0) setGear(0);
}

void DiscreteGearWidget::setGear(int value) {
    m_gear = std::clamp(value, m_reverseEnabled ? -1 : 0, m_forwardGears);
}

void DiscreteGearWidget::selectGear(int value) {
    const int before = m_gear;
    setGear(value);
    if (m_gear != before) commitSelection(gearText());
}

std::string DiscreteGearWidget::gearText() const {
    if (m_gear < 0) return "R";
    if (m_gear == 0) return "N";
    return std::to_string(m_gear);
}

void DiscreteGearWidget::shiftBy(int delta) {
    selectGear(m_gear + delta);
}

void HPatternShifter::onPointerDown(MouseButton btn, const Offset2D& point) {
    if (btn != Mouse_Left) return;
    const Rect b = bounds();
    const Offset2D p = gearLocalPoint(*this, point);
    const float header = std::max(16.0f, b.h * 0.18f);
    const float footer = std::max(18.0f, b.h * 0.18f);
    if (p.y < header || p.y > b.h) return;
    const float contentY = p.y - header;
    const float contentH = b.h - header - footer;
    if (contentY >= contentH) { selectGear(0); return; }
    // The first row also contains reverse, so an even forward-gear
    // count needs one final single-cell row (for example R/1, 2/3, ... 8).
    const int rows = std::max(1, (m_forwardGears + 2) / 2);
    const int row = std::clamp(static_cast<int>(contentY / (contentH / rows)), 0, rows - 1);
    const int col = p.x < b.w * 0.5f ? 0 : 1;
    if (row == 0 && col == 0) {
        if (m_reverseEnabled) selectGear(-1);
    } else {
        const int selected = row == 0 ? 1 : row * 2 + col;
        if (selected <= m_forwardGears) selectGear(selected);
    }
}

void HPatternShifter::onKeyDown(KeyCode key, uint32_t) {
    if (key == Key_Up || key == Key_Right) shiftBy(1);
    else if (key == Key_Down || key == Key_Left) shiftBy(-1);
    else if (key == Key_Home) selectGear(0);
}

void HPatternShifter::onDraw(Rasterizer& r) const {
    if (!m_style.isVisible) return;
    const Rect b = bounds();
    if (b.w < 24.0f || b.h < 30.0f) return;
    drawShell(r, "H-PATTERN");
    const float header = std::max(16.0f, b.h * 0.18f);
    const float footer = std::max(18.0f, b.h * 0.18f);
    const float contentY = b.y + header;
    const float contentH = b.h - header - footer;
    const int rows = std::max(1, (m_forwardGears + 1) / 2);
    const float cellH = contentH / rows;
    const float gap = std::max(2.0f, std::min(b.w, b.h) * 0.025f);
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < 2; ++col) {
            int gear = row == 0 && col == 0 ? -1 : (row == 0 ? 1 : row * 2 + col);
            if (gear == -1 && !m_reverseEnabled) continue;
            if (gear > m_forwardGears) continue;
            const float x = b.x + col * b.w * 0.5f + gap;
            const float y = contentY + row * cellH + gap;
            const Rect cell{x, y, b.w * 0.5f - gap * 2.0f, cellH - gap * 2.0f};
            const std::string text = gear < 0 ? "R" : std::to_string(gear);
            drawButton(r, cell, text, m_gear == gear);
        }
    }
    drawButton(r, Rect{b.x + gap, b.y + b.h - footer + gap,
                       b.w - gap * 2.0f, footer - gap * 2.0f},
               "N", m_gear == 0);
}

void SequentialShifter::onPointerDown(MouseButton btn, const Offset2D& point) {
    if (btn != Mouse_Left) return;
    const Rect b = bounds();
    const Offset2D p = gearLocalPoint(*this, point);
    const float header = std::max(16.0f, b.h * 0.18f);
    if (p.y < header || p.y > b.h) return;
    const float y = p.y - header;
    const float contentH = b.h - header;
    if (y < contentH * 0.34f) shiftBy(1);
    else if (y > contentH * 0.66f) shiftBy(-1);
    else if (p.x < b.w * 0.28f) shiftBy(-1);
    else if (p.x > b.w * 0.72f) shiftBy(1);
    else selectGear(0);
}

void SequentialShifter::onKeyDown(KeyCode key, uint32_t) {
    if (key == Key_Up || key == Key_Right) shiftBy(1);
    else if (key == Key_Down || key == Key_Left) shiftBy(-1);
    else if (key == Key_Home) selectGear(0);
}

void SequentialShifter::onDraw(Rasterizer& r) const {
    if (!m_style.isVisible) return;
    const Rect b = bounds();
    if (b.w < 24.0f || b.h < 30.0f) return;
    drawShell(r, "SEQUENTIAL");
    const float header = std::max(16.0f, b.h * 0.18f);
    const float bodyY = b.y + header;
    const float bodyH = b.h - header;
    const float sideW = b.w * 0.28f;
    drawButton(r, Rect{b.x + 4.0f, bodyY + 4.0f, b.w - 8.0f, bodyH * 0.25f},
               "+  UP", false);
    drawButton(r, Rect{b.x + 4.0f, bodyY + bodyH * 0.72f,
                       b.w - 8.0f, bodyH * 0.24f}, "DOWN  -", false);
    drawText(r, gearText(), Rect{b.x + sideW, bodyY + bodyH * 0.28f,
                                 b.w - sideW * 2.0f, bodyH * 0.40f},
             std::max(m_fontSize + 5, static_cast<int>(b.h * 0.25f)), &m_accent);
}

void RangeSplitterShifter::setGroups(const std::string& csv) {
    auto parsed = splitGearTokens(csv);
    if (!parsed.empty()) m_groups = std::move(parsed);
    m_groupIndex = std::clamp(m_groupIndex, 0, static_cast<int>(m_groups.size()) - 1);
}

void RangeSplitterShifter::setGearsPerGroup(int count) {
    m_gearsPerGroup = std::clamp(count, 1, 16);
    m_gearIndex = std::clamp(m_gearIndex, 1, m_gearsPerGroup);
}

void RangeSplitterShifter::setSplitOptions(const std::string& csv) {
    auto parsed = splitGearTokens(csv);
    if (!parsed.empty()) m_splitOptions = std::move(parsed);
    m_splitterIndex = std::clamp(m_splitterIndex, 0, static_cast<int>(m_splitOptions.size()) - 1);
}

void RangeSplitterShifter::setGroupIndex(int value) {
    const int next = std::clamp(value, 0, static_cast<int>(m_groups.size()) - 1);
    m_groupIndex = next;
}

void RangeSplitterShifter::setGearIndex(int value) {
    const int next = std::clamp(value, 1, m_gearsPerGroup);
    m_gearIndex = next;
}

void RangeSplitterShifter::setSplitterIndex(int value) {
    const int next = std::clamp(value, 0, static_cast<int>(m_splitOptions.size()) - 1);
    m_splitterIndex = next;
}

std::string RangeSplitterShifter::selection() const {
    return m_groups[m_groupIndex] + std::to_string(m_gearIndex) +
           m_splitOptions[m_splitterIndex];
}

void RangeSplitterShifter::changePart(int row, int delta) {
    const std::string before = selection();
    if (row == 0) setGroupIndex(m_groupIndex + delta);
    else if (row == 1) setGearIndex(m_gearIndex + delta);
    else setSplitterIndex(m_splitterIndex + delta);
    if (selection() != before) commitSelection(selection());
}

void RangeSplitterShifter::onPointerDown(MouseButton btn, const Offset2D& point) {
    if (btn != Mouse_Left) return;
    const Rect b = bounds();
    const Offset2D p = gearLocalPoint(*this, point);
    const float header = std::max(16.0f, b.h * 0.18f);
    if (p.y < header || p.y > b.h) return;
    const float rowH = (b.h - header) / 3.0f;
    const int row = std::clamp(static_cast<int>((p.y - header) / rowH), 0, 2);
    changePart(row, p.x < b.w * 0.5f ? -1 : 1);
}

void RangeSplitterShifter::onKeyDown(KeyCode key, uint32_t mods) {
    if (key == Key_Up || key == Key_Right) changePart(1, 1);
    else if (key == Key_Down || key == Key_Left) changePart(1, -1);
    else if (key == Key_Home) {
        const std::string before = selection();
        setGroupIndex(0); setGearIndex(1); setSplitterIndex(0);
        if (selection() != before) commitSelection(selection());
    }
    (void)mods;
}

void RangeSplitterShifter::onDraw(Rasterizer& r) const {
    if (!m_style.isVisible) return;
    const Rect b = bounds();
    if (b.w < 40.0f || b.h < 40.0f) return;
    drawShell(r, "RANGE / SPLITTER");
    const float header = std::max(16.0f, b.h * 0.18f);
    const float rowH = (b.h - header) / 3.0f;
    const char* names[] = {"GROUP", "GEAR", "SPLIT"};
    const std::string values[] = {m_groups[m_groupIndex],
                                  std::to_string(m_gearIndex),
                                  m_splitOptions[m_splitterIndex]};
    for (int row = 0; row < 3; ++row) {
        const float y = b.y + header + row * rowH;
        const Rect line{b.x + 4.0f, y + 2.0f, b.w - 8.0f, rowH - 4.0f};
        r.drawRoundedRect(line, shade(m_background, 1.18f), 3.0f);
        drawText(r, std::string(names[row]) + "  ‹", Rect{line.x, line.y, line.w * 0.30f, line.h},
                 std::max(9, m_fontSize - 2));
        drawText(r, values[row], Rect{line.x + line.w * 0.30f, line.y,
                                      line.w * 0.40f, line.h},
                 m_fontSize, &m_accent);
        drawText(r, "›", Rect{line.x + line.w * 0.70f, line.y,
                               line.w * 0.30f, line.h}, m_fontSize);
    }
}

void AutomaticShifter::setPositions(const std::string& csv) {
    auto parsed = splitGearTokens(csv);
    if (parsed.empty()) return;
    m_positions = std::move(parsed);
    m_positionIndex = std::clamp(m_positionIndex, 0, static_cast<int>(m_positions.size()) - 1);
}

void AutomaticShifter::setPositionIndex(int value) {
    const int next = std::clamp(value, 0, static_cast<int>(m_positions.size()) - 1);
    m_positionIndex = next;
}

std::string AutomaticShifter::position() const {
    return m_positions.empty() ? "N" : m_positions[m_positionIndex];
}

void AutomaticShifter::selectPosition(int value) {
    const int before = m_positionIndex;
    setPositionIndex(value);
    if (m_positionIndex != before) commitSelection(position());
}

void AutomaticShifter::onPointerDown(MouseButton btn, const Offset2D& point) {
    if (btn != Mouse_Left) return;
    const Rect b = bounds();
    const Offset2D p = gearLocalPoint(*this, point);
    const float header = std::max(16.0f, b.h * 0.18f);
    const float rowH = (b.h - header) / static_cast<float>(m_positions.size());
    if (rowH <= 0.0f) return;
    const int index = static_cast<int>((p.y - header) / rowH);
    if (index >= 0 && index < static_cast<int>(m_positions.size()))
        selectPosition(index);
}

void AutomaticShifter::onKeyDown(KeyCode key, uint32_t) {
    if (key == Key_Up || key == Key_Left) selectPosition(m_positionIndex - 1);
    else if (key == Key_Down || key == Key_Right) selectPosition(m_positionIndex + 1);
    else if (key == Key_Home) selectPosition(0);
}

void AutomaticShifter::onDraw(Rasterizer& r) const {
    if (!m_style.isVisible) return;
    const Rect b = bounds();
    if (b.w < 24.0f || b.h < 30.0f || m_positions.empty()) return;
    drawShell(r, "AUTOMATIC");
    const float header = std::max(16.0f, b.h * 0.18f);
    const float rowH = (b.h - header) / static_cast<float>(m_positions.size());
    for (size_t i = 0; i < m_positions.size(); ++i) {
        const Rect row{b.x + 4.0f, b.y + header + static_cast<float>(i) * rowH + 2.0f,
                       b.w - 8.0f, std::max(1.0f, rowH - 4.0f)};
        drawButton(r, row, m_positions[i], static_cast<int>(i) == m_positionIndex);
    }
}

// ------------------------------------------------------------------
// SteeringWheel
// ------------------------------------------------------------------
SteeringWheel::SteeringWheel() = default;
SteeringWheel::~SteeringWheel() = default;

void SteeringWheel::setMaxAngle(float deg) {
    m_maxAngle = std::max(1.0f, deg);
    m_angle = std::clamp(m_angle, -m_maxAngle, m_maxAngle);
}

void SteeringWheel::setAngle(float deg) {
    m_angle = std::clamp(deg, -m_maxAngle, m_maxAngle);
}

float SteeringWheel::steering() const {
    return m_maxAngle > 0.0f ? m_angle / m_maxAngle : 0.0f;
}

Offset2D SteeringWheel::centre() const {
    const Rect b = bounds();
    return Offset2D{b.x + b.w * 0.5f, b.y + b.h * 0.5f};
}

void SteeringWheel::commit(float deg) {
    const float next = std::clamp(deg, -m_maxAngle, m_maxAngle);
    if (next == m_angle) return;
    m_angle = next;
    if (m_onChanged) m_onChanged(m_angle);
    announceChange();
    if (Kernel* k = kernel()) k->invalidate();
}

void SteeringWheel::onTick(float dt) {
    Widget::onTick(dt);
    if (m_dragging || !m_autoCenter || m_angle == 0.0f) return;
    // Ease the rim back to centre; the angular speed is proportional to the
    // angle left, so it settles instead of arriving at full speed.
    const float k = std::min(1.0f, dt * 9.0f);
    m_angle += (0.0f - m_angle) * k;
    if (std::fabs(m_angle) < 0.25f) m_angle = 0.0f;
}

void SteeringWheel::onPointerDown(MouseButton btn, const Offset2D& p) {
    if (btn != Mouse_Left) return;
    // The pointer arrives in screen space and bounds() are parent-relative;
    // absoluteOrigin() already folds in this widget's own x/y, so the hub is
    // the middle of the local box.
    const Offset2D o = absoluteOrigin();
    const float dx = (p.x - o.x) - bounds().w * 0.5f;
    const float dy = (p.y - o.y) - bounds().h * 0.5f;
    if (std::fabs(dx) < 0.5f && std::fabs(dy) < 0.5f) return;
    m_dragging = true;
    m_grabAngle = m_angle - angleOf(dx, dy);
    if (Kernel* k = kernel()) k->invalidate();
}

void SteeringWheel::onPointerMove(const Offset2D& p) {
    if (!m_dragging) return;
    const Offset2D o = absoluteOrigin();
    const float dx = (p.x - o.x) - bounds().w * 0.5f;
    const float dy = (p.y - o.y) - bounds().h * 0.5f;
    // Move by the shortest arc from where the wheel is now, so a drag across
    // the +/-180 seam does not spin the rim the long way round.
    const float wanted = angleOf(dx, dy) + m_grabAngle;
    commit(m_angle + angleDelta(m_angle, wanted));
}

void SteeringWheel::onPointerUp(MouseButton) {
    m_dragging = false;
    if (Kernel* k = kernel()) k->invalidate();
}

void SteeringWheel::onKeyDown(KeyCode key, uint32_t) {
    const float step = m_maxAngle * 0.08f;
    switch (key) {
        case Key_Left:  commit(m_angle - step); break;
        case Key_Right: commit(m_angle + step); break;
        case Key_Home:  commit(0.0f); break;
        default: break;
    }
}

void SteeringWheel::onDraw(Rasterizer& r) const {
    if (!m_style.isVisible) return;
    const Rect b = bounds();
    const Offset2D c = centre();
    const float radius = std::min(b.w, b.h) * 0.5f - 4.0f;
    if (radius <= 3.0f) return;

    // Lightweight modern tractor wheel: thick rubber rim, molded spokes,
    // layered hub and a clear rotation index. All parts rotate together.
    const float rim = std::max(7.0f, radius * 0.17f);
    const float rimRadius = radius - rim * 0.52f;

    // Optional occupied-area/debug visualization.
    if (m_showArea) {
        r.drawRect(b, withAlpha(m_rimColor, 150));
        r.drawRectBorder(b, m_rimColor, 2.0f, 0.0f);
    }

    // Rubber grip with subtle inner and outer edge highlights.
    drawRing(r, c.x, c.y, rimRadius, rim, m_rimColor);
    drawRing(r, c.x, c.y, rimRadius - rim * 0.30f,
             std::max(1.0f, rim * 0.10f), shade(m_rimColor, 1.55f));
    drawRing(r, c.x, c.y, rimRadius + rim * 0.34f,
             std::max(1.0f, rim * 0.07f), shade(m_rimColor, 0.62f));

    const float hubR = radius * 0.29f;
    const float spokeStart = hubR * 0.70f;
    const float spokeEnd = rimRadius - rim * 0.62f;
    const float spokeBase = std::max(7.0f, radius * 0.17f);
    const float spokeTip = std::max(4.0f, radius * 0.095f);

    for (float offset : {0.0f, 90.0f, 180.0f}) {
        drawSpoke(r, c.x, c.y, m_angle + offset, spokeStart, spokeEnd,
                  spokeBase, spokeTip, m_spokeColor,
                  shade(m_spokeColor, 1.35f));
    }

    // Raised centre and shallow inset suggest a molded horn button.
    drawDisc(r, c.x, c.y, hubR * 1.10f, shade(m_hubColor, 0.58f));
    drawDisc(r, c.x, c.y, hubR, m_hubColor);
    drawRing(r, c.x, c.y, hubR * 0.82f,
             std::max(1.0f, radius * 0.018f), shade(m_hubColor, 1.55f));
    drawDisc(r, c.x, c.y, hubR * 0.55f, shade(m_hubColor, 0.78f));
    drawDisc(r, c.x, c.y, hubR * 0.19f, shade(m_hubColor, 1.55f));

    // Four small fasteners, intentionally understated.
    const float boltRadius = std::max(1.4f, radius * 0.018f);
    for (float aDeg : {45.0f, 135.0f, 225.0f, 315.0f}) {
        const float a = degToRad(m_angle + aDeg);
        const float boltR = hubR * 0.68f;
        drawDisc(r, c.x + std::cos(a) * boltR,
                 c.y + std::sin(a) * boltR, boltRadius,
                 shade(m_hubColor, 1.8f));
    }
    // The centre is circular, so its motion needs a small asymmetric cue.
    // This short molded mark rotates with the spokes and hub fasteners.
    const float hubMarkA = degToRad(m_angle - 90.0f);
    r.drawLine({c.x + std::cos(hubMarkA) * hubR * 0.28f,
                c.y + std::sin(hubMarkA) * hubR * 0.28f},
               {c.x + std::cos(hubMarkA) * hubR * 0.48f,
                c.y + std::sin(hubMarkA) * hubR * 0.48f},
               shade(m_hubColor, 2.0f), std::max(1.5f, radius * 0.025f));

    // Coloured index on the rim makes the wheel's current orientation clear.
    const float ma = degToRad(m_angle - 90.0f);
    const float markerInner = rimRadius - rim * 0.46f;
    const float markerOuter = rimRadius + rim * 0.46f;
    r.drawLine({c.x + std::cos(ma) * markerInner,
                c.y + std::sin(ma) * markerInner},
               {c.x + std::cos(ma) * markerOuter,
                c.y + std::sin(ma) * markerOuter},
               palette().accent, std::max(2.0f, rim * 0.20f));

    if (!m_label.empty()) {
        r.drawText(m_label.c_str(), c.x, c.y + radius * 0.55f, m_fontSize,
                   m_fontFam, m_textColor, Align::Center, VertAlign::Middle);
    }

    // area controls both occupied bounds and the focus outline.
    if (m_showArea && isFocused()) {
        r.drawRectBorder(b, palette().focus, 2.0f, 8.0f);
    }
}

// ------------------------------------------------------------------
// Pedal
// ------------------------------------------------------------------
Pedal::Pedal() = default;
Pedal::~Pedal() = default;

void Pedal::setValue(float v) { m_value = std::clamp(v, 0.0f, 1.0f); }

void Pedal::setSpeed(float unitsPerSecond) {
    m_speed = unitsPerSecond > 0.0f ? unitsPerSecond : 1.0f;
}

void Pedal::hold(bool down) {
    m_held = down;
    const float next = down ? 1.0f : 0.0f;
    if (next == m_value) return;
    m_value = next;
    if (m_onChanged) m_onChanged(m_value);
    announceChange();
    if (Kernel* k = kernel()) k->invalidate();
}

void Pedal::onTick(float dt) {
    Widget::onTick(dt);
    if (m_display == m_value) return;
    const float step = m_speed * dt;
    if (std::fabs(m_value - m_display) <= step) m_display = m_value;
    else m_display += (m_value > m_display ? step : -step);
}

void Pedal::onPointerDown(MouseButton btn, const Offset2D&) {
    if (btn == Mouse_Left) hold(true);
}

void Pedal::onPointerUp(MouseButton btn) {
    if (btn == Mouse_Left) hold(false);
}

void Pedal::onKeyDown(KeyCode key, uint32_t) {
    if (key == Key_Space || key == Key_Enter || key == Key_KP_Enter) hold(true);
}

void Pedal::onKeyUp(KeyCode key) {
    if (key == Key_Space || key == Key_Enter || key == Key_KP_Enter) hold(false);
}

void Pedal::onDraw(Rasterizer& r) const {
    if (!m_style.isVisible) return;
    const Rect b = bounds();
    if (b.w <= 2.0f || b.h <= 2.0f) return;

    const float radius = std::max(2.0f, std::min(b.w, b.h) * 0.10f);
    if (m_housingColor.a > 0) r.drawRoundedRect(b, m_housingColor, radius);

    // The plate slides down as the pedal travels, inside the housing.
    const float travel = b.h * 0.26f;
    const float plateW = b.w * 0.74f;
    const float plateH = b.h * 0.42f;
    const Rect plate{b.x + (b.w - plateW) * 0.5f,
                     b.y + b.h * 0.10f + travel * m_display,
                     plateW, plateH};
    Color plateCol = m_plateColor;
    if (m_display > 0.01f) plateCol = shade(plateCol, 1.0f + 0.45f * m_display);
    r.drawRoundedRect(plate, plateCol, radius);
    r.drawRectBorder(plate, shade(plateCol, 0.65f), 1.5f, radius);

    // Rubber ribs: they also measure the travel, because they move with it.
    const int ribs = 4;
    for (int i = 1; i <= ribs; ++i) {
        const float y = plate.y + plate.h * static_cast<float>(i) /
                                      static_cast<float>(ribs + 1);
        r.drawLine({plate.x + plate.w * 0.14f, y},
                   {plate.x + plate.w * 0.86f, y},
                   withAlpha(shade(m_plateColor, 0.55f), 190), 2.0f);
    }

    // Travel rail on the right edge.
    const float railX = b.x + b.w - std::max(5.0f, b.w * 0.055f);
    const Rect rail{railX, b.y + b.h * 0.10f, 3.0f, b.h * 0.56f};
    r.drawRect(rail, withAlpha(palette().border, 120));
    const float fillH = rail.h * m_display;
    if (fillH > 0.0f) {
        r.drawRect(Rect{rail.x, rail.y + rail.h - fillH, rail.w, fillH},
                   m_accentColor);
    }

    if (!m_label.empty()) {
        r.drawText(m_label.c_str(), b.x + b.w * 0.5f, b.y + b.h - m_fontSize * 0.9f,
                   m_fontSize, m_fontFam, m_textColor, Align::Center,
                   VertAlign::Middle);
    }
    if (isFocused()) {
        r.drawRectBorder(b, palette().focus, 2.0f, radius);
    }
}

// ------------------------------------------------------------------
// Speedometer
// ------------------------------------------------------------------
Speedometer::Speedometer() = default;
Speedometer::~Speedometer() = default;

void Speedometer::setRange(float lo, float hi) {
    m_min = lo;
    m_max = hi > lo ? hi : lo + 1.0f;
    m_value = std::clamp(m_value, m_min, m_max);
    // An unset red zone follows the top of the dial, so widening a range does
    // not silently invent one.
    m_redline = m_redlineSet ? std::clamp(m_redline, m_min, m_max) : m_max;
}

void Speedometer::setValue(float v) {
    m_value = std::clamp(v, m_min, m_max);
    if (Kernel* k = kernel()) k->invalidate();
}

void Speedometer::setRedline(float v) {
    m_redline = std::clamp(v, m_min, m_max);
    m_redlineSet = true;
}

void Speedometer::onDraw(Rasterizer& r) const {
    if (!m_style.isVisible) return;
    const Rect b = bounds();
    const float radius = std::min(b.w, b.h) * 0.5f - 3.0f;
    if (radius <= 6.0f) return;
    const float cx = b.x + b.w * 0.5f;
    const float cy = b.y + b.h * 0.5f;

    drawDisc(r, cx, cy, radius, m_dialColor);
    drawRing(r, cx, cy, radius - 1.5f, 2.0f, withAlpha(m_tickColor, 120));

    // The sweep runs 135deg -> 405deg (clockwise through the top).
    const float start = 135.0f;
    const float sweep = 270.0f;
    const float span = m_max - m_min;
    auto angleFor = [&](float t) { return degToRad(start + sweep * t); };
    auto tFor = [&](float v) {
        return span > 0.0f ? std::clamp((v - m_min) / span, 0.0f, 1.0f) : 0.0f;
    };

    // Red zone along the rim.
    if (m_redline < m_max) {
        const float t0 = tFor(m_redline);
        const int segs = 24;
        Offset2D prev{cx + std::cos(angleFor(t0)) * (radius - 6.0f),
                      cy + std::sin(angleFor(t0)) * (radius - 6.0f)};
        for (int i = 1; i <= segs; ++i) {
            const float t = t0 + (1.0f - t0) * static_cast<float>(i) /
                                     static_cast<float>(segs);
            const Offset2D cur{cx + std::cos(angleFor(t)) * (radius - 6.0f),
                               cy + std::sin(angleFor(t)) * (radius - 6.0f)};
            r.drawLine(prev, cur, withAlpha(palette().danger, 190), 5.0f);
            prev = cur;
        }
    }

    // Ticks and their labels: 8 major divisions, 4 minor ticks between each.
    constexpr int kMajor = 8;
    constexpr int kMinorPerMajor = 4;
    const Font* labelFont = r.resolveFont(m_fontFam, std::max(9, m_fontSize / 2));
    for (int i = 0; i <= kMajor; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kMajor);
        const float a = angleFor(t);
        const float v = m_min + span * t;
        const bool hot = v >= m_redline - 0.001f && m_redline < m_max;
        const Color ink = hot ? palette().danger : m_tickColor;
        r.drawLine({cx + std::cos(a) * radius * 0.87f,
                    cy + std::sin(a) * radius * 0.87f},
                   {cx + std::cos(a) * radius * 0.96f,
                    cy + std::sin(a) * radius * 0.96f},
                   ink, 2.0f);
        if (labelFont) {
            char text[24];
            if (span >= 20.0f) std::snprintf(text, sizeof(text), "%.0f", v);
            else std::snprintf(text, sizeof(text), "%.1f", v);
            r.drawText(text, cx + std::cos(a) * radius * 0.70f,
                       cy + std::sin(a) * radius * 0.70f, std::max(9, m_fontSize / 2),
                       m_fontFam, withAlpha(m_textColor, 210), Align::Center,
                       VertAlign::Middle);
        }
    }
    for (int i = 0; i < kMajor * kMinorPerMajor; ++i) {
        const float t = static_cast<float>(i) /
                        static_cast<float>(kMajor * kMinorPerMajor);
        const float ma = angleFor(t);
        const float mv = m_min + span * t;
        const Color ink = (m_redline < m_max && mv >= m_redline)
                              ? palette().danger
                              : withAlpha(m_tickColor, 150);
        r.drawLine({cx + std::cos(ma) * radius * 0.90f,
                    cy + std::sin(ma) * radius * 0.90f},
                   {cx + std::cos(ma) * radius * 0.96f,
                    cy + std::sin(ma) * radius * 0.96f},
                   ink, 1.0f);
    }

    // Needle, then the hub over it.
    const float a = angleFor(tFor(m_value));
    r.drawLine({cx - std::cos(a) * radius * 0.12f,
                cy - std::sin(a) * radius * 0.12f},
               {cx + std::cos(a) * radius * 0.82f,
                cy + std::sin(a) * radius * 0.82f},
               m_needleColor, 3.0f);
    drawDisc(r, cx, cy, radius * 0.075f, m_needleColor);

    char value[32];
    std::snprintf(value, sizeof(value), "%.0f", m_value);
    r.drawText(value, cx, cy + radius * 0.38f, m_fontSize, m_fontFam,
               m_textColor, Align::Center, VertAlign::Middle);
    if (!m_unit.empty()) {
        r.drawText(m_unit.c_str(), cx, cy + radius * 0.58f,
                   std::max(9, m_fontSize / 2), m_fontFam,
                   withAlpha(m_textColor, 190), Align::Center, VertAlign::Middle);
    }
    if (!m_label.empty()) {
        r.drawText(m_label.c_str(), cx, cy - radius * 0.42f,
                   std::max(9, m_fontSize / 2), m_fontFam,
                   withAlpha(m_textColor, 190), Align::Center, VertAlign::Middle);
    }
}

// ------------------------------------------------------------------
// AnalogJoystick
// ------------------------------------------------------------------
AnalogJoystick::AnalogJoystick() = default;
AnalogJoystick::~AnalogJoystick() = default;

void AnalogJoystick::setX(float v) {
    m_x = std::clamp(v, -1.0f, 1.0f);
}

void AnalogJoystick::setY(float v) {
    m_y = std::clamp(v, -1.0f, 1.0f);
}

float AnalogJoystick::valueX() const {
    if (std::fabs(m_x) < m_deadzone) return 0.0f;
    return m_x;
}

float AnalogJoystick::valueY() const {
    if (std::fabs(m_y) < m_deadzone) return 0.0f;
    return m_y;
}

Offset2D AnalogJoystick::centre() const {
    const Rect b = bounds();
    return Offset2D{b.x + b.w * 0.5f, b.y + b.h * 0.5f};
}

float AnalogJoystick::radius() const {
    const Rect b = bounds();
    const float r = std::min(b.w, b.h) * 0.5f - 6.0f;
    return r > 4.0f ? r : 4.0f;
}

void AnalogJoystick::commit(float x, float y) {
    // Clamp to the unit circle.
    const float len = std::hypot(x, y);
    if (len > 1.0f) { x /= len; y /= len; }
    x = std::clamp(x, -1.0f, 1.0f);
    y = std::clamp(y, -1.0f, 1.0f);
    if (x == m_x && y == m_y) return;
    m_x = x;
    m_y = y;
    if (m_onChanged) m_onChanged(valueX(), valueY());
    announceChange();
    if (Kernel* k = kernel()) k->invalidate();
}

void AnalogJoystick::onTick(float dt) {
    Widget::onTick(dt);
    if (m_dragging || !m_autoCenter) return;
    if (m_x == 0.0f && m_y == 0.0f) return;
    const float step = m_returnSpeed * dt;
    float nx = m_x, ny = m_y;
    const float len = std::hypot(nx, ny);
    if (len <= step) { nx = 0.0f; ny = 0.0f; }
    else { nx -= nx / len * step; ny -= ny / len * step; }
    if (std::fabs(nx) < 0.001f) nx = 0.0f;
    if (std::fabs(ny) < 0.001f) ny = 0.0f;
    commit(nx, ny);
}

void AnalogJoystick::onPointerDown(MouseButton btn, const Offset2D& p) {
    if (btn != Mouse_Left) return;
    m_dragging = true;
    onPointerMove(p);
    if (Kernel* k = kernel()) k->invalidate();
}

void AnalogJoystick::onPointerMove(const Offset2D& p) {
    if (!m_dragging) return;
    const Offset2D o = absoluteOrigin();
    const Rect b = bounds();
    const float cx = o.x + b.w * 0.5f;
    const float cy = o.y + b.h * 0.5f;
    const float r = radius();
    const float dx = p.x - cx;
    const float dy = p.y - cy;
    commit(dx / r, dy / r);
}

void AnalogJoystick::onPointerUp(MouseButton) {
    m_dragging = false;
    if (!m_autoCenter) {
        if (Kernel* k = kernel()) k->invalidate();
        return;
    }
    // Spring back handled by onTick; nudge invalidation.
    if (Kernel* k = kernel()) k->invalidate();
}

void AnalogJoystick::onKeyDown(KeyCode key, uint32_t) {
    const float step = 0.1f;
    switch (key) {
        case Key_Left:  commit(m_x - step, m_y); break;
        case Key_Right: commit(m_x + step, m_y); break;
        case Key_Up:    commit(m_x, m_y - step); break;
        case Key_Down:  commit(m_x, m_y + step); break;
        case Key_Home:  commit(0.0f, 0.0f); break;
        default: break;
    }
}

void AnalogJoystick::onKeyUp(KeyCode) {}

void AnalogJoystick::onDraw(Rasterizer& r) const {
    if (!m_style.isVisible) return;
    const Rect b = bounds();
    if (b.w <= 4.0f || b.h <= 4.0f) return;
    const Offset2D c = centre();
    const float rad = radius();

    // Occupied area visualisation (optional): the bounding box the stick
    // occupies. The well, ring and thumb are always drawn.
    if (m_showArea) {
        r.drawRect(b, withAlpha(m_ringColor, 150));
        r.drawRectBorder(b, m_ringColor, 2.0f, 0.0f);
    }

    // Base well (always).
    drawDisc(r, c.x, c.y, rad + 4.0f, m_baseColor);
    drawRing(r, c.x, c.y, rad, 2.0f, m_ringColor);

    // Crosshair (part of the occupied-area visualisation).
    if (m_showArea) {
        r.drawLine({c.x - rad, c.y}, {c.x + rad, c.y}, withAlpha(m_ringColor, 90), 1.0f);
        r.drawLine({c.x, c.y - rad}, {c.x, c.y + rad}, withAlpha(m_ringColor, 90), 1.0f);
    }

    // Thumb.
    const float tx = c.x + m_x * rad;
    const float ty = c.y + m_y * rad;
    const float tr = std::max(6.0f, rad * 0.22f);
    drawDisc(r, tx, ty, tr, m_thumbColor);
    drawDisc(r, tx, ty, tr * 0.55f, shade(m_thumbColor, 1.35f));

    if (!m_label.empty()) {
        r.drawText(m_label.c_str(), c.x, c.y + rad + 6.0f + m_fontSize * 0.5f,
                   m_fontSize, m_fontFam, m_textColor, Align::Center,
                   VertAlign::Middle);
    }
    // Keep the focus/bounds outline under the same debug-area flag.
    if (m_showArea && isFocused()) {
        r.drawRectBorder(b, palette().focus, 2.0f, 6.0f);
    }
}

}  // namespace ogui
