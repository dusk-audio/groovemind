// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// GrooveMindWidgets.hpp — Colours, icons and controls of the GrooveMind editor, drawn with
// Dear ImGui. Positions and sizes are in design units from the origin given to begin().

#pragma once

#include "DearImGui.hpp"
#include "DuskImGuiFont.hpp"
#include "DuskImGuiWidgets.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>

namespace groovemind
{

constexpr ImU32 kColGround    = IM_COL32( 19,  20,  23, 255);
constexpr ImU32 kColHeader    = IM_COL32( 27,  28,  32, 255);
constexpr ImU32 kColCard      = IM_COL32( 31,  32,  37, 255);
constexpr ImU32 kColCardEdge  = IM_COL32( 52,  54,  61, 255);
constexpr ImU32 kColWell      = IM_COL32( 22,  23,  27, 255);
constexpr ImU32 kColTrack     = IM_COL32( 62,  64,  72, 255);
constexpr ImU32 kColWhite     = IM_COL32(240, 237, 226, 255);
constexpr ImU32 kColLabel     = IM_COL32(176, 177, 182, 255);
constexpr ImU32 kColDim       = IM_COL32(128, 130, 137, 255);
constexpr ImU32 kColInk       = IM_COL32( 30,  22,  10, 255);
constexpr ImU32 kColAmber     = IM_COL32(255, 171,  65, 255);
constexpr ImU32 kColAmberDeep = IM_COL32(118,  76,  28, 255);
constexpr ImU32 kColTeal      = IM_COL32( 62, 199, 184, 255);
constexpr ImU32 kColCoral     = IM_COL32(240,  93,  94, 255);
constexpr ImU32 kColSky       = IM_COL32(100, 181, 246, 255);
constexpr ImU32 kColGreen     = IM_COL32( 84, 210, 120, 255);
constexpr ImU32 kColBtn       = IM_COL32( 48,  50,  57, 255);
constexpr ImU32 kColBtnHot    = IM_COL32( 66,  68,  77, 255);
constexpr ImU32 kColRing      = IM_COL32( 50,  52,  59, 255);
constexpr ImU32 kColShadow    = IM_COL32(  8,   8,  10, 150);
constexpr ImU32 kColCapTop    = IM_COL32( 78,  80,  88, 255); // knobs and faders
constexpr ImU32 kColCapBottom = IM_COL32( 42,  43,  49, 255);
constexpr ImU32 kColCapEdge   = IM_COL32( 18,  19,  22, 255);
constexpr ImU32 kColCapRim    = IM_COL32(128, 131, 141, 255);

enum class Icon : uint8_t
{
    None, Play, Stop, Kick, Snare, Tom, HiHat, Cymbal, Tambourine, Brush,
    Locked, Unlocked, Refresh, Export, More, Left, Right, Down, Check
};

// Line drawing inside a square of `size` pixels around `c`.
inline void drawIcon(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 col, float line)
{
    constexpr float kPi = 3.14159265f;
    const auto at  = [&](float x, float y) { return ImVec2(c.x + x * size, c.y + y * size); };
    const auto seg = [&](float x0, float y0, float x1, float y1) { dl->AddLine(at(x0, y0), at(x1, y1), col, line); };
    const auto ellipse = [&](float x, float y, float rx, float ry, float rot = 0.0f) {
        dl->AddEllipse(at(x, y), ImVec2(rx * size, ry * size), col, rot, 0, line);
    };
    const auto lowerRim = [&](float y, float rx, float ry) {
        dl->PathEllipticalArcTo(at(0.0f, y), ImVec2(rx * size, ry * size), 0.0f, 0.0f, kPi);
        dl->PathStroke(col, 0, line);
    };
    const auto stand = [&](float top) {
        seg(0.0f, top, 0.0f, 0.44f);
        seg(0.0f, 0.24f, -0.19f, 0.46f);
        seg(0.0f, 0.24f,  0.19f, 0.46f);
    };
    const auto chevron = [&](float dx, float dy) {
        const ImVec2 pts[3] = { at(-dx * 0.5f - dy, -dy * 0.5f - dx), at(dx * 0.5f, dy * 0.5f), at(-dx * 0.5f + dy, -dy * 0.5f + dx) };
        dl->AddPolyline(pts, 3, col, 0, line);
    };

    switch (icon)
    {
        case Icon::Play:
            dl->AddTriangleFilled(at(-0.26f, -0.36f), at(-0.26f, 0.36f), at(0.38f, 0.0f), col);
            break;
        case Icon::Stop:
            dl->AddRectFilled(at(-0.30f, -0.30f), at(0.30f, 0.30f), col, 0.06f * size);
            break;
        case Icon::Kick:
            ellipse(0.0f, -0.04f, 0.42f, 0.42f);
            ellipse(0.0f, -0.04f, 0.31f, 0.31f);
            dl->AddCircleFilled(at(0.0f, -0.04f), 0.07f * size, col);
            seg(-0.32f, 0.24f, -0.43f, 0.46f);
            seg( 0.32f, 0.24f,  0.43f, 0.46f);
            break;
        case Icon::Snare:
            ellipse(0.0f, -0.16f, 0.44f, 0.14f);
            seg(-0.44f, -0.16f, -0.44f, 0.16f);
            seg( 0.44f, -0.16f,  0.44f, 0.16f);
            lowerRim(0.16f, 0.44f, 0.14f);
            seg(-0.24f, -0.02f, -0.24f, 0.26f);
            seg( 0.00f,  0.00f,  0.00f, 0.28f);
            seg( 0.24f, -0.02f,  0.24f, 0.26f);
            break;
        case Icon::Tom:
            ellipse(0.0f, -0.30f, 0.34f, 0.12f);
            seg(-0.34f, -0.30f, -0.34f, 0.18f);
            seg( 0.34f, -0.30f,  0.34f, 0.18f);
            lowerRim(0.18f, 0.34f, 0.12f);
            seg(-0.36f, 0.04f, -0.42f, 0.46f);
            seg( 0.36f, 0.04f,  0.42f, 0.46f);
            break;
        case Icon::HiHat:
            dl->PathLineTo(at(-0.44f, -0.12f));
            dl->PathBezierQuadraticCurveTo(at(0.0f, -0.34f), at(0.44f, -0.12f));
            dl->PathStroke(col, ImDrawFlags_Closed, line);
            dl->PathLineTo(at(-0.44f, 0.0f));
            dl->PathBezierQuadraticCurveTo(at(0.0f, 0.22f), at(0.44f, 0.0f));
            dl->PathStroke(col, ImDrawFlags_Closed, line);
            seg(0.0f, -0.46f, 0.0f, -0.24f);
            stand(0.12f);
            break;
        case Icon::Cymbal:
            ellipse(0.0f, -0.20f, 0.46f, 0.15f, -0.22f);
            ellipse(-0.01f, -0.22f, 0.13f, 0.05f, -0.22f);
            stand(-0.04f);
            break;
        case Icon::Tambourine:
            ellipse(0.0f, 0.0f, 0.42f, 0.42f);
            ellipse(0.0f, 0.0f, 0.28f, 0.28f);
            for (int i = 0; i < 6; ++i)
            {
                const float a = (static_cast<float>(i) + 0.5f) * kPi / 3.0f;
                dl->AddCircleFilled(at(0.35f * std::cos(a), 0.35f * std::sin(a)), 0.075f * size, col);
            }
            break;
        case Icon::Brush:
        {
            dl->AddLine(at(0.44f, 0.44f), at(0.12f, 0.12f), col, line * 2.4f);
            constexpr float kReach = 0.62f;
            for (int i = -2; i <= 2; ++i)
            {
                const float a = -0.75f * kPi + 0.21f * static_cast<float>(i);
                seg(0.10f, 0.10f, 0.10f + kReach * std::cos(a), 0.10f + kReach * std::sin(a));
            }
            break;
        }
        case Icon::Locked:
        case Icon::Unlocked:
        {
            const float lift = icon == Icon::Locked ? 0.0f : -0.10f;
            dl->AddRectFilled(at(-0.30f, -0.02f), at(0.30f, 0.42f), col, 0.07f * size);
            dl->PathLineTo(at(-0.18f, 0.0f));
            dl->PathArcTo(at(0.0f, -0.20f + lift), 0.18f * size, kPi, 2.0f * kPi);
            dl->PathLineTo(at(0.18f, icon == Icon::Locked ? 0.0f : -0.20f));
            dl->PathStroke(col, 0, line);
            break;
        }
        case Icon::Refresh:
            dl->PathArcTo(c, 0.36f * size, -0.20f * kPi, 1.45f * kPi);
            dl->PathStroke(col, 0, line);
            dl->AddTriangleFilled(at(0.02f, -0.52f), at(0.02f, -0.18f), at(0.26f, -0.35f), col);
            break;
        case Icon::Export:
            seg(0.0f, -0.42f, 0.0f, 0.12f);
            seg(0.0f, -0.42f, -0.20f, -0.22f);
            seg(0.0f, -0.42f,  0.20f, -0.22f);
            dl->PathLineTo(at(-0.36f, 0.06f));
            dl->PathLineTo(at(-0.36f, 0.40f));
            dl->PathLineTo(at( 0.36f, 0.40f));
            dl->PathLineTo(at( 0.36f, 0.06f));
            dl->PathStroke(col, 0, line);
            break;
        case Icon::More:
            for (int i = -1; i <= 1; ++i)
                dl->AddCircleFilled(at(0.32f * static_cast<float>(i), 0.0f), 0.09f * size, col);
            break;
        case Icon::Left:  chevron(-0.34f, 0.0f); break;
        case Icon::Right: chevron( 0.34f, 0.0f); break;
        case Icon::Down:  chevron( 0.0f, 0.34f); break;
        case Icon::Check:
        {
            const ImVec2 pts[3] = { at(-0.36f, 0.02f), at(-0.10f, 0.28f), at(0.38f, -0.28f) };
            dl->AddPolyline(pts, 3, col, 0, line);
            break;
        }
        case Icon::None:
        default:
            break;
    }
}

// Uses one of the baked faces at any size for as long as it lives. ImGui draws a face at the size
// it was baked in, so the nearest one is scaled to fit.
class FontScope
{
public:
    FontScope(const duskdaf::CrispFontSet& faces, float pixels)
        : font_(faces.pick(pixels))
    {
        if (font_ == nullptr)
            return;
        oldScale_    = font_->Scale;
        font_->Scale = pixels / font_->FontSize;
        ImGui::PushFont(font_);
    }

