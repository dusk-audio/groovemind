// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "DrummerModel.hpp"
#include "MiniJson.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace groovemind
{

DrummerLibrary::DrummerLibrary()
{
    initBuiltInDrummers();
}

const DrummerModel& DrummerLibrary::get(int index) const noexcept
{
    if (count_ <= 0)
        return drummers_[0];
    const int clamped = std::clamp(index, 0, count_ - 1);
    return drummers_[static_cast<size_t>(clamped)];
}

int DrummerLibrary::findById(const std::string& id) const noexcept
{
    for (int i = 0; i < count_; ++i)
    {
        if (drummers_[static_cast<size_t>(i)].id == id)
            return i;
    }
    return -1;
}

bool DrummerLibrary::addDrummer(const DrummerModel& model)
{
    const int existing = findById(model.id);
    if (existing >= 0)
    {
        drummers_[static_cast<size_t>(existing)] = model;
        return true;
    }
    if (count_ >= kMaxDrummers)
        return false;
    drummers_[static_cast<size_t>(count_++)] = model;
    return true;
}

bool DrummerLibrary::loadExpansionJson(const std::filesystem::path& filePath, std::string* errorOut)
{
    JsonValue root;
    if (!MiniJsonParser::parseFile(filePath, root) || !root.isObject())
    {
        if (errorOut) *errorOut = "Could not parse drummer model JSON";
        return false;
    }

    DrummerModel d;
    d.id = root["id"].asString();
    d.name = root["name"].asString();
    d.description = root["description"].asString("Custom drummer expansion");
    if (d.id.empty() || d.name.empty())
    {
        if (errorOut) *errorOut = "Drummer JSON missing required id or name";
        return false;
    }

    d.leftHanded         = root["left_handed"].asBool(false);
    d.openHandedGroove   = root["open_handed"].asBool(false);
    d.maxHandRateHz      = std::clamp(root["max_hand_rate_hz"].asFloat(11.5f), 4.0f, 20.0f);
    d.maxFootRateHz      = std::clamp(root["max_foot_rate_hz"].asFloat(7.5f), 2.5f, 14.0f);
    d.handReachSpeedMps  = std::clamp(root["hand_reach_speed_mps"].asFloat(3.4f), 1.2f, 8.0f);
    d.footReachSpeedMps  = std::clamp(root["foot_reach_speed_mps"].asFloat(2.2f), 1.0f, 6.0f);
    d.weakHandPowerRatio = std::clamp(root["weak_hand_power_ratio"].asFloat(0.88f), 0.70f, 1.0f);
    d.pushPullBias       = std::clamp(root["push_pull_bias"].asFloat(0.0f), -1.0f, 1.0f);
    d.timingVariationMs  = std::clamp(root["timing_variation_ms"].asFloat(5.5f), 0.5f, 25.0f);
    d.powerVariation     = std::clamp(root["power_variation"].asFloat(0.12f), 0.0f, 0.40f);
    d.dynamicRange       = std::clamp(root["dynamic_range"].asFloat(0.72f), 0.25f, 1.0f);
    d.ghostNoteTendency  = std::clamp(root["ghost_note_tendency"].asFloat(0.50f), 0.0f, 1.5f);
    d.accentTendency     = std::clamp(root["accent_tendency"].asFloat(0.55f), 0.0f, 1.5f);
    d.fillBusyness       = std::clamp(root["fill_busyness"].asFloat(0.55f), 0.15f, 1.0f);
    d.fillSyncopation    = std::clamp(root["fill_syncopation"].asFloat(0.45f), 0.0f, 1.0f);
    d.crashTendency      = std::clamp(root["crash_tendency"].asFloat(0.75f), 0.0f, 1.0f);
    d.flamTendency       = std::clamp(root["flam_tendency"].asFloat(0.25f), 0.0f, 1.0f);
    d.swingBias          = std::clamp(root["swing_bias"].asFloat(0.0f), -0.2f, 0.3f);
    d.rideTendency       = std::clamp(root["ride_tendency"].asFloat(0.0f), 0.0f, 1.0f);
    d.brushes            = root["brushes"].asBool(false);
    d.kit                = stockKitById(root["kit"].asString(""), d.kit);
    d.brushKit           = stockKitById(root["brushKit"].asString(""), d.brushKit);

    const auto& pocket = root["pocket_ms"];
    if (pocket.isObject())
    {
        d.pocketDelayMs[static_cast<size_t>(DrumFamily::Kick)]   = pocket["kick"].asFloat(-0.5f);
        d.pocketDelayMs[static_cast<size_t>(DrumFamily::Snare)]  = pocket["snare"].asFloat(3.5f);
        d.pocketDelayMs[static_cast<size_t>(DrumFamily::HiHat)]  = pocket["hihat"].asFloat(-1.5f);
        d.pocketDelayMs[static_cast<size_t>(DrumFamily::Tom)]    = pocket["tom"].asFloat(1.5f);
        d.pocketDelayMs[static_cast<size_t>(DrumFamily::Cymbal)] = pocket["cymbal"].asFloat(0.5f);
        d.pocketDelayMs[static_cast<size_t>(DrumFamily::Perc)]   = pocket["perc"].asFloat(1.0f);
    }

    return addDrummer(d);
}

void DrummerLibrary::initBuiltInDrummers()
{
    count_ = 0;

    // 0: Alex - Versatile studio session player
    {
        DrummerModel d;
        d.id = "alex"; d.name = "Alex - Versatile";
        d.kit = KIT_STUDIO; d.brushKit = KIT_SOFT_BRUSHES;
        d.description = "Balanced studio session drummer with crisp pocket and musical phrasing.";
        d.maxHandRateHz = 12.0f; d.maxFootRateHz = 7.5f; d.handReachSpeedMps = 3.5f;
        d.weakHandPowerRatio = 0.90f;
        d.pocketDelayMs = { -0.5f, +3.0f, -1.5f, +1.0f, +0.5f, +0.5f };
        d.pushPullBias = 0.0f; d.timingVariationMs = 4.8f; d.powerVariation = 0.11f;
        d.dynamicRange = 0.72f; d.ghostNoteTendency = 0.55f; d.accentTendency = 0.58f;
        d.fillBusyness = 0.56f; d.fillSyncopation = 0.45f; d.crashTendency = 0.78f; d.flamTendency = 0.28f;
        addDrummer(d);
    }

    // 1: Jordan - Deep laid-back pocket specialist (Funk/Soul/R&B)
    {
        DrummerModel d;
        d.id = "jordan"; d.name = "Jordan - Groovy";
        d.kit = KIT_VINTAGE; d.brushKit = KIT_SOFT_BRUSHES;
        d.description = "Deep laid-back snare pocket, silky ghost notes, and linear groove fills.";
        d.maxHandRateHz = 11.5f; d.maxFootRateHz = 7.0f; d.handReachSpeedMps = 3.3f;
        d.weakHandPowerRatio = 0.87f;
        d.pocketDelayMs = { +1.5f, +8.0f, -1.0f, +3.0f, +2.0f, +2.5f };
        d.pushPullBias = -0.35f; d.timingVariationMs = 6.4f; d.powerVariation = 0.15f;
        d.dynamicRange = 0.86f; d.ghostNoteTendency = 1.15f; d.accentTendency = 0.65f;
        d.fillBusyness = 0.52f; d.fillSyncopation = 0.78f; d.crashTendency = 0.58f; d.flamTendency = 0.22f;
        d.swingBias = 0.08f;
        addDrummer(d);
    }

    // 2: Sam - Metronomic, tight, minimal pocket
    {
        DrummerModel d;
        d.id = "sam"; d.name = "Sam - Steady";
        d.kit = KIT_ROAD; d.brushKit = KIT_TRAIN_BRUSHES;
        d.description = "Rock-solid timekeeper with surgical consistency and tasteful minimal fills.";
        d.maxHandRateHz = 10.5f; d.maxFootRateHz = 6.8f; d.handReachSpeedMps = 3.1f;
        d.weakHandPowerRatio = 0.92f;
        d.pocketDelayMs = { 0.0f, +1.0f, -0.5f, +0.5f, 0.0f, 0.0f };
        d.pushPullBias = 0.0f; d.timingVariationMs = 2.6f; d.powerVariation = 0.06f;
        d.dynamicRange = 0.55f; d.ghostNoteTendency = 0.25f; d.accentTendency = 0.38f;
        d.fillBusyness = 0.36f; d.fillSyncopation = 0.25f; d.crashTendency = 0.68f; d.flamTendency = 0.15f;
        addDrummer(d);
    }

    // 3: Riley - Forward-leaning high-energy rock/punk powerhouse
    {
        DrummerModel d;
        d.id = "riley"; d.name = "Riley - Energetic";
        d.kit = KIT_WAREHOUSE; d.brushKit = KIT_TRAIN_BRUSHES;
        d.description = "Hard-hitting forward push, thunderous tom cascades, and explosive crashes.";
        d.maxHandRateHz = 13.5f; d.maxFootRateHz = 9.0f; d.handReachSpeedMps = 4.2f;
        d.weakHandPowerRatio = 0.91f;
        d.pocketDelayMs = { -2.5f, -1.0f, -3.5f, -1.0f, -2.0f, -1.5f };
        d.pushPullBias = +0.42f; d.timingVariationMs = 6.2f; d.powerVariation = 0.14f;
        d.dynamicRange = 0.62f; d.ghostNoteTendency = 0.35f; d.accentTendency = 0.95f;
        d.fillBusyness = 0.80f; d.fillSyncopation = 0.35f; d.crashTendency = 0.95f; d.flamTendency = 0.45f;
        addDrummer(d);
    }

    // 4: Casey - Open-handed technical virtuoso (linear chops & ghosted precision)
    {
        DrummerModel d;
        d.id = "casey"; d.name = "Casey - Technical";
        d.kit = KIT_PRECISION; d.brushKit = KIT_SOFT_BRUSHES;
        d.description = "Open-handed virtuoso with fast linear chops, ghost-note intricacy, and wide kit reach.";
        d.openHandedGroove = true;
        d.maxHandRateHz = 16.0f; d.maxFootRateHz = 10.5f; d.handReachSpeedMps = 5.0f;
        d.weakHandPowerRatio = 0.96f;
        d.pocketDelayMs = { -0.5f, +1.5f, -1.0f, +0.5f, 0.0f, +0.5f };
        d.pushPullBias = +0.08f; d.timingVariationMs = 3.2f; d.powerVariation = 0.09f;
        d.dynamicRange = 0.84f; d.ghostNoteTendency = 1.25f; d.accentTendency = 0.82f;
        d.fillBusyness = 0.92f; d.fillSyncopation = 0.90f; d.crashTendency = 0.72f; d.flamTendency = 0.38f;
        addDrummer(d);
    }

    // 5: Morgan - Expressive jazz / acoustic improviser (left-handed!)
    {
        DrummerModel d;
        d.id = "morgan"; d.name = "Morgan - Jazz";
        d.kit = KIT_JAZZ; d.brushKit = KIT_SOFT_BRUSHES;
        d.description = "Expressive left-handed jazz improviser with feathered kick, ride float, and interactive comping.";
        d.leftHanded = true;
        d.maxHandRateHz = 13.0f; d.maxFootRateHz = 7.2f; d.handReachSpeedMps = 3.8f;
        d.weakHandPowerRatio = 0.93f;
        d.pocketDelayMs = { +1.0f, +4.0f, -2.5f, +2.0f, -2.0f, +1.5f };
        d.pushPullBias = -0.10f; d.timingVariationMs = 7.5f; d.powerVariation = 0.20f;
        d.dynamicRange = 0.95f; d.ghostNoteTendency = 1.10f; d.accentTendency = 0.78f;
        d.fillBusyness = 0.64f; d.fillSyncopation = 0.86f; d.crashTendency = 0.40f; d.flamTendency = 0.30f;
        d.swingBias = 0.14f; d.rideTendency = 0.65f;
        addDrummer(d);
    }

    // 6: Robin - Soft brushes for ballads and jazz
    {
        DrummerModel d;
        d.id = "robin"; d.name = "Robin - Soft Brushes";
        d.kit = KIT_JAZZ; d.brushKit = KIT_SOFT_BRUSHES;
        d.description = "Stirs a steady swirl under quiet taps, leaves room, and turns phrases without a crash.";
        d.maxHandRateHz = 12.0f; d.maxFootRateHz = 7.0f; d.handReachSpeedMps = 3.3f;
        d.weakHandPowerRatio = 0.94f;
        d.pocketDelayMs = { +1.0f, +4.5f, -1.0f, +2.0f, +0.5f, +1.0f };
        d.pushPullBias = -0.12f; d.timingVariationMs = 5.0f; d.powerVariation = 0.13f;
        d.dynamicRange = 0.76f; d.ghostNoteTendency = 0.55f; d.accentTendency = 0.45f;
        d.fillBusyness = 0.42f; d.fillSyncopation = 0.45f; d.crashTendency = 0.25f; d.flamTendency = 0.12f;
        d.brushes = true;
        addDrummer(d);
    }

    // 7: Dale - Rolling train beats
    {
        DrummerModel d;
        d.id = "dale"; d.name = "Dale - Rolling Brushes";
        d.kit = KIT_ROAD; d.brushKit = KIT_TRAIN_BRUSHES;
        d.description = "Rolls both brushes in even sixteenths with strong offbeats and short snare turnarounds.";
        d.maxHandRateHz = 13.0f; d.maxFootRateHz = 7.8f; d.handReachSpeedMps = 3.6f;
        d.weakHandPowerRatio = 0.92f;
        d.pocketDelayMs = { -0.5f, +1.0f, -1.0f, +0.5f, 0.0f, 0.0f };
        d.pushPullBias = +0.05f; d.timingVariationMs = 4.0f; d.powerVariation = 0.12f;
        d.dynamicRange = 0.80f; d.ghostNoteTendency = 0.80f; d.accentTendency = 0.60f;
        d.fillBusyness = 0.58f; d.fillSyncopation = 0.40f; d.crashTendency = 0.80f; d.flamTendency = 0.25f;
        d.brushes = true;
        addDrummer(d);
    }
}

} // namespace groovemind
