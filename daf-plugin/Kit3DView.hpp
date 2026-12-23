// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// Kit3DView.hpp — Interactive real-time 3D Drum Kit renderer & editor using
// perspective 3D projection, depth sorting, cymbal wobble physics, drumhead
// strike recoil, hit glow rings, and click-to-audition/select over ImGui DrawList.

#pragma once

#include "DrumTypes.hpp"
#include "DearImGui.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <tuple>

namespace groovemind
{

struct Kit3DInteraction
{
    bool      clickedPiece = false;
    DrumPiece piece        = DrumPiece::Snare;
    float     auditionVel  = 0.85f;
};

class Kit3DView
{
public:
    Kit3DView() = default;

    void resetCamera() noexcept
    {
        yawDeg_   = kYawDeg;
        pitchDeg_ = kPitchDeg;
        zoom_     = 1.0f;
    }

    bool cameraMoved() const noexcept { return yawDeg_ != kYawDeg || pitchDeg_ != kPitchDeg || zoom_ != 1.0f; }

    DrumPiece selectedPiece() const noexcept { return selected_; }
    void      setSelectedPiece(DrumPiece p) noexcept { selected_ = p; }

    // The kit alone as a picture that moves with the hits: no labels, no mouse.
    void renderPicture(ImDrawList* draw, const ImVec2& pos, const ImVec2& size,
                       const std::array<float, kNumDrumPieces>& pieceEnergy, float swirlTurn,
                       bool leftHanded, float dtSec, float scale) noexcept
    {
        pictureOnly_ = true;
        render(draw, pos, size, pieceEnergy, swirlTurn, {}, leftHanded, dtSec, scale);
        pictureOnly_ = false;
    }

    // Render the interactive 3D drum kit inside `[pos, pos + size]` and return
    // any drum piece clicked for auditioning/editing. `swirlTurn` is how far round
    // the snare a stirring brush is [0, 1).
    Kit3DInteraction render(ImDrawList* draw,
                            const ImVec2& pos,
                            const ImVec2& size,
                            const std::array<float, kNumDrumPieces>& pieceEnergy,
                            float swirlTurn,
                            const std::array<float, kNumLimbs>& limbEnergy,
                            bool leftHanded,
                            float dtSec,
                            float scale) noexcept
    {
        Kit3DInteraction out{};
        if (draw == nullptr || size.x < 40.0f || size.y < 40.0f)
            return out;

        // 1. Update subtle spring-damper wobble/recoil physics per drum piece.
        const float dt = std::clamp(dtSec, 0.001f, 0.05f);
        for (int i = 0; i < kNumDrumPieces; ++i)
        {
            const float e = pieceEnergy[static_cast<size_t>(i)];
            if (e > visualEnergy_[static_cast<size_t>(i)])
            {
                visualEnergy_[static_cast<size_t>(i)] = e;
                wobbleVel_[static_cast<size_t>(i)] += e * 14.0f;
            }
            else
            {
                visualEnergy_[static_cast<size_t>(i)] *= std::exp(-dt * 9.0f);
            }
            // Damped harmonic oscillator for realistic cymbal sway & head bounce.
            const float k = getPieceInfo(static_cast<DrumPiece>(i)).isCymbal ? 52.0f : 140.0f;
            const float damp = getPieceInfo(static_cast<DrumPiece>(i)).isCymbal ? 4.5f : 14.0f;
            const float acc = -k * wobblePhase_[static_cast<size_t>(i)] - damp * wobbleVel_[static_cast<size_t>(i)];
            wobbleVel_[static_cast<size_t>(i)]   += acc * dt;
            wobblePhase_[static_cast<size_t>(i)] += wobbleVel_[static_cast<size_t>(i)] * dt;
        }
        // A swirl is no hit: the brush comes down on the head and stays there.
        const bool stirs = pieceEnergy[static_cast<size_t>(DrumPiece::BrushSwirl)] > 0.0f;
        stirring_ += ((stirs ? 1.0f : 0.0f) - stirring_) * (1.0f - std::exp(-dt * 14.0f));

        // 2. Invisible interaction zone for camera orbit (right-drag or drag empty space) + zoom.
        if (!pictureOnly_)
        {
            ImGui::SetCursorScreenPos(pos);
            ImGui::InvisibleButton("##Kit3DViewport", size,
                                   ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        }
        const bool hovered = !pictureOnly_ && ImGui::IsItemHovered();
        const ImVec2 mouse = ImGui::GetIO().MousePos;

        if (hovered)
        {
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Right, 1.0f))
            {
                const ImVec2 delta = ImGui::GetIO().MouseDelta;
                yawDeg_   = std::clamp(yawDeg_   + delta.x * 0.45f, -75.0f, 75.0f);
                pitchDeg_ = std::clamp(pitchDeg_ + delta.y * 0.35f,  10.0f, 70.0f);
            }
            const float wheel = ImGui::GetIO().MouseWheel;
            if (std::abs(wheel) > 0.01f)
                zoom_ = std::clamp(zoom_ + wheel * 0.08f, 0.72f, 1.45f);
        }