    ~FontScope()
    {
        if (font_ == nullptr)
            return;
        font_->Scale = oldScale_; // first, because PopFont() goes back to the outer face with it
        ImGui::PopFont();
    }

    FontScope(const FontScope&) = delete;
    FontScope& operator=(const FontScope&) = delete;

private:
    ImFont* font_     = nullptr;
    float   oldScale_ = 1.0f;
};

class Widgets
{
public:
    duskdaf::DuskPanel panel; // semi-bold text, knob gestures and number entry

    void setFonts(const duskdaf::CrispFontSet& bold, const duskdaf::CrispFontSet& regular)
    {
        bold_    = bold;
        regular_ = regular;
        panel.setFontSet(bold);
        plain_.setFontSet(regular);
    }

    void begin(float scale, ImVec2 origin, duskdaf::ParamHost* host, bool tips = true)
    {
        s_    = scale;
        host_ = host;
        tips_ = tips;
        panel.begin(scale, origin, bold_.pick(16.0f * scale), host);
        plain_.begin(scale, origin, regular_.pick(16.0f * scale), host);
    }

    const duskdaf::CrispFontSet& bold() const noexcept    { return bold_; }
    const duskdaf::CrispFontSet& regular() const noexcept { return regular_; }

    float  scale() const noexcept { return s_; }
    ImVec2 at(float x, float y) const noexcept { return panel.P(x, y); }

