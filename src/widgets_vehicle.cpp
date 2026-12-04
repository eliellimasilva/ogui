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