        // 3. Camera
        const ImVec2 pMax(pos.x + size.x, pos.y + size.y);
        draw->PushClipRect(pos, pMax, true);

        const ImVec2 center(pos.x + size.x * 0.51f, pos.y + size.y * (pictureOnly_ ? 0.57f : 0.52f));
        const float focal = std::min(size.x, size.y) * (pictureOnly_ ? 1.10f : 1.02f) * zoom_;

        const float yaw   = yawDeg_   * (3.14159265f / 180.0f);
        const float pitch = pitchDeg_ * (3.14159265f / 180.0f);
        const float cosY = std::cos(yaw), sinY = std::sin(yaw);
        const float cosP = std::cos(pitch), sinP = std::sin(pitch);

        // Camera looks at kit center (0, 0.62, 0.44) from distance 2.15 m.
        const Vec3 target { 0.0f, 0.62f, 0.44f };
        const float camDist = 2.15f;

        auto project = [&](const Vec3& world, float& outDepth, float& outScale) -> ImVec2 {
            // Translate relative to target, orbit by yaw (Y-axis) then pitch (X-axis).
            const float dx = world.x - target.x;
            const float dy = world.y - target.y;
            const float dz = world.z - target.z;

            const float rx = dx * cosY - dz * sinY;
            const float rz = dx * sinY + dz * cosY;
            const float ry = dy * cosP + rz * sinP; // seen from above
            const float depth = rz * cosP - dy * sinP + camDist;

            const float invZ = focal / std::max(0.35f, depth);
            outDepth = depth;
            outScale = invZ;
            return ImVec2(center.x + rx * invZ, center.y - ry * invZ);
        };

        // Subtle drummer rug ellipse.
        {
            float dd, ss;
            const ImVec2 rugC = project({ 0.0f, 0.0f, 0.44f }, dd, ss);
            draw->AddEllipseFilled(rugC, ImVec2(0.86f * ss, 0.46f * ss * sinP), IM_COL32(30, 26, 24, 150), 0.0f, 36);
            draw->AddEllipse(rugC, ImVec2(0.86f * ss, 0.46f * ss * sinP), IM_COL32(255, 171, 65, 45), 0.0f, 36, 1.2f);
        }

        // 4. Build depth-sorted render list of the visible physical kit pieces.
        //    (SnareRimshot & SnareSidestick share Snare's physical drum; RideBell is drawn on Ride;
        //     HiHatOpen/Closed/Pedal animate the unified hi-hat stand.)
        struct DrawPiece
        {
            DrumPiece piece;
            Vec3      worldPos;
            ImVec2    screenPos;
            float     depth;
            float     pxRadius;
            float     pxHeight;
            float     energy;
            float     wobble;
        };

        static constexpr DrumPiece kVisualPieces[] = {
            DrumPiece::Kick,
            DrumPiece::TomFloor,
            DrumPiece::TomLow,
            DrumPiece::TomMid,
            DrumPiece::TomHigh,
            DrumPiece::Snare,
            DrumPiece::AuxPerc,
            DrumPiece::HiHatClosed,
            DrumPiece::Ride,
            DrumPiece::Crash1,
            DrumPiece::Crash2
        };

