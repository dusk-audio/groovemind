// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// FeelEngine.hpp — Advanced feel modeling: sound-specific pocket delays,
// push/pull, power & timing variations, swing, and optional GMD timing_stats
// calibration reference.

#pragma once

#include "DrummerModel.hpp"
#include "DrumTypes.hpp"
#include "LimbSimulator.hpp"
#include "MLInference.hpp"
#include "StyleModel.hpp"

#include <array>
#include <filesystem>

namespace groovemind
{

enum class SwingGrid : uint8_t { Eighth = 0, Sixteenth, Count };

// Swung eighths leave ever less room for the sixteenths between them. From Start on, the second
// sixteenth of a beat is played as a triplet and the fourth is left out; from Stop on both are.
static constexpr float kSwingTripletStart = 0.30f;
static constexpr float kSwingTripletStop  = 0.90f;

struct FeelSettings
{
    float grooveAmount     = 0.70f; // Overall feel intensity [0..1]
    float pushPull         = 0.0f;  // [-1.0 laid-back .. +1.0 pushing ahead]
    float swing            = 0.0f;  // [0..1] additional swing override
    float timingVariation  = 0.50f; // [0..1] scales drummer's timing jitter
    float powerVariation   = 0.50f; // [0..1] scales drummer's velocity variation
    float loudness         = 0.65f; // [0..1] overall power/velocity contour
    float dynamics         = 1.0f;  // [0..2] contrast between accents and unaccented hits

    // Session player timing: Swing covers straight to dotted on the chosen grid, and timing
    // variation drifts like a player's pulse instead of scattering every hit on its own.
    bool      sessionTiming = false;
    SwingGrid swingGrid     = SwingGrid::Eighth;

    // Sound-specific user pocket trim offsets in milliseconds [-25..+25 ms].
    std::array<float, kNumDrumFamilies> pocketTrimMs = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
};

class FeelEngine
{
public:
    FeelEngine() = default;

    // Non-RT setup: optional GMD calibration data (timing_stats.json).
    bool loadTimingStats(const std::filesystem::path& statsFile);
    bool hasTimingStats() const noexcept { return timingStats_.loaded(); }

    // How far, in beats, swing moves what is written at `step`, `beatPosition` beats into the bar.
    static double swingOffset(const StyleModel& style,
                              const DrummerModel& drummer,
                              const FeelSettings& settings,
                              int step,
                              double beatPosition) noexcept;

    // Apply sound-specific pocket delays, push/pull, swing, and power/timing
    // variations to all playable events in `bar` (RT-safe, deterministic per bar),
    // while enforcing 4-limb playability on the final performed `playedBeat` times.
    void apply(ComposedBar& bar,
               const StyleModel& style,
               const DrummerModel& drummer,
               const FeelSettings& settings,
               double bpm,
               const LimbBoundaryState* prevBarBoundary = nullptr) const noexcept;

private:
    float gmdFamilyBiasMs(DrumFamily family) const noexcept;

    MLInference::TimingStatsLibrary timingStats_;
};

} // namespace groovemind
