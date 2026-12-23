// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// DrumKits.hpp — The sampled kits that come with GrooveMind. tools/make_drum_kits.py builds them;
// they are installed as one expansion, next to the plug-in rather than in it.

#pragma once

#include <array>
#include <cstddef>
#include <string_view>

namespace groovemind
{

// Projects save these numbers. The first four take the places of the tones the built-in kit once had:
// Acoustic, Brush, Electronic and Hybrid.
enum StockKit : int
{
    KIT_OF_THE_DRUMMER = 0, // the one the drummer brings along, or the style asks for
    KIT_SOFT_BRUSHES,
    KIT_CLUB,
    KIT_DUSTY,
    KIT_STUDIO,
    KIT_VINTAGE,
    KIT_ROAD,
    KIT_WAREHOUSE,
    KIT_PRECISION,
    KIT_JAZZ,
    KIT_TRAIN_BRUSHES,
    kNumKits
};

struct StockKitInfo
{
    const char* id;       // names it in expansion files
    const char* name;
    const char* file;     // in the pack's folder of kits
    const char* sound;    // one line for the editor
    bool        brushes;
    int         builtInTone; // what stands in for it while the pack is not installed
};

inline constexpr std::array<StockKitInfo, kNumKits> kStockKits = {{
    { "",             "Drummer's Kit",  "",                   "Whatever suits the drummer and the style", false, 0 },
    { "softbrushes",  "Soft Brushes",   "Soft_Brushes.sfz",   "Wire brushes on a deep snare",             true,  1 },
    { "club",         "Club Machine",   "Club_Machine.sfz",   "A drum machine",                           false, 2 },
    { "dusty",        "Dusty Breaks",   "Dusty_Breaks.sfz",   "Worn drums on tape",                       false, 3 },
    { "studio",       "Studio Maple",   "Studio_Maple.sfz",   "Big, clean and even",                      false, 0 },
    { "vintage",      "Dry Vintage",    "Dry_Vintage.sfz",    "Tea towels on the heads, a dead room",     false, 0 },
    { "road",         "Open Road",      "Open_Road.sfz",      "Dark and round, in a wooden room",         false, 0 },
    { "warehouse",    "Warehouse",      "Warehouse.sfz",      "Heavy drums in a big live hall",           false, 0 },
    { "precision",    "Precision",      "Precision.sfz",      "Small, fast and exact",                    false, 0 },
    { "jazz",         "Jazz Club",      "Jazz_Club.sfz",      "Tuned high, open, heard from above",       false, 0 },
    { "trainbrushes", "Train Brushes",  "Train_Brushes.sfz",  "Bright brushes, close and quick",          true,  1 },
}};

// The order to list them in.
inline constexpr std::array<int, kNumKits> kStockKitsInOrder{
    KIT_OF_THE_DRUMMER, KIT_STUDIO, KIT_VINTAGE, KIT_ROAD, KIT_WAREHOUSE, KIT_PRECISION, KIT_JAZZ,
    KIT_SOFT_BRUSHES, KIT_TRAIN_BRUSHES, KIT_DUSTY, KIT_CLUB
};

inline constexpr const char* kStockKitPackId = "com.duskaudio.groovemind.kits";

inline int stockKitById(std::string_view id, int otherwise) noexcept
{
    for (int k = 1; k < kNumKits; ++k)
        if (id == kStockKits[static_cast<size_t>(k)].id)
            return k;
    return otherwise;
}

inline const StockKitInfo& stockKit(int kit) noexcept
{
    return kStockKits[static_cast<size_t>(kit > 0 && kit < kNumKits ? kit : 0)];
}

} // namespace groovemind