        std::array<DrawPiece, 11> items{};
        for (size_t i = 0; i < items.size(); ++i)
        {
            const DrumPiece p = kVisualPieces[i];
            const auto& info = getPieceInfo(p);
            Vec3 w = piecePosition3D(p, leftHanded);
            if (p == DrumPiece::AuxPerc) // beside the hi-hat instead of in front of it
                w = { w.x * 1.4f, w.y, w.z + 0.26f };

            // Aggregate linked articulations onto their physical piece.
            float e = visualEnergy_[static_cast<size_t>(p)];
            float wob = wobblePhase_[static_cast<size_t>(p)];
            if (p == DrumPiece::Snare)
            {
                e = std::max({ e, visualEnergy_[static_cast<size_t>(DrumPiece::SnareRimshot)],
                               visualEnergy_[static_cast<size_t>(DrumPiece::SnareSidestick)],
                               visualEnergy_[static_cast<size_t>(DrumPiece::BrushSweep)] });
            }
            else if (p == DrumPiece::HiHatClosed)
            {
                e = std::max({ e, visualEnergy_[static_cast<size_t>(DrumPiece::HiHatOpen)],
                               visualEnergy_[static_cast<size_t>(DrumPiece::HiHatPedal)] });
                wob += wobblePhase_[static_cast<size_t>(DrumPiece::HiHatOpen)];
            }
            else if (p == DrumPiece::Ride)
            {
                e = std::max(e, visualEnergy_[static_cast<size_t>(DrumPiece::RideBell)]);
                wob += wobblePhase_[static_cast<size_t>(DrumPiece::RideBell)] * 0.6f;
            }

            // Apply realistic vertical recoil on hit!
            w.y -= e * (info.isCymbal ? 0.025f : 0.022f);

            float d = 1.0f, sc = 100.0f;
            const ImVec2 sp = project(w, d, sc);
            items[i] = { p, w, sp, d, info.radius3D * sc, info.height3D * sc, e, wob };
        }

        // Sort back-to-front (largest depth first).
        std::sort(items.begin(), items.end(), [](const DrawPiece& a, const DrawPiece& b) {
            return a.depth > b.depth;
        });

        // The stands, sorted by where they touch the floor: a drum hides the ones behind it.
        struct Stand
        {
            ImVec2 top, foot;
            float  depth;
        };
        std::array<Stand, std::tuple_size_v<decltype(items)>> stands{};
        size_t numStands = 0;
        for (const auto& it : items)
        {
            if (it.piece == DrumPiece::Kick || (pictureOnly_ && it.piece == DrumPiece::AuxPerc))
                continue;
            float d, sc;
            const ImVec2 foot = project({ it.worldPos.x, 0.0f, it.worldPos.z }, d, sc);
            stands[numStands++] = { ImVec2(it.screenPos.x, it.screenPos.y + it.pxHeight * 0.45f), foot, d };
        }
        std::sort(stands.begin(), stands.begin() + static_cast<std::ptrdiff_t>(numStands),
                  [](const Stand& a, const Stand& b) { return a.depth > b.depth; });
        const auto drawStand = [&](const Stand& stand) {
            draw->AddLine(stand.foot, stand.top, IM_COL32(130, 136, 148, 175), 2.2f * scale);
            for (const float side : { -1.0f, 1.0f })
                draw->AddLine(stand.foot, ImVec2(stand.foot.x + side * 12.0f * scale, stand.foot.y + 5.0f * scale),
                              IM_COL32(95, 100, 110, 150), 1.6f * scale);
        };

