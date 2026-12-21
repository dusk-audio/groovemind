// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// GrooveMindParams.hpp — Single shared parameter table driving DAF initParameter,
// DSP normalization, MIDI CC mapping, and UI bindings so they can never drift.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace groovemind
{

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
    PARAM_FILL_INTENSITY,
    PARAM_FILL_LENGTH,
    PARAM_KICK_ENABLED,
    PARAM_SNARE_ENABLED,
    PARAM_HIHAT_ENABLED,
    PARAM_TOMS_ENABLED,
    PARAM_CYMBALS_ENABLED,
    PARAM_FOLLOW_ENABLED,
    PARAM_FOLLOW_AMOUNT,
    PARAM_FOLLOW_SENSITIVITY,
    PARAM_ARRANGER_ENABLED,
    PARAM_LIVELOOP_ENABLED,
    PARAM_DYNAMIC_SCALING,
    PARAM_ACCUMULATION,
    PARAM_MAIN_GAIN_DB,
    PARAM_DELAY_MIX,
    PARAM_FILL_TRIGGER,
    PARAM_INTERNAL_PLAY,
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
    "Hip-Hop", "R&B", "Electronic", "Latin", "Country", "Punk"
};
static constexpr uint8_t kNumStyles = 12;

static constexpr const char* kDrummerNames[] = {
    "Alex - Versatile", "Jordan - Groovy", "Sam - Steady",
    "Riley - Energetic", "Casey - Technical", "Morgan - Jazz"
};
static constexpr uint8_t kNumDrummers = 6;

static constexpr const char* kKitNames[] = {
    "Acoustic", "Brush", "Electronic", "Hybrid"
};
static constexpr uint8_t kNumKits = 4;

static constexpr const char* kSectionNames[] = {
    "Intro", "Verse", "Pre-Chorus", "Chorus", "Bridge", "Breakdown", "Outro"
};
static constexpr uint8_t kNumSections = 7;

static constexpr const char* kFillModeNames[] = {
    "Auto", "Manual", "Off"
};
static constexpr uint8_t kNumFillModes = 3;

static constexpr const char* kFillLengthNames[] = {
    "1 Beat", "2 Beats", "1 Bar", "2 Bars"
};
static constexpr uint8_t kNumFillLengths = 4;

static constexpr int kFillLengthBeats[] = { 1, 2, 4, 8 };