    // Fades what is drawn until endDisabled() and keeps it from taking clicks. Does not nest.
    void beginDisabled(bool disabled)
    {
        ImGui::BeginDisabled(disabled);
        fade_ = disabled ? 0.32f : 1.0f;
    }
    void endDisabled()
    {
        ImGui::EndDisabled();
        fade_ = 1.0f;
    }

    ImU32 tint(ImU32 col, float alpha = 1.0f) const noexcept { return duskdaf::scaleAlpha(col, fade_ * alpha); }

    // --- Drawing -------------------------------------------------------------------------------
    // `align`: -1 = x is the left edge, 0 = the centre, 1 = the right edge.
    void text(float x, float y, float size, ImU32 col, const char* str, int align = -1) const
    {
        plain_.text(ImGui::GetWindowDrawList(), x, y, size, tint(col), str, align);
    }
    void title(float x, float y, float size, ImU32 col, const char* str, int align = -1) const
    {
        panel.text(ImGui::GetWindowDrawList(), x, y, size, tint(col), str, align);
    }
    float textWidth(float size, const char* str, bool bold = false) const
    {
        ImFont* const font = (bold ? bold_ : regular_).pick(size * s_);
        return font != nullptr ? font->CalcTextSizeA(size, FLT_MAX, 0.0f, str).x : 0.0f;
    }