        // Hit-test front-to-back for hover & click audition.
        DrumPiece hoveredPiece = DrumPiece::Count;
        if (hovered)
        {
            for (int i = static_cast<int>(items.size()) - 1; i >= 0; --i)
            {
                const auto& it = items[static_cast<size_t>(i)];
                const float dx = mouse.x - it.screenPos.x;
                const float dy = mouse.y - it.screenPos.y;
                const float rx = std::max(14.0f, it.pxRadius);
                const float ry = std::max(12.0f, it.pxRadius * 0.62f + it.pxHeight * 0.35f);
                if ((dx * dx) / (rx * rx) + (dy * dy) / (ry * ry) <= 1.0f)
                {
                    hoveredPiece = it.piece;
                    break;
                }
            }
        }

        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            if (hoveredPiece != DrumPiece::Count)
            {
                selected_        = hoveredPiece;
                out.clickedPiece = true;
                out.piece        = hoveredPiece;
                out.auditionVel  = 0.88f;
                visualEnergy_[static_cast<size_t>(hoveredPiece)] = 0.95f;
                wobbleVel_[static_cast<size_t>(hoveredPiece)]   += 12.0f;
            }
        }
        else if (hovered && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f) && hoveredPiece == DrumPiece::Count)
        {
            // Left-drag on empty backdrop also orbits camera smoothly!
            const ImVec2 delta = ImGui::GetIO().MouseDelta;
            yawDeg_   = std::clamp(yawDeg_   + delta.x * 0.45f, -75.0f, 75.0f);
            pitchDeg_ = std::clamp(pitchDeg_ + delta.y * 0.35f,  10.0f, 70.0f);
        }

        // 5. Render each 3D drum piece with shell, rim, head/bronze shading, and strike glow.
        const float perspFlat = std::clamp(sinP * 0.82f + 0.14f, 0.25f, 0.88f);
        size_t nextStand = 0;
        for (const auto& it : items)
        {
            while (nextStand < numStands && stands[nextStand].depth >= it.depth)
                drawStand(stands[nextStand++]);
            if (pictureOnly_ && it.piece == DrumPiece::AuxPerc)
                continue;
            const auto& info = getPieceInfo(it.piece);
            const bool isSel = !pictureOnly_ && it.piece == selected_;
            const bool isHov = (it.piece == hoveredPiece);
            const float e    = std::clamp(it.energy, 0.0f, 1.0f);

            if (it.piece == DrumPiece::Kick)
            {
                // Bass drum rendered as horizontal cylindrical shell with wood hoop & front/batter head.
                const float r = it.pxRadius;
                const float bodyW = r * 0.96f;
                const float bodyH = r * 0.88f;
                // Shell shadow on rug
                draw->AddEllipseFilled(ImVec2(it.screenPos.x, it.screenPos.y + bodyH * 0.85f),
                                       ImVec2(bodyW * 1.15f, bodyH * 0.35f), IM_COL32(0, 0, 0, 120), 0.0f, 28);
                // Deep mahogany/slate shell cylinder
                draw->AddRectFilled(ImVec2(it.screenPos.x - bodyW, it.screenPos.y - bodyH * 0.88f),
                                    ImVec2(it.screenPos.x + bodyW, it.screenPos.y + bodyH * 0.88f),
                                    IM_COL32(78, 34, 28, 255), r * 0.35f);
                // Batter/resonant head face
                const ImU32 headCol = IM_COL32(
                    static_cast<int>(215 + e * 40),
                    static_cast<int>(205 + e * 25),
                    static_cast<int>(188 - e * 45), 255);
                draw->AddEllipseFilled(it.screenPos, ImVec2(bodyW * 0.90f, bodyH * 0.90f), headCol, 0.0f, 32);
                // Maple hoop + selection highlight
                draw->AddEllipse(it.screenPos, ImVec2(bodyW * 0.94f, bodyH * 0.94f),
                                 isSel ? IM_COL32(255, 171, 65, 255) : IM_COL32(182, 134, 76, 255),
                                 0.0f, 32, (isSel || isHov ? 3.5f : 2.6f) * scale);
                // Center beater impact patch & strike ring
                draw->AddCircleFilled(it.screenPos, r * 0.16f, IM_COL32(50, 48, 46, 180));
                if (e > 0.04f)
                {
                    draw->AddEllipse(it.screenPos, ImVec2(bodyW * (0.4f + 0.65f * e), bodyH * (0.4f + 0.65f * e)),
                                     IM_COL32(255, 171, 65, static_cast<int>(e * 230)), 0.0f, 28, 2.5f * scale);
                }
            }
            else if (info.isCymbal)
            {
                // Metallic bronze B20 cymbal with wobble tilt, lathe rings, bell dome & shimmer glow!
                const float rx = it.pxRadius;
                const float ry = std::max(5.0f, it.pxRadius * perspFlat);
                const float tiltRad = std::clamp(it.wobble * 0.09f, -0.28f, 0.28f);

                const ImU32 bronzeDark  = IM_COL32(168, 130, 56, 240);
                const ImU32 bronzeLight = IM_COL32(
                    std::min(255, static_cast<int>(224 + e * 31)),
                    std::min(255, static_cast<int>(185 + e * 55)),
                    std::min(255, static_cast<int>(92  + e * 40)), 250);

                // Dual hat plates when drawing Hi-Hat
                if (it.piece == DrumPiece::HiHatClosed)
                {
                    const float openGap = visualEnergy_[static_cast<size_t>(DrumPiece::HiHatOpen)] * 6.0f * scale;
                    draw->AddEllipseFilled(ImVec2(it.screenPos.x, it.screenPos.y + 3.0f * scale + openGap),
                                           ImVec2(rx, ry), bronzeDark, tiltRad * 0.4f, 32);
                }

                draw->AddEllipseFilled(it.screenPos, ImVec2(rx, ry), bronzeLight, tiltRad, 32);
                // Lathe shimmer rings
                draw->AddEllipse(it.screenPos, ImVec2(rx * 0.72f, ry * 0.72f), IM_COL32(255, 232, 160, 90), tiltRad, 28, 1.0f);
                draw->AddEllipse(it.screenPos, ImVec2(rx * 0.46f, ry * 0.46f), IM_COL32(140, 102, 38, 90), tiltRad, 24, 1.0f);
                // Cymbal bell dome
                draw->AddEllipseFilled(ImVec2(it.screenPos.x, it.screenPos.y - 2.0f * scale),
                                       ImVec2(rx * 0.26f, ry * 0.26f), IM_COL32(246, 212, 118, 255), tiltRad, 20);
                // Outer rim highlight
                draw->AddEllipse(it.screenPos, ImVec2(rx, ry),
                                 isSel ? IM_COL32(255, 171, 65, 255)
                                       : (isHov ? IM_COL32(255, 235, 190, 235) : IM_COL32(190, 152, 72, 220)),
                                 tiltRad, 32, (isSel || isHov ? 2.6f : 1.4f) * scale);

                if (e > 0.04f)
                {
                    draw->AddEllipse(it.screenPos, ImVec2(rx * (1.0f + e * 0.22f), ry * (1.0f + e * 0.22f)),
                                     IM_COL32(255, 210, 95, static_cast<int>(e * 210)), tiltRad, 32, 2.4f * scale);
                }
            }
            else
            {
                // Cylindrical drum shell (Snare, High/Mid/Low/Floor Toms, Aux Perc)
                const float rx = it.pxRadius;
                const float ry = std::max(5.0f, it.pxRadius * perspFlat);
                const float h  = std::max(8.0f, it.pxHeight * (1.0f - perspFlat * 0.35f));

                const bool isSnare = (it.piece == DrumPiece::Snare);
                const bool isPerc  = (it.piece == DrumPiece::AuxPerc);
                const ImU32 shellCol = isSnare ? IM_COL32(142, 148, 158, 255)
                                     : isPerc  ? IM_COL32(58, 118, 124, 255)
                                               : IM_COL32(94, 42, 34, 255);
                const ImU32 shellRim = isSel ? IM_COL32(255, 171, 65, 255)
                                     : isHov ? IM_COL32(240, 236, 226, 240)
                                             : IM_COL32(188, 192, 200, 225);

                // Shell body (bottom ellipse + vertical cylinder sides)
                draw->AddEllipseFilled(ImVec2(it.screenPos.x, it.screenPos.y + h), ImVec2(rx, ry), shellCol, 0.0f, 28);
                draw->AddRectFilled(ImVec2(it.screenPos.x - rx, it.screenPos.y),
                                    ImVec2(it.screenPos.x + rx, it.screenPos.y + h), shellCol);
                // Chrome tension lugs
                for (int lug = -1; lug <= 1; ++lug)
                {
                    const float lx = it.screenPos.x + static_cast<float>(lug) * rx * 0.58f;
                    draw->AddLine(ImVec2(lx, it.screenPos.y + ry * 0.55f),
                                  ImVec2(lx, it.screenPos.y + h + ry * 0.45f),
                                  IM_COL32(215, 220, 230, 140), 1.6f * scale);
                }

                // Coated drumhead top with hit illumination!
                const ImU32 headCol = IM_COL32(
                    std::min(255, static_cast<int>(224 + e * 31)),
                    std::min(255, static_cast<int>(220 + e * 18)),
                    std::max(120, static_cast<int>(208 - e * 68)), 255);
                draw->AddEllipseFilled(it.screenPos, ImVec2(rx * 0.96f, ry * 0.96f), headCol, 0.0f, 32);
                draw->AddEllipse(it.screenPos, ImVec2(rx, ry), shellRim, 0.0f, 32, (isSel || isHov ? 2.8f : 1.8f) * scale);

                // Animated strike ripple ring on the drumhead
                if (e > 0.04f)
                {
                    draw->AddEllipse(it.screenPos, ImVec2(rx * (0.3f + 0.7f * e), ry * (0.3f + 0.7f * e)),
                                     IM_COL32(255, 171, 65, static_cast<int>(e * 235)), 0.0f, 28, 2.4f * scale);
                }
                if (isSnare && stirring_ > 0.03f)
                    drawBrush(draw, it.screenPos, rx, ry, swirlTurn, leftHanded);
            }

            // Name of the hovered or selected piece
            if (isSel || isHov)
            {
                const char* tag = info.name;
                const ImVec2 ts = ImGui::CalcTextSize(tag);
                const ImVec2 lp(it.screenPos.x - ts.x * 0.5f, it.screenPos.y - it.pxRadius * 0.55f - ts.y - 3.0f * scale);
                draw->AddRectFilled(ImVec2(lp.x - 6.0f * scale, lp.y - 1.0f * scale),
                                    ImVec2(lp.x + ts.x + 6.0f * scale, lp.y + ts.y + 1.0f * scale),
                                    IM_COL32(14, 14, 18, 215), 5.0f * scale);
                draw->AddText(lp, isSel ? IM_COL32(255, 171, 65, 255) : IM_COL32(239, 236, 226, 255), tag);
            }
        }

        if (pictureOnly_)
        {
            draw->PopClipRect();
            return out;
        }

        // 6. Which hands and feet are playing, along the foot.
        {
            const float gap   = 6.0f * scale;
            const float chipW = (size.x - 3.0f * gap) / static_cast<float>(kNumLimbs);
            const float chipH = 24.0f * scale;
            const float y0    = pMax.y - chipH;
            const ImU32 limbCols[4] = {
                IM_COL32(62, 199, 184, 255),  // RH teal
                IM_COL32(255, 171, 65, 255),  // LH amber
                IM_COL32(240, 93, 94, 255),   // RF coral
                IM_COL32(100, 181, 246, 255)  // LF sky
            };
            for (int l = 0; l < kNumLimbs; ++l)
            {
                const float x0 = pos.x + static_cast<float>(l) * (chipW + gap);
                const float e = std::clamp(limbEnergy[static_cast<size_t>(l)], 0.0f, 1.0f);
                draw->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + chipW, y0 + chipH),
                                    IM_COL32(22, 23, 27, 215), 6.0f * scale);
                draw->AddCircleFilled(ImVec2(x0 + 14.0f * scale, y0 + chipH * 0.5f), 4.5f * scale,
                                      e > 0.08f ? limbCols[l] : IM_COL32(62, 64, 72, 255), 16);
                draw->AddText(ImVec2(x0 + 26.0f * scale, y0 + 0.5f * (chipH - ImGui::GetTextLineHeight())),
                              e > 0.08f ? IM_COL32(240, 237, 226, 255) : IM_COL32(176, 177, 182, 255), kLimbNames[l]);
            }
        }

        draw->AddText(pos, IM_COL32(128, 130, 137, 255), "Click a drum to hear it. Drag to turn the kit, scroll to zoom.");

        draw->PopClipRect();
        return out;
    }

