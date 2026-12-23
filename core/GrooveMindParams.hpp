// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// GrooveMindParams.hpp — Single shared parameter table driving DAF initParameter,
// DSP normalization, MIDI CC mapping, and UI bindings so they can never drift.

#pragma once

#include "DrumKits.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace groovemind
{

// Hosts know their automation by these numbers and projects by the symbols in kParamSpecs. What has been
// released keeps both, and new parameters go to the end.
enum ParamIndex : uint32_t
{
    PARAM_STYLE = 0,
    PARAM_DRUMMER,
    PARAM_KIT,
    PARAM_SECTION,
    PARAM_COMPLEXITY,
    PARAM_LOUDNESS,
    PARAM_ENERGY,
    PARAM_GROOVE,
    PARAM_PUSH_PULL,
    PARAM_SWING,
    PARAM_ACCENT_AMOUNT,
    PARAM_FILL_MODE,
    PARAM_FILL_COMPLEXITY,
    PARAM_FILL_LENGTH,
    PARAM_KICK_ENABLED,
    PARAM_SNARE_ENABLED,
    PARAM_HIHAT_ENABLED,
    PARAM_TOMS_ENABLED,
    PARAM_CYMBALS_ENABLED,
    PARAM_FOLLOW_ENABLED,
    PARAM_FOLLOW_AMOUNT,
    PARAM_FOLLOW_SENSITIVITY, // does nothing any more: it keeps the numbers of those behind it
    PARAM_ARRANGER_ENABLED,
    PARAM_LIVELOOP_ENABLED,
    PARAM_DYNAMIC_SCALING,
    PARAM_ACCUMULATION,
    PARAM_MAIN_GAIN_DB,
    PARAM_DELAY_MIX,
    PARAM_FILL_TRIGGER,
    PARAM_INTERNAL_PLAY,
    PARAM_SESSION_MODE,
    PARAM_KICK_SNARE_PATTERN,
    PARAM_MANUAL_PATTERN,
    PARAM_TIMEKEEPER,
    PARAM_TIMEKEEPER_PATTERN,
    PARAM_TIMEKEEPER_ARTICULATION,
    PARAM_SNARE_ARTICULATION,
    PARAM_BRUSHES,
    PARAM_SWIRL,
    PARAM_PERCUSSION,
    PARAM_GHOST_NOTES,
    PARAM_DYNAMICS,
    PARAM_SWING_GRID,
    PARAM_TEMPO_FEEL,
    PARAM_REGION_LENGTH,
    PARAM_FILL_END,
    PARAM_FILL_AMOUNT,
    PARAM_FILL_LOCK,
    PARAM_HUMANIZE,
    PARAM_REGENERATE,
    PARAM_COUNT
};

enum class ParamKind : uint8_t
{
    Float,
    Enum,
    Bool,
    Trigger
};

struct ParamSpec
{
    uint32_t           index;
    const char*        symbol;
    const char*        name;
    const char*        unit;
    ParamKind          kind;
    float              min;
    float              max;
    float              def;
    const char* const* choices;
    uint8_t            choiceCount;
};

static constexpr const char* kStyleNames[] = {
    "Rock", "Pop", "Funk", "Soul", "Jazz", "Blues",
    "Hip-Hop", "R&B", "Electronic", "Latin", "Country", "Punk",
    "Brush Ballad", "Brush Train"
};
static constexpr uint8_t kNumStyles = 14;

static constexpr const char* kDrummerNames[] = {
    "Alex - Versatile", "Jordan - Groovy", "Sam - Steady",
    "Riley - Energetic", "Casey - Technical", "Morgan - Jazz",
    "Robin - Soft Brushes", "Dale - Rolling Brushes"
};
static constexpr uint8_t kNumDrummers = 8;

// In the order of kStockKits.
static constexpr const char* kKitNames[] = {
    kStockKits[0].name, kStockKits[1].name, kStockKits[2].name, kStockKits[3].name, kStockKits[4].name, kStockKits[5].name,
    kStockKits[6].name, kStockKits[7].name, kStockKits[8].name, kStockKits[9].name, kStockKits[10].name
};
static_assert(sizeof(kKitNames) / sizeof(kKitNames[0]) == kNumKits);

static constexpr const char* kSectionNames[] = {
    "Intro", "Verse", "Pre-Chorus", "Chorus", "Bridge", "Breakdown", "Outro"
};
static constexpr uint8_t kNumSections = 7;

static constexpr const char* kFillModeNames[] = {
    "Auto", "Manual", "Off"
};
static constexpr uint8_t kNumFillModes = 3;

static constexpr const char* kFillLengthNames[] = {
    "1 Beat", "2 Beats", "1 Bar", "2 Bars", "Auto"
};
static constexpr uint8_t kNumFillLengths = 5;

static constexpr int kFillLengthBeats[] = { 1, 2, 4, 8, 0 }; // 0 = by fill complexity and phrase position

static constexpr const char* kKickSnarePatternNames[] = {
    "Classic", "Driving", "Syncopated", "Pushed", "Busy",
    "Every Beat", "Half-Time", "Double-Time"
};
static constexpr uint8_t kNumKickSnarePatternNames = 8;

static constexpr const char* kTimekeeperNames[] = {
    "Auto", "Hi-Hat", "Toms", "Cymbals", "Snare"
};
static constexpr uint8_t kNumTimekeeperNames = 5;

static constexpr const char* kTimekeeperPatternNames[] = {
    "Style", "Quarters", "Eighths", "Eighths On-Beat", "Eighths Off-Beat",
    "Sixteenths", "Sixteenths Accented", "Gallop", "Off-Beats", "Broken"
};
static constexpr uint8_t kNumTimekeeperPatternNames = 10;

static constexpr const char* kTimekeeperArticulationNames[] = {
    "Auto", "Closed / Floor / Ride / Taps", "Open / Low / Bell / Sweeps",
    "Barks / Mid / Left Crash / Taps & Sweeps", "Pedal / Mixed / Right Crash / Rim"
};
static constexpr uint8_t kNumTimekeeperArticulationNames = 5;

static constexpr const char* kSnareArticulationNames[] = {
    "Auto", "Center", "Rimshot", "Sidestick", "High Tom"
};
static constexpr uint8_t kNumSnareArticulationNames = 5;

static constexpr const char* kPercussionNames[] = {
    "Off", "Backbeat", "Eighths", "Sixteenths"
};
static constexpr uint8_t kNumPercussionNames = 4;

static constexpr const char* kSwingGridNames[] = {
    "8th", "16th"
};
static constexpr uint8_t kNumSwingGridNames = 2;

static constexpr const char* kTempoFeelNames[] = {
    "Auto", "Normal", "Half-Time", "Double-Time"
};
static constexpr uint8_t kNumTempoFeelNames = 4;

static constexpr const char* kBrushesNames[] = {
    "Auto", "Sticks", "Brushes"
};
static constexpr uint8_t kNumBrushesNames = 3;

static constexpr const char* kRegionLengthNames[] = {
    "4 Bars", "8 Bars", "16 Bars", "32 Bars"
};
static constexpr uint8_t kNumRegionLengths = 4;
static constexpr int kRegionLengthBars[] = { 4, 8, 16, 32 };

// In the order of FillEndPreset (SessionDrummer.hpp).
static constexpr const char* kFillEndNames[] = {
    "Automatic", "Nothing", "Loud timekeeper", "Ride", "Crash", "Both crashes"
};
static constexpr uint8_t kNumFillEndNames = 6;

static constexpr ParamSpec kParamSpecs[PARAM_COUNT] = {
    { PARAM_STYLE,              "style",              "Style",              "",   ParamKind::Enum,    0.0f, 13.0f,  0.0f, kStyleNames,      kNumStyles      },
    { PARAM_DRUMMER,            "drummer",            "Drummer",            "",   ParamKind::Enum,    0.0f,  7.0f,  0.0f, kDrummerNames,    kNumDrummers    },
    { PARAM_KIT,                "kit",                "Kit",                "",   ParamKind::Enum,    0.0f,  static_cast<float>(kNumKits - 1), 0.0f, kKitNames, kNumKits     },
    { PARAM_SECTION,            "section",            "Section",            "",   ParamKind::Enum,    0.0f,  6.0f,  1.0f, kSectionNames,    kNumSections    },
    { PARAM_COMPLEXITY,         "complexity",         "Complexity",         "",   ParamKind::Float,   0.0f,  1.0f,  0.50f, nullptr,         0               },
    { PARAM_LOUDNESS,           "loudness",           "Loudness",           "",   ParamKind::Float,   0.0f,  1.0f,  0.65f, nullptr,         0               },
    { PARAM_ENERGY,             "energy",             "Intensity",          "",   ParamKind::Float,   0.0f,  1.0f,  0.60f, nullptr,         0               },
    { PARAM_GROOVE,             "groove",             "Pocket",             "",   ParamKind::Float,   0.0f,  1.0f,  0.70f, nullptr,         0               },
    { PARAM_PUSH_PULL,          "push_pull",          "Push / Pull",        "",   ParamKind::Float,  -1.0f,  1.0f,  0.0f,  nullptr,         0               },
    { PARAM_SWING,              "swing",              "Swing",              "",   ParamKind::Float,   0.0f,  1.0f,  0.0f,  nullptr,         0               },
    { PARAM_ACCENT_AMOUNT,      "accent_amount",      "Accents",            "",   ParamKind::Float,   0.0f,  1.0f,  0.55f, nullptr,         0               },
    { PARAM_FILL_MODE,          "fill_mode",          "Fill Mode",          "",   ParamKind::Enum,    0.0f,  2.0f,  0.0f, kFillModeNames,   kNumFillModes   },
    { PARAM_FILL_COMPLEXITY,    "fill_intensity",     "Fill Complexity",    "",   ParamKind::Float,   0.0f,  1.0f,  0.55f, nullptr,         0               },
    { PARAM_FILL_LENGTH,        "fill_length",        "Fill Length",        "",   ParamKind::Enum,    0.0f,  4.0f,  4.0f, kFillLengthNames, kNumFillLengths },
    { PARAM_KICK_ENABLED,       "kick_enabled",       "Kick",               "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_SNARE_ENABLED,      "snare_enabled",      "Snare",              "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_HIHAT_ENABLED,      "hihat_enabled",      "Hi-Hat",             "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_TOMS_ENABLED,       "toms_enabled",       "Toms",               "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_CYMBALS_ENABLED,    "cymbals_enabled",    "Cymbals",            "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_FOLLOW_ENABLED,     "follow_enabled",     "Follow Track",       "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_FOLLOW_AMOUNT,      "follow_amount",      "Follow Amount",      "",   ParamKind::Float,   0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_FOLLOW_SENSITIVITY, "follow_sensitivity", "Follow Sensitivity", "",   ParamKind::Float,   0.0f,  1.0f,  0.50f, nullptr,         0               },
    { PARAM_ARRANGER_ENABLED,   "arranger_enabled",   "Arranger",           "",   ParamKind::Bool,    0.0f,  1.0f,  0.0f, nullptr,          0               },
    { PARAM_LIVELOOP_ENABLED,   "liveloop_enabled",   "LiveLoop",           "",   ParamKind::Bool,    0.0f,  1.0f,  0.0f, nullptr,          0               },
    { PARAM_DYNAMIC_SCALING,    "dynamic_scaling",    "Dynamic Layering",   "",   ParamKind::Float,   0.0f,  1.0f,  0.75f, nullptr,         0               },
    { PARAM_ACCUMULATION,       "accumulation",       "Drum Accumulation",  "",   ParamKind::Float,   0.0f,  1.0f,  0.70f, nullptr,         0               },
    { PARAM_MAIN_GAIN_DB,       "main_gain_db",       "Main Gain",          "dB", ParamKind::Float, -48.0f, 12.0f, 0.0f,  nullptr,          0               },
    { PARAM_DELAY_MIX,          "delay_mix",          "Delay Mix",          "",   ParamKind::Float,   0.0f,  1.0f,  0.0f,  nullptr,         0               },
    { PARAM_FILL_TRIGGER,       "fill_trigger",       "Trigger Fill",       "",   ParamKind::Trigger, 0.0f,  1.0f,  0.0f, nullptr,          0               },
    { PARAM_INTERNAL_PLAY,      "internal_play",      "Preview Play",       "",   ParamKind::Bool,    0.0f,  1.0f,  0.0f, nullptr,          0               },
    { PARAM_SESSION_MODE,       "session_mode",       "Session Drummer",    "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_KICK_SNARE_PATTERN, "kick_snare_pattern", "Kick & Snare",       "",   ParamKind::Enum,    0.0f,  7.0f,  0.0f, kKickSnarePatternNames, kNumKickSnarePatternNames },
    { PARAM_MANUAL_PATTERN,     "manual_pattern",     "Manual Pattern",     "",   ParamKind::Bool,    0.0f,  1.0f,  0.0f, nullptr,          0               },
    { PARAM_TIMEKEEPER,         "timekeeper",         "Timekeeper",         "",   ParamKind::Enum,    0.0f,  4.0f,  0.0f, kTimekeeperNames, kNumTimekeeperNames },
    { PARAM_TIMEKEEPER_PATTERN, "timekeeper_pattern", "Timekeeper Pattern", "",   ParamKind::Enum,    0.0f,  9.0f,  0.0f, kTimekeeperPatternNames, kNumTimekeeperPatternNames },
    { PARAM_TIMEKEEPER_ARTICULATION, "timekeeper_art", "Timekeeper Sound",  "",   ParamKind::Enum,    0.0f,  4.0f,  0.0f, kTimekeeperArticulationNames, kNumTimekeeperArticulationNames },
    { PARAM_SNARE_ARTICULATION, "snare_articulation", "Snare Sound",        "",   ParamKind::Enum,    0.0f,  4.0f,  0.0f, kSnareArticulationNames, kNumSnareArticulationNames },
    { PARAM_BRUSHES,            "brushes",            "Sticks / Brushes",   "",   ParamKind::Enum,    0.0f,  2.0f,  0.0f, kBrushesNames,    kNumBrushesNames },
    { PARAM_SWIRL,              "swirl",              "Brush Swirl",        "",   ParamKind::Float,   0.0f,  1.0f,  0.50f, nullptr,         0               },
    { PARAM_PERCUSSION,         "percussion",         "Percussion",         "",   ParamKind::Enum,    0.0f,  3.0f,  0.0f, kPercussionNames, kNumPercussionNames },
    { PARAM_GHOST_NOTES,        "ghost_notes",        "Ghost Notes",        "",   ParamKind::Float,   0.0f,  1.0f,  0.30f, nullptr,         0               },
    { PARAM_DYNAMICS,           "dynamics",           "Dynamics",           "",   ParamKind::Float,   0.0f,  2.0f,  1.0f, nullptr,          0               },
    { PARAM_SWING_GRID,         "swing_grid",         "Swing Grid",         "",   ParamKind::Enum,    0.0f,  1.0f,  0.0f, kSwingGridNames,  kNumSwingGridNames },
    { PARAM_TEMPO_FEEL,         "tempo_feel",         "Tempo Feel",         "",   ParamKind::Enum,    0.0f,  3.0f,  0.0f, kTempoFeelNames,  kNumTempoFeelNames },
    { PARAM_REGION_LENGTH,      "region_length",      "Region Length",      "",   ParamKind::Enum,    0.0f,  3.0f,  1.0f, kRegionLengthNames, kNumRegionLengths },
    { PARAM_FILL_END,           "fill_end",           "Fill End",           "",   ParamKind::Enum,    0.0f,  5.0f,  0.0f, kFillEndNames,    kNumFillEndNames },
    { PARAM_FILL_AMOUNT,        "fill_amount",        "Fill Amount",        "",   ParamKind::Float,   0.0f,  1.0f,  0.30f, nullptr,         0               },
    { PARAM_FILL_LOCK,          "fill_lock",          "Lock Fills",         "",   ParamKind::Bool,    0.0f,  1.0f,  0.0f, nullptr,          0               },
    { PARAM_HUMANIZE,           "humanize",           "Humanize",           "",   ParamKind::Float,   0.0f,  1.0f,  0.50f, nullptr,         0               },
    { PARAM_REGENERATE,         "regenerate",         "Regenerate",         "",   ParamKind::Trigger, 0.0f,  1.0f,  0.0f, nullptr,          0               },
};

// Logic showed the texts of its own MIDI Mono Mode for the last but one of an instrument's 48 parameters.
// Whether it counts from the front or from the back, that place belongs to one without named choices.
static_assert(kParamSpecs[46].kind == ParamKind::Float && kParamSpecs[PARAM_COUNT - 2].kind == ParamKind::Float);

// Kept for the hosts' sake only, see ParamIndex.
constexpr bool isRetiredParam(uint32_t index) noexcept { return index == PARAM_FOLLOW_SENSITIVITY; }

inline float normalizeParamValue(uint32_t index, float value) noexcept
{
    if (index >= PARAM_COUNT)
        return 0.0f;
    const ParamSpec& spec = kParamSpecs[index];
    if (!std::isfinite(value))
        return spec.def;
    const float clamped = std::clamp(value, spec.min, spec.max);
    switch (spec.kind)
    {
    case ParamKind::Enum:
        return std::clamp(std::floor(clamped + 0.5f), spec.min, spec.max);
    case ParamKind::Bool:
    case ParamKind::Trigger:
        return clamped >= 0.5f ? 1.0f : 0.0f;
    case ParamKind::Float:
    default:
        return clamped;
    }
}

// What a menu or switch reads at `value`, or nullptr for a parameter that is just a number.
inline const char* paramValueName(uint32_t index, float value) noexcept
{
    if (index >= PARAM_COUNT)
        return nullptr;
    const ParamSpec& spec = kParamSpecs[index];
    const int choice = static_cast<int>(normalizeParamValue(index, value));
    switch (spec.kind)
    {
    case ParamKind::Enum:    return spec.choices[choice];
    case ParamKind::Bool:
    case ParamKind::Trigger: return choice != 0 ? "On" : "Off";
    case ParamKind::Float:
    default:                 return nullptr;
    }
}

// The reverse: a name in any case, or the number behind it. RT-safe.
inline bool paramValueFromName(uint32_t index, const char* text, float& value) noexcept
{
    if (text == nullptr || paramValueName(index, 0.0f) == nullptr)
        return false;
    auto lower = [](char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    const int last = static_cast<int>(kParamSpecs[index].max);
    for (int choice = 0; choice <= last; ++choice)
    {
        const char* name = paramValueName(index, static_cast<float>(choice));
        const char* at   = text;
        while (*name != '\0' && lower(*name) == lower(*at))
            ++name, ++at;
        if (*name == '\0' && *at == '\0')
        {
            value = static_cast<float>(choice);
            return true;
        }
    }
    int number = 0;
    const char* at = text;
    for (; *at >= '0' && *at <= '9' && number <= last; ++at)
        number = number * 10 + (*at - '0');
    if (at == text || *at != '\0' || number > last)
        return false;
    value = static_cast<float>(number);
    return true;
}

inline int regionLengthIndexToBars(int index) noexcept
{
    return kRegionLengthBars[std::clamp(index, 0, static_cast<int>(kNumRegionLengths) - 1)];
}

// 0 = "Auto"
inline int fillLengthIndexToBeats(int index) noexcept
{
    const int clamped = std::clamp(index, 0, static_cast<int>(kNumFillLengths) - 1);
    return kFillLengthBeats[clamped];
}

} // namespace groovemind