    void rect(float x0, float y0, float x1, float y1, ImU32 col, float rounding) const
    {
        ImGui::GetWindowDrawList()->AddRectFilled(at(x0, y0), at(x1, y1), tint(col), rounding * s_);
    }
    void card(float x0, float y0, float x1, float y1) const { rect(x0, y0, x1, y1, kColCard, 10.0f); }

    void icon(Icon which, float cx, float cy, float size, ImU32 col, float line = 1.6f) const
    {
        drawIcon(ImGui::GetWindowDrawList(), which, at(cx, cy), size * s_, tint(col), line * s_);
    }

    // --- Controls ------------------------------------------------------------------------------
    // Click target without a look of its own; ImGui::IsItemHovered() and the like refer to it.
    bool hit(const char* id, float x0, float y0, float x1, float y1) const
    {
        ImGui::SetCursorScreenPos(at(x0, y0));
        return ImGui::InvisibleButton(id, ImVec2((x1 - x0) * s_, (y1 - y0) * s_));
    }

    // Explains the control drawn last when the mouse rests on it.
    void tip(const char* str) const
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * s_);
        const bool shown = tips_ && ImGui::BeginItemTooltip();
        ImGui::PopStyleVar();
        if (!shown)
            return;
        ImGui::PushTextWrapPos(300.0f * s_);
        ImGui::TextUnformatted(str);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }

    bool button(const char* id, float x0, float y0, float x1, float y1, const char* label,
                Icon symbol = Icon::None, bool lit = false, float size = 16.0f) const
    {
        const bool clicked = hit(id, x0, y0, x1, y1);
        const bool hot     = ImGui::IsItemHovered();
        rect(x0, y0, x1, y1, lit ? kColAmber : hot ? kColBtnHot : kColBtn, 7.0f);

        const ImU32 ink    = lit ? kColInk : kColWhite;
        const float textW  = label != nullptr ? textWidth(size, label, true) : 0.0f;
        const float iconW  = symbol != Icon::None ? size * 0.95f : 0.0f;
        const float gap    = textW > 0.0f && iconW > 0.0f ? 7.0f : 0.0f;
        const float left   = 0.5f * (x0 + x1 - textW - iconW - gap);
        const float middle = 0.5f * (y0 + y1);
        if (symbol != Icon::None)
            icon(symbol, left + iconW * 0.5f, middle, iconW, ink);
        if (label != nullptr)
            title(left + iconW + gap, middle - size * 0.60f, size, ink, label);
        return clicked;
    }

    // Text with an arrow that asks for a list.
    bool dropDown(const char* id, float x0, float y0, float x1, float y1, const char* label, float size = 17.0f) const
    {
        const bool clicked = hit(id, x0, y0, x1, y1);
        rect(x0, y0, x1, y1, ImGui::IsItemHovered() ? kColBtnHot : kColBtn, 7.0f);
        ImGui::PushClipRect(at(x0, y0), at(x1 - 24.0f, y1), true);
        title(x0 + 11.0f, 0.5f * (y0 + y1) - size * 0.60f, size, kColWhite, label);
        ImGui::PopClipRect();
        icon(Icon::Down, x1 - 14.0f, 0.5f * (y0 + y1), 11.0f, kColLabel);
        return clicked;
    }

    // Choices side by side with one of them lit. Returns the one clicked, or -1.
    int segments(const char* id, float x0, float y0, float x1, float y1, const char* const* names, int count,
                 int current, float size = 16.0f) const
    {
        int clicked = -1;
        const float w = (x1 - x0) / static_cast<float>(count);
        rect(x0, y0, x1, y1, kColBtn, 7.0f);
        ImGui::PushID(id);
        for (int i = 0; i < count; ++i)
        {
            const float left = x0 + w * static_cast<float>(i);
            ImGui::PushID(i);
            if (hit("##Segment", left, y0, left + w, y1))
                clicked = i;
            const bool lit = i == current;
            if (lit || ImGui::IsItemHovered())
                rect(left + 2.0f, y0 + 2.0f, left + w - 2.0f, y1 - 2.0f, lit ? kColAmber : kColBtnHot, 5.5f);
            title(left + w * 0.5f, 0.5f * (y0 + y1) - size * 0.60f, size, lit ? kColInk : kColLabel, names[i], 0);
            ImGui::PopID();
        }
        ImGui::PopID();
        return clicked;
    }

    // Switch with its label to the right. Returns whether it was clicked.
    bool toggle(const char* id, float x, float y, bool on, const char* label, float size = 17.0f) const
    {
        const float w = 38.0f, h = 21.0f;
        const bool clicked = hit(id, x, y, x + w + 10.0f + textWidth(size, label, true), y + h);
        const bool hot     = ImGui::IsItemHovered();
        rect(x, y, x + w, y + h, on ? kColAmber : hot ? kColBtnHot : kColTrack, h * 0.5f);
        ImGui::GetWindowDrawList()->AddCircleFilled(at(on ? x + w - h * 0.5f : x + h * 0.5f, y + h * 0.5f),
                                                    (h * 0.5f - 2.5f) * s_, tint(on ? kColInk : kColWhite), 24);
        title(x + w + 10.0f, y + h * 0.5f - size * 0.60f, size, on || hot ? kColWhite : kColLabel, label);
        return clicked;
    }

    // Cap with a pointer inside a ring that fills up with the value, which is written below. Drag up
    // and down, double-click for the default, right-click for a menu that also takes a typed number.
    // `centred` fills the ring from the top.
    void knob(const char* id, uint32_t param, float value, float lo, float hi, float def, float cx, float cy,
              float radius, const char* str, bool centred = false)
    {
        ImDrawList* const dl = ImGui::GetWindowDrawList();
        const ImVec2 c       = at(cx, cy);
        const float  ring    = radius + 5.5f;
        const auto   arc     = [&](float from, float to, ImU32 col) {
            if (to - from < 0.004f)
                return;
            constexpr float kQuarter = 0.5f * duskdaf::DuskPanel::kPi;
            const float a0 = duskdaf::DuskPanel::knobAngle(from) - kQuarter, a1 = duskdaf::DuskPanel::knobAngle(to) - kQuarter;
            const float half = 1.6f * s_;
            dl->PathArcTo(c, ring * s_, a0, a1, 48);
            dl->PathStroke(tint(col), 0, 2.0f * half);
            for (const float a : { a0, a1 }) // round ends
            {
                const float out = a == a0 ? a + duskdaf::DuskPanel::kPi : a;
                dl->PathArcTo(ImVec2(c.x + std::cos(a) * ring * s_, c.y + std::sin(a) * ring * s_), half, out, out + duskdaf::DuskPanel::kPi, 8);
                dl->PathFillConvex(tint(col));
            }
        };
        const auto place = [&] { return std::clamp((value - lo) / (hi - lo), 0.0f, 1.0f); };

        // The field for typing a number belongs on top of the cap, so the cap comes first.
        const float t = place();
        arc(0.0f, 1.0f, kColRing);
        if (centred) arc(std::min(0.5f, t), std::max(0.5f, t), kColAmber);
        else         arc(0.0f, t, kColAmber);
        dl->AddCircleFilled(ImVec2(c.x, c.y + 1.5f * s_), (radius + 0.6f) * s_, tint(kColShadow), 48);
        dl->PathArcTo(c, (radius - 0.5f) * s_, 0.0f, 2.0f * duskdaf::DuskPanel::kPi, 48);
        fillShaded(dl);
        dl->AddCircle(c, (radius - 0.5f) * s_, tint(kColCapEdge), 48, 1.2f * s_);
        dl->PathArcTo(c, (radius - 1.2f) * s_, -0.90f * duskdaf::DuskPanel::kPi, -0.10f * duskdaf::DuskPanel::kPi, 32);
        dl->PathStroke(tint(kColCapRim), 0, 1.0f * s_);

        panel.knob(id, param, lo, hi, cx, cy, radius, value, def, false, false, "%.0f", "%", 0,
                   true, false, nullptr, false, 100.0f, 0.0f, nullptr, true, nullptr, true,
                   0.0f, 0.0f, false, true);
        const bool typing = panel.isEditingValue(id);
        const bool hot    = !typing && (ImGui::IsItemHovered() || ImGui::IsItemActive());
        if (!typing)
        {
            const float a = duskdaf::DuskPanel::knobAngle(place());
            const ImVec2 dir(std::sin(a) * radius * s_, -std::cos(a) * radius * s_);
            dl->AddLine(ImVec2(c.x + dir.x * 0.34f, c.y + dir.y * 0.34f), ImVec2(c.x + dir.x * 0.84f, c.y + dir.y * 0.84f),
                        tint(hot ? kColAmber : kColWhite), 2.4f * s_);
        }
        title(cx, cy + radius + 4.0f, 16.0f, hot ? kColAmber : kColWhite, str, 0);
    }

    // Upright slider for a value from 0 to 1. A click moves the handle there, Shift moves it in
    // small steps, a double-click brings back the default.
    void upright(const char* id, uint32_t param, float value, float def, float cx, float top, float bottom)
    {
        const float reach = 30.0f;
        hit(id, cx - reach, top - 12.0f, cx + reach, bottom + 12.0f);
        const bool hot = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
        const ImGuiIO& io = ImGui::GetIO();
        const float length = (bottom - top) * s_;
        const auto  set    = [&](float v) {
            v = std::clamp(v, 0.0f, 1.0f);
            if (v != value)
                host_->setParam(param, value = v);
        };

        if (ImGui::IsItemActivated())
        {
            host_->beginEdit(param);
            const float pressed = (at(cx, bottom).y - io.MousePos.y) / length;
            const bool onHandle = std::fabs(pressed - value) * length < 13.0f * s_;
            drag_     = onHandle ? value : pressed;
            dragging_ = true;
            if (hot && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            {
                set(def);
                dragging_ = false;
            }
        }
        else if (held && dragging_)
        {
            drag_ -= io.MouseDelta.y / length * (io.KeyShift ? 0.2f : 1.0f);
        }
        if (held && dragging_)
            set(drag_);
        if (ImGui::IsItemDeactivated())
            host_->endEdit(param);
        if (hot && !held && io.MouseWheel != 0.0f)
        {
            host_->beginEdit(param);
            set(value + io.MouseWheel * (io.KeyShift ? 0.004f : 0.02f));
            host_->endEdit(param);
        }

        ImDrawList* const dl = ImGui::GetWindowDrawList();
        const float y = bottom - (bottom - top) * std::clamp(value, 0.0f, 1.0f);
        rect(cx - 2.5f, top, cx + 2.5f, bottom, kColTrack, 2.5f);
        rect(cx - 2.5f, y, cx + 2.5f, bottom, kColAmber, 2.5f);
        const float w = 17.0f, h = 9.0f, round = 4.0f;
        rect(cx - w - 0.6f, y - h + 1.0f, cx + w + 0.6f, y + h + 2.0f, kColShadow, round);
        dl->PathRect(at(cx - w, y - h), at(cx + w, y + h), round * s_);
        fillShaded(dl);
        dl->AddRect(at(cx - w, y - h), at(cx + w, y + h), tint(kColCapEdge), round * s_, 0, 1.2f * s_);
        dl->AddLine(at(cx - w + 3.0f, y - h + 1.3f), at(cx + w - 3.0f, y - h + 1.3f), tint(kColCapRim, 0.7f), 1.0f * s_);
        dl->AddLine(at(cx - w + 5.0f, y), at(cx + w - 5.0f, y), tint(hot || held ? kColAmber : kColWhite), 2.4f * s_);
    }

private:
    // Fills the path with the look of a cap that is lit from above.
    void fillShaded(ImDrawList* dl) const
    {
        const int count = dl->_Path.Size;
        float top = FLT_MAX, bottom = -FLT_MAX, x = 0.0f;
        for (const ImVec2& p : dl->_Path)
        {
            top    = std::min(top, p.y);
            bottom = std::max(bottom, p.y);
            x += p.x / static_cast<float>(count);
        }
        const ImVec4 light = ImGui::ColorConvertU32ToFloat4(tint(kColCapTop)), dark = ImGui::ColorConvertU32ToFloat4(tint(kColCapBottom));
        const ImVec2 plain = ImGui::GetFontTexUvWhitePixel();
        const auto   point = [&](ImVec2 p) {
            const float f = (p.y - top) / (bottom - top);
            dl->PrimWriteVtx(p, plain, ImGui::ColorConvertFloat4ToU32(ImVec4(light.x + (dark.x - light.x) * f, light.y + (dark.y - light.y) * f,
                                                                             light.z + (dark.z - light.z) * f, light.w)));
        };
        dl->PrimReserve(count * 3, count + 1);
        const unsigned int first = dl->_VtxCurrentIdx;
        for (int i = 0; i < count; ++i)
            for (const unsigned int corner : { 0, 1 + i, 1 + (i + 1) % count })
                dl->PrimWriteIdx(static_cast<ImDrawIdx>(first + corner));
        point(ImVec2(x, 0.5f * (top + bottom)));
        for (const ImVec2& p : dl->_Path)
            point(p);
        dl->PathClear();
    }

    duskdaf::DuskPanel    plain_; // the same with the regular face
    duskdaf::CrispFontSet bold_;
    duskdaf::CrispFontSet regular_;
    duskdaf::ParamHost*   host_     = nullptr;
    float                 s_        = 1.0f;
    float                 fade_     = 1.0f;
    float                 drag_     = 0.0f; // upright(): where the handle would be without its stops
    bool                  dragging_ = false;
    bool                  tips_     = true;
};

} // namespace groovemind
