// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// GrooveComposer.hpp — Real-time procedural groove, accent, and fill composer
// (zero static MIDI patterns/loops). Layers Groove + Accent + Fill + UserEdit
// through LimbSimulator and FeelEngine for guaranteed human playability.

#pragma once

#include "DrummerModel.hpp"
#include "DrumTypes.hpp"
#include "FeelEngine.hpp"
#include "LimbSimulator.hpp"
#include "StyleModel.hpp"

#include <array>
#include <cstdint>

namespace groovemind
{

struct CompositionContext
{
    int    styleIndex        = 0;
    int    drummerIndex      = 0;
    int    sectionIndex      = 1;     // 0=Intro, 1=Verse, 2=Pre-Chorus, 3=Chorus, 4=Bridge, 5=Breakdown, 6=Outro
    int    barIndex          = 0;
    int    barInSection      = 0;
    double bpm               = 120.0;

    float  complexity        = 0.50f; // [0..1] density & syncopation
    float  loudness          = 0.65f; // [0..1] velocity & dynamic power
    float  energy            = 0.60f; // [0..1] intensity, open hat/ride lift, crash likelihood
    float  accentAmount      = 0.50f; // [0..1] accent layer amount
    bool   enableGrooveLayer = true;
    bool   enableAccentLayer = true;
    bool   enableFillLayer   = true;

    // Fill controls for this bar.
    bool   fillActive        = false;
    int    fillLengthBeats   = 2;     // 1, 2, 4, or 8 beats
    int    fillBarOffset     = 0;     // 0 for 1st bar of a 2-bar fill, 1 for 2nd bar
    float  fillIntensity     = 0.55f; // [0..1]
    bool   crashOnDownbeat   = false; // Set on bar following a fill or section change

    // Kit family enable switches: [Kick, Snare, HiHat, Tom, Cymbal].
    std::array<bool, 5> familyEnabled = { true, true, true, true, true };

    // Audio Follow Mode modulation (from AudioAnalyzer / GrooveExtractor).
    bool  followActive      = false;
    float followAmount      = 0.0f;
    float followEnergy      = 0.5f;
    float followDensity     = 0.5f;
    std::array<float, 16> followAccentGrid{}; // Per-16th detected audio transient emphasis

    // Variation seed offset (incremented on LiveLoop re-roll).
    uint32_t variationSeed   = 1u;

    FeelSettings feel{};
};

class GrooveComposer
{
public:
    GrooveComposer() = default;

    // Compose a complete, biomechanically playable, feel-processed bar in real time.
    LimbSimulationStats composeBar(const CompositionContext& ctx,
                                   const StyleLibrary& styles,
                                   const DrummerLibrary& drummers,
                                   const FeelEngine& feelEngine,
                                   const UserBarEditSet* userEdits,
                                   ComposedBar& outBar,
                                   const LimbBoundaryState* prevBarBoundary = nullptr) const noexcept;

private:
    void generateGrooveLayer(const CompositionContext& ctx,
                             const StyleModel& style,
                             const DrummerModel& drummer,
                             ComposedBar& candidates) const noexcept;

    void generateAccentLayer(const CompositionContext& ctx,
                             const StyleModel& style,
                             const DrummerModel& drummer,
                             ComposedBar& candidates) const noexcept;

    void generateFillLayer(const CompositionContext& ctx,
                           const StyleModel& style,
                           const DrummerModel& drummer,
                           ComposedBar& candidates) const noexcept;

    void applyUserEdits(const UserBarEditSet& edits,
                        const CompositionContext& ctx,
                        ComposedBar& candidates) const noexcept;

    static bool isPieceEnabled(DrumPiece piece, const std::array<bool, 5>& enabled) noexcept;

    LimbSimulator limbSim_;
};

} // namespace groovemind