private:
    // A wire brush going round on the head, with the trail it leaves.
    void drawBrush(ImDrawList* draw, const ImVec2& c, float rx, float ry, float turn, bool leftHanded) const noexcept
    {
        constexpr float kTwoPi = 6.2831853f;
        const float way = leftHanded ? -1.0f : 1.0f; // the hand that does not lead, seen from the stool
        const auto  on  = [&](float t, float r) {
            const float a = kTwoPi * (t * way - 0.25f);
            return ImVec2(c.x + rx * r * std::cos(a), c.y + ry * r * std::sin(a));
        };
        const auto  ink = [&](float alpha) { return IM_COL32(52, 46, 40, static_cast<int>(255.0f * alpha * stirring_)); };

        constexpr int   kPieces = 24;
        constexpr float kTrail  = 0.55f, kCircle = 0.56f, kHalfWidth = 0.19f; // of a turn, of the head
        const ImDrawListFlags smooth = draw->Flags;
        draw->Flags &= ~ImDrawListFlags_AntiAliasedFill; // no seams between the pieces
        for (int i = 0; i < kPieces; ++i)
        {
            const float from = kTrail * static_cast<float>(i) / kPieces, to = kTrail * static_cast<float>(i + 1) / kPieces;
            const float left = 1.0f - from / kTrail;
            draw->AddQuadFilled(on(turn - from, kCircle - kHalfWidth), on(turn - from, kCircle + kHalfWidth),
                                on(turn - to, kCircle + kHalfWidth), on(turn - to, kCircle - kHalfWidth), ink(0.30f * left * left));
        }
        draw->Flags = smooth;

        // Wires from the handle to the head. The hand hardly moves: it turns the brush from the wrist.
        const ImVec2 tip  = on(turn, kCircle);
        const ImVec2 hand(c.x - way * rx * 0.55f + (tip.x - c.x) * 0.45f, c.y + ry * 1.55f + (tip.y - c.y) * 0.45f);
        const ImVec2 neck(tip.x + (hand.x - tip.x) * 0.45f, tip.y + (hand.y - tip.y) * 0.45f);
        const float  dx = neck.y - tip.y, dy = tip.x - neck.x, len = std::max(1.0f, std::sqrt(dx * dx + dy * dy));
        for (int i = -2; i <= 2; ++i)
        {
            const float side = 0.17f * rx * static_cast<float>(i) / (2.0f * len);
            draw->AddLine(neck, ImVec2(tip.x + dx * side * 2.0f, tip.y + dy * side * 2.0f), ink(0.85f), std::max(1.0f, rx * 0.022f));
        }
        draw->AddLine(neck, hand, IM_COL32(24, 24, 28, static_cast<int>(255.0f * stirring_)), rx * 0.13f);
    }

    static constexpr float kYawDeg   = 18.0f;
    static constexpr float kPitchDeg = 30.0f;

    float     yawDeg_   = kYawDeg;
    float     pitchDeg_ = kPitchDeg;
    float     zoom_     = 1.0f;
    DrumPiece selected_ = DrumPiece::Snare;
    bool      pictureOnly_ = false;
    float     stirring_    = 0.0f; // follows a brush onto the snare and off it

    std::array<float, kNumDrumPieces> visualEnergy_{};
    std::array<float, kNumDrumPieces> wobblePhase_{};
    std::array<float, kNumDrumPieces> wobbleVel_{};
};

} // namespace groovemind
