// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// DrummerModel.hpp — Procedural virtual drummer profiles modeling limb
// physiology, sticking preference, pocket delays, power/timing variation,
// push/pull, and musical phrasing. Built-in drummers + JSON expansion loader.

#pragma once

#include "DrumKits.hpp"
#include "DrumTypes.hpp"

#include <array>
#include <filesystem>
#include <string>

namespace groovemind
{

struct DrummerModel
{
    std::string id;
    std::string name;
    std::string description;

    // Biomechanical limb capabilities.
    bool  leftHanded          = false;
    float maxHandRateHz       = 11.5f; // Max single-hand strokes/sec (~87 ms min interval)
    float maxFootRateHz       = 7.5f;  // Max single-foot strokes/sec (~133 ms min interval)
    float handReachSpeedMps   = 3.4f;  // Hand travel speed across kit (meters/sec)
    float footReachSpeedMps   = 2.2f;  // Foot transition speed (meters/sec)
    float weakHandPowerRatio  = 0.88f; // Relative power of non-dominant hand [0.75..1.0]
    bool  openHandedGroove    = false; // Play hi-hat with non-crossed hand

    // Sound-specific pocket delays in milliseconds (- = pushing ahead, + = laid back).
    std::array<float, kNumDrumFamilies> pocketDelayMs = {
        -0.5f, // Kick
        +3.5f, // Snare
        -1.5f, // HiHat
        +1.5f, // Tom
        +0.5f, // Cymbal
        +1.0f  // Perc
    };

    // Feel & dynamics parameters.
    float pushPullBias        = 0.0f;  // [-1.0 laid back .. +1.0 pushing]
    float timingVariationMs   = 5.5f;  // 1-sigma micro-timing human jitter (ms)
    float powerVariation      = 0.12f; // Velocity/power micro-variation [0..0.35]
    float dynamicRange        = 0.72f; // Contrast between accents and ghost notes [0.3..1.0]
    float ghostNoteTendency   = 0.50f; // Multiplier on style ghost density [0..1.5]
    float accentTendency      = 0.55f; // Propensity to add musical accents [0..1.5]
    float fillBusyness        = 0.55f; // Fill density & subdivision activity [0.2..1.0]
    float fillSyncopation     = 0.45f; // Linear/syncopated vs straight fills [0..1]
    float crashTendency       = 0.75f; // Likelihood of phrase-start crashes
    float flamTendency        = 0.25f; // Likelihood of flams on heavy accents/fills
    float rideTendency        = 0.0f;  // Session player: how soon the hat hand moves to the ride [0..1]
    float swingBias           = 0.0f;  // Drummer's natural swing offset [-0.15..+0.25]
    bool  brushes             = false; // Session player: picks up brushes whatever the style

    // What this drummer sits down at (StockKit), with sticks and with brushes.
    int   kit                 = KIT_STUDIO;
    int   brushKit            = KIT_SOFT_BRUSHES;
};

class DrummerLibrary
{
public:
    static constexpr int kMaxDrummers = 64;

    DrummerLibrary();

    int count() const noexcept { return count_; }
    const DrummerModel& get(int index) const noexcept;
    int findById(const std::string& id) const noexcept;

    // Load an expansion DrummerModel JSON file (non-RT).
    bool loadExpansionJson(const std::filesystem::path& filePath, std::string* errorOut = nullptr);
    bool addDrummer(const DrummerModel& model);

private:
    void initBuiltInDrummers();

    std::array<DrummerModel, kMaxDrummers> drummers_{};
    int count_ = 0;
};

} // namespace groovemind