static constexpr ParamSpec kParamSpecs[PARAM_COUNT] = {
    { PARAM_STYLE,              "style",              "Style",              "",   ParamKind::Enum,    0.0f, 11.0f,  0.0f, kStyleNames,      kNumStyles      },
    { PARAM_DRUMMER,            "drummer",            "Drummer",            "",   ParamKind::Enum,    0.0f,  5.0f,  0.0f, kDrummerNames,    kNumDrummers    },
    { PARAM_KIT,                "kit",                "Fallback Tone",      "",   ParamKind::Enum,    0.0f,  3.0f,  0.0f, kKitNames,        kNumKits        },
    { PARAM_SECTION,            "section",            "Section",            "",   ParamKind::Enum,    0.0f,  6.0f,  1.0f, kSectionNames,    kNumSections    },
    { PARAM_COMPLEXITY,         "complexity",         "Complexity",         "",   ParamKind::Float,   0.0f,  1.0f,  0.50f, nullptr,         0               },
    { PARAM_LOUDNESS,           "loudness",           "Loudness",           "",   ParamKind::Float,   0.0f,  1.0f,  0.65f, nullptr,         0               },
    { PARAM_ENERGY,             "energy",             "Energy",             "",   ParamKind::Float,   0.0f,  1.0f,  0.60f, nullptr,         0               },
    { PARAM_GROOVE,             "groove",             "Groove Feel",        "",   ParamKind::Float,   0.0f,  1.0f,  0.70f, nullptr,         0               },
    { PARAM_PUSH_PULL,          "push_pull",          "Push / Pull",        "",   ParamKind::Float,  -1.0f,  1.0f,  0.0f,  nullptr,         0               },
    { PARAM_SWING,              "swing",              "Swing",              "",   ParamKind::Float,   0.0f,  1.0f,  0.0f,  nullptr,         0               },
    { PARAM_ACCENT_AMOUNT,      "accent_amount",      "Accent Layer",       "",   ParamKind::Float,   0.0f,  1.0f,  0.55f, nullptr,         0               },
    { PARAM_FILL_MODE,          "fill_mode",          "Fill Mode",          "",   ParamKind::Enum,    0.0f,  2.0f,  0.0f, kFillModeNames,   kNumFillModes   },
    { PARAM_FILL_INTENSITY,     "fill_intensity",     "Fill Intensity",     "",   ParamKind::Float,   0.0f,  1.0f,  0.55f, nullptr,         0               },
    { PARAM_FILL_LENGTH,        "fill_length",        "Fill Length",        "",   ParamKind::Enum,    0.0f,  3.0f,  1.0f, kFillLengthNames, kNumFillLengths },
    { PARAM_KICK_ENABLED,       "kick_enabled",       "Kick",               "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_SNARE_ENABLED,      "snare_enabled",      "Snare",              "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_HIHAT_ENABLED,      "hihat_enabled",      "Hi-Hat",             "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_TOMS_ENABLED,       "toms_enabled",       "Toms",               "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_CYMBALS_ENABLED,    "cymbals_enabled",    "Cymbals",            "",   ParamKind::Bool,    0.0f,  1.0f,  1.0f, nullptr,          0               },
    { PARAM_FOLLOW_ENABLED,     "follow_enabled",     "Follow Mode",        "",   ParamKind::Bool,    0.0f,  1.0f,  0.0f, nullptr,          0               },
    { PARAM_FOLLOW_AMOUNT,      "follow_amount",      "Follow Amount",      "",   ParamKind::Float,   0.0f,  1.0f,  0.70f, nullptr,         0               },
    { PARAM_FOLLOW_SENSITIVITY, "follow_sensitivity", "Follow Sensitivity", "",   ParamKind::Float,   0.0f,  1.0f,  0.50f, nullptr,         0               },
    { PARAM_ARRANGER_ENABLED,   "arranger_enabled",   "Arranger",           "",   ParamKind::Bool,    0.0f,  1.0f,  0.0f, nullptr,          0               },
    { PARAM_LIVELOOP_ENABLED,   "liveloop_enabled",   "LiveLoop",           "",   ParamKind::Bool,    0.0f,  1.0f,  0.0f, nullptr,          0               },
    { PARAM_DYNAMIC_SCALING,    "dynamic_scaling",    "Dynamic Layering",   "",   ParamKind::Float,   0.0f,  1.0f,  0.75f, nullptr,         0               },
    { PARAM_ACCUMULATION,       "accumulation",       "Drum Accumulation",  "",   ParamKind::Float,   0.0f,  1.0f,  0.70f, nullptr,         0               },
    { PARAM_MAIN_GAIN_DB,       "main_gain_db",       "Main Gain",          "dB", ParamKind::Float, -48.0f, 12.0f,  0.0f, nullptr,          0               },
    { PARAM_DELAY_MIX,          "delay_mix",          "Delay Mix",          "",   ParamKind::Float,   0.0f,  1.0f,  0.25f, nullptr,         0               },
    { PARAM_FILL_TRIGGER,       "fill_trigger",       "Trigger Fill",       "",   ParamKind::Trigger, 0.0f,  1.0f,  0.0f, nullptr,          0               },
    { PARAM_INTERNAL_PLAY,      "internal_play",      "Preview Play",       "",   ParamKind::Bool,    0.0f,  1.0f,  0.0f, nullptr,          0               },
};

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

inline int fillLengthIndexToBeats(int index) noexcept
{
    const int clamped = std::clamp(index, 0, static_cast<int>(kNumFillLengths) - 1);
    return kFillLengthBeats[clamped];
}

} // namespace groovemind
