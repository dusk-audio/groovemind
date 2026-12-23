// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// DrumTypes.hpp — Canonical drum piece definitions, 3D kit coordinates,
// 4-limb enums, keymaps (GM & SM Drums), and fixed-capacity RT-safe bar types.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace groovemind
{

static constexpr int kNumMixerBuses = 8;

enum MixerBus : uint8_t
{
    BUS_MAIN      = 0,
    BUS_KICK      = 1,
    BUS_SNARE     = 2,
    BUS_HIHAT     = 3,
    BUS_TOMS      = 4,
    BUS_OVERHEADS = 5,
    BUS_ROOM      = 6,
    BUS_AUX_PERC  = 7
};

static constexpr const char* kMixerBusNames[kNumMixerBuses] = {
    "Main Mix", "Kick", "Snare", "Hi-Hat", "Toms", "Overheads", "Room", "Aux / Perc"
};

enum class DrumPiece : uint8_t
{
    Kick = 0,
    Snare,
    SnareRimshot,
    SnareSidestick,
    HiHatClosed,
    HiHatOpen,
    HiHatPedal,
    TomHigh,
    TomMid,
    TomLow,
    TomFloor,
    Crash1,
    Crash2,
    Ride,
    RideBell,
    AuxPerc,
    BrushSweep, // one stroke of a wire brush across the snare head
    BrushSwirl, // a brush stirring on it, for as long as DrumEvent::lengthBeats says
    Count
};

static constexpr int kNumDrumPieces = static_cast<int>(DrumPiece::Count);

enum class DrumFamily : uint8_t
{
    Kick = 0,
    Snare,
    HiHat,
    Tom,
    Cymbal,
    Perc,
    Count
};

static constexpr int kNumDrumFamilies = static_cast<int>(DrumFamily::Count);

enum class Limb : uint8_t
{
    RightHand = 0,
    LeftHand  = 1,
    RightFoot = 2,
    LeftFoot  = 3,
    Count     = 4
};

static constexpr int kNumLimbs = static_cast<int>(Limb::Count);

static constexpr const char* kLimbNames[kNumLimbs] = {
    "Right Hand", "Left Hand", "Right Foot", "Left Foot"
};

enum class EventLayer : uint8_t
{
    Groove   = 0,
    Accent   = 1,
    Fill     = 2,
    UserEdit = 3
};

static constexpr const char* kLayerNames[4] = {
    "Groove", "Accent", "Fill", "User Edit"
};

enum class KitKeymap : uint8_t
{
    GM      = 0,
    SMDrums = 1,
    Count   = 2
};

static constexpr const char* kKeymapNames[2] = {
    "General MIDI", "SM Drums"
};

struct Vec3
{
    float x = 0.0f; // Left (-) to Right (+), meters from drummer's perspective
    float y = 0.0f; // Floor (0) to Up (+), meters
    float z = 0.0f; // Back (-) to Front (+), meters away from drummer

    float distanceTo(const Vec3& o) const noexcept
    {
        const float dx = x - o.x;
        const float dy = y - o.y;
        const float dz = z - o.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
};

struct DrumPieceInfo
{
    DrumPiece   piece;
    const char* name;
    const char* shortName;
    DrumFamily  family;
    MixerBus    defaultBus;
    uint8_t     gmNote;
    uint8_t     smDrumsNote;
    uint8_t     chokeGroup;  // 0 = none, 1 = hi-hat choke
    bool        isCymbal;
    bool        isFootPiece;
    Vec3        pos3D;       // Physical 3D position in meters (drummer POV)
    float       radius3D;    // Visual drum/cymbal radius in meters
    float       height3D;    // Shell depth (0 for cymbals)
};

// Standard 5-piece studio kit geometry (right-handed layout; mirrored for lefty). Neither General
// MIDI nor SM Drums has notes for sweeps and swirls: 17 and 22 are free in both, and there are brush
// kits that have theirs on these.
static constexpr std::array<DrumPieceInfo, kNumDrumPieces> kDrumPieceInfo = {{
    { DrumPiece::Kick,           "Kick",            "Kick",    DrumFamily::Kick,   BUS_KICK,      36, 36, 0, false, true,  {  0.05f, 0.30f,  0.58f }, 0.28f, 0.44f },
    { DrumPiece::Snare,          "Snare",           "Snare",   DrumFamily::Snare,  BUS_SNARE,     38, 38, 0, false, false, { -0.24f, 0.68f,  0.34f }, 0.18f, 0.14f },
    { DrumPiece::SnareRimshot,   "Snare Rimshot",   "Rim",     DrumFamily::Snare,  BUS_SNARE,     40, 40, 0, false, false, { -0.24f, 0.70f,  0.34f }, 0.18f, 0.14f },
    { DrumPiece::SnareSidestick, "Sidestick",       "Side",    DrumFamily::Snare,  BUS_SNARE,     37, 37, 0, false, false, { -0.24f, 0.70f,  0.34f }, 0.18f, 0.14f },
    { DrumPiece::HiHatClosed,    "Hi-Hat Closed",   "Hat",     DrumFamily::HiHat,  BUS_HIHAT,     42, 42, 1, true,  false, { -0.52f, 0.90f,  0.40f }, 0.18f, 0.02f },
    { DrumPiece::HiHatOpen,      "Hi-Hat Open",     "Open",    DrumFamily::HiHat,  BUS_HIHAT,     46, 46, 1, true,  false, { -0.52f, 0.92f,  0.40f }, 0.18f, 0.04f },
    { DrumPiece::HiHatPedal,     "Hi-Hat Pedal",    "Pedal",   DrumFamily::HiHat,  BUS_HIHAT,     44, 50, 1, true,  true,  { -0.46f, 0.12f,  0.42f }, 0.12f, 0.03f },
    { DrumPiece::TomHigh,        "High Tom",        "Tom 1",   DrumFamily::Tom,    BUS_TOMS,      48, 48, 0, false, false, { -0.18f, 0.95f,  0.64f }, 0.15f, 0.22f },
    { DrumPiece::TomMid,         "Mid Tom",         "Tom 2",   DrumFamily::Tom,    BUS_TOMS,      47, 47, 0, false, false, {  0.14f, 0.93f,  0.66f }, 0.17f, 0.24f },
    { DrumPiece::TomLow,         "Low Tom",         "Tom 3",   DrumFamily::Tom,    BUS_TOMS,      45, 45, 0, false, false, {  0.44f, 0.76f,  0.50f }, 0.19f, 0.28f },
    { DrumPiece::TomFloor,       "Floor Tom",       "Floor",   DrumFamily::Tom,    BUS_TOMS,      43, 43, 0, false, false, {  0.50f, 0.66f,  0.22f }, 0.21f, 0.40f },
    { DrumPiece::Crash1,         "Crash Left",      "Crash L", DrumFamily::Cymbal, BUS_OVERHEADS, 49, 56, 0, true,  false, { -0.56f, 1.24f,  0.72f }, 0.23f, 0.01f },
    { DrumPiece::Crash2,         "Crash Right",     "Crash R", DrumFamily::Cymbal, BUS_OVERHEADS, 57, 57, 0, true,  false, {  0.54f, 1.26f,  0.72f }, 0.24f, 0.01f },
    { DrumPiece::Ride,           "Ride",            "Ride",    DrumFamily::Cymbal, BUS_OVERHEADS, 51, 62, 0, true,  false, {  0.56f, 1.06f,  0.44f }, 0.26f, 0.01f },
    { DrumPiece::RideBell,       "Ride Bell",       "Bell",    DrumFamily::Cymbal, BUS_OVERHEADS, 53, 63, 0, true,  false, {  0.56f, 1.08f,  0.44f }, 0.09f, 0.03f },
    { DrumPiece::AuxPerc,        "Aux / Perc",      "Perc",    DrumFamily::Perc,   BUS_AUX_PERC,  54, 70, 0, false, false, { -0.58f, 0.84f,  0.14f }, 0.13f, 0.06f },
    { DrumPiece::BrushSweep,     "Brush Sweep",     "Sweep",   DrumFamily::Snare,  BUS_SNARE,     17, 17, 0, false, false, { -0.24f, 0.68f,  0.34f }, 0.18f, 0.14f },
    { DrumPiece::BrushSwirl,     "Brush Swirl",     "Swirl",   DrumFamily::Snare,  BUS_SNARE,     22, 22, 0, false, false, { -0.24f, 0.68f,  0.34f }, 0.18f, 0.14f },
}};

inline const DrumPieceInfo& getPieceInfo(DrumPiece p) noexcept
{
    const auto idx = static_cast<size_t>(p);
    return kDrumPieceInfo[idx < kDrumPieceInfo.size() ? idx : 0];
}

// Sounds for as long as the hand keeps moving. Everything else is struck and rings by itself.
inline constexpr bool isSustained(DrumPiece p) noexcept
{
    return p == DrumPiece::BrushSwirl;
}

// How long a sweep or swirl lasts, in beats, where nobody says otherwise. 0 = struck.
inline constexpr float usualLengthBeats(DrumPiece p) noexcept
{
    return p == DrumPiece::BrushSweep ? 0.5f : isSustained(p) ? 1.0f : 0.0f;
}

inline uint8_t pieceToMidiNote(DrumPiece p, KitKeymap map = KitKeymap::GM) noexcept
{
    const auto& info = getPieceInfo(p);
    return (map == KitKeymap::SMDrums) ? info.smDrumsNote : info.gmNote;
}

inline DrumPiece midiNoteToPiece(int midiNote, KitKeymap map = KitKeymap::GM) noexcept
{
    if (midiNote == 17) return DrumPiece::BrushSweep;
    if (midiNote == 22) return DrumPiece::BrushSwirl;

    if (map == KitKeymap::SMDrums)
    {
        switch (midiNote)
        {
            case 35: case 36: return DrumPiece::Kick;
            case 37: return DrumPiece::SnareSidestick;
            case 38: case 41: case 52: case 53: case 64: return DrumPiece::Snare;
            case 39: case 40: case 65: return DrumPiece::SnareRimshot;
            case 42: case 44: case 51: return DrumPiece::HiHatClosed;
            case 46: case 49: return DrumPiece::HiHatOpen;
            case 50: return DrumPiece::HiHatPedal;
            case 48: return DrumPiece::TomHigh;
            case 47: return DrumPiece::TomMid;
            case 45: return DrumPiece::TomLow;
            case 43: return DrumPiece::TomFloor;
            case 54: case 55: case 56: return DrumPiece::Crash1;
            case 57: case 58: return DrumPiece::Crash2;
            case 60: case 62: return DrumPiece::Ride;
            case 61: case 63: return DrumPiece::RideBell;
            default: return DrumPiece::AuxPerc;
        }
    }

    switch (midiNote)
    {
        case 35: case 36: return DrumPiece::Kick;
        case 37: return DrumPiece::SnareSidestick;
        case 38: return DrumPiece::Snare;
        case 40: return DrumPiece::SnareRimshot;
        case 42: return DrumPiece::HiHatClosed;
        case 44: return DrumPiece::HiHatPedal;
        case 46: return DrumPiece::HiHatOpen;
        case 48: case 50: return DrumPiece::TomHigh;
        case 47: return DrumPiece::TomMid;
        case 45: return DrumPiece::TomLow;
        case 41: case 43: return DrumPiece::TomFloor;
        case 49: case 55: return DrumPiece::Crash1;
        case 57: case 52: return DrumPiece::Crash2;
        case 51: case 59: return DrumPiece::Ride;
        case 53: return DrumPiece::RideBell;
        default: return DrumPiece::AuxPerc;
    }
}

inline MixerBus pieceToMixerBus(DrumPiece p) noexcept
{
    return getPieceInfo(p).defaultBus;
}

inline DrumFamily pieceToFamily(DrumPiece p) noexcept
{
    return getPieceInfo(p).family;
}

inline Vec3 piecePosition3D(DrumPiece p, bool leftHanded) noexcept
{
    Vec3 pos = getPieceInfo(p).pos3D;
    if (leftHanded)
        pos.x = -pos.x;
    return pos;
}

struct DrumEvent
{
    double     beatPosition   = 0.0;   // Quantized beat position within bar [0, barLengthBeats)
    double     playedBeat     = 0.0;   // Feel-adjusted beat position
    float      velocity       = 0.75f; // [0.02, 1.0]
    float      timingOffsetMs = 0.0f;  // Applied feel/editor offset in ms
    DrumPiece  piece          = DrumPiece::Kick;
    Limb       limb           = Limb::RightHand;
    EventLayer layer          = EventLayer::Groove;
    uint8_t    stepIndex      = 0;     // Quantized grid step [0, subdivisions - 1]
    bool       muted          = false;
    bool       flam           = false;
    bool       overdub        = false; // Played by a second person (percussion), so it needs no limb
    bool       anchor         = false; // The groove hangs on it: claims its limb before other procedural hits
    bool       keepHand       = false; // `limb` is the hand the player means to use, not a first guess
    bool       asPlayed       = false; // From a recorded performance: real hands managed it, so it is never refused
    float      lengthBeats    = 0.0f;  // How long a sweep or swirl lasts; 0 for everything that is struck
};

// Notes that last as long as a sweep or swirl end this much early: the next one has the same pitch.
static constexpr double kNoteGapBeats = 0.02;

// Strictly allocation-free stable sort for small RT event arrays (never calls
// std::get_temporary_buffer / operator new like std::stable_sort does).
template <typename RandomIt, typename Compare>
inline void stableInsertionSort(RandomIt first, RandomIt last, Compare comp) noexcept
{
    if (first == last)
        return;
    for (auto it = first + 1; it != last; ++it)
    {
        auto key = *it;
        auto j = it;
        while (j != first && comp(key, *(j - 1)))
        {
            *j = *(j - 1);
            --j;
        }
        *j = key;
    }
}

struct ComposedBar
{
    static constexpr int kMaxEvents = 128;

    std::array<DrumEvent, kMaxEvents> events{};
    int    count          = 0;
    int    barIndex       = 0;
    int    subdivisions   = 16;   // 16 (straight 16ths) or 12 (triplet/shuffle)
    double barLengthBeats = 4.0;
    bool   isFillBar      = false;
    uint8_t fillStartStep = 16;
    int    styleIndex     = 0;
    int    drummerIndex   = 0;
    int    sectionIndex   = 1;

    void clear() noexcept
    {
        count = 0;
        isFillBar = false;
        fillStartStep = static_cast<uint8_t>(subdivisions);
    }

    bool add(const DrumEvent& ev) noexcept
    {
        if (count >= kMaxEvents)
            return false;
        events[static_cast<size_t>(count++)] = ev;
        return true;
    }

    void sortByBeat() noexcept
    {
        stableInsertionSort(events.begin(), events.begin() + count,
                            [](const DrumEvent& a, const DrumEvent& b) {
                                if (std::abs(a.beatPosition - b.beatPosition) > 1e-6)
                                    return a.beatPosition < b.beatPosition;
                                return static_cast<int>(a.layer) > static_cast<int>(b.layer);
                            });
    }

    void sortByPlayedBeat() noexcept
    {
        stableInsertionSort(events.begin(), events.begin() + count,
                            [](const DrumEvent& a, const DrumEvent& b) {
                                return a.playedBeat < b.playedBeat;
                            });
    }
};

// User edits authored in the Limb-Centric Bar Editor.
struct UserLimbEdit
{
    uint8_t   step           = 0;
    Limb      limb           = Limb::RightHand;
    DrumPiece piece          = DrumPiece::Snare;
    float     velocity       = 0.85f;
    float     timingOffsetMs = 0.0f;
    bool      muteProcedural = false; // Suppress procedural hit on this limb+step
    bool      addHit         = false; // Insert/override user hit on this limb+step
    bool      active         = false;
};

struct UserBarEditSet
{
    static constexpr int kMaxEdits = 64;
    std::array<UserLimbEdit, kMaxEdits> edits{};
    int count = 0;

    void clear() noexcept
    {
        count = 0;
    }

    UserLimbEdit* find(uint8_t step, Limb limb) noexcept
    {
        for (int i = 0; i < count; ++i)
        {
            auto& e = edits[static_cast<size_t>(i)];
            if (e.active && e.step == step && e.limb == limb)
                return &e;
        }
        return nullptr;
    }

    const UserLimbEdit* find(uint8_t step, Limb limb) const noexcept
    {
        for (int i = 0; i < count; ++i)
        {
            const auto& e = edits[static_cast<size_t>(i)];
            if (e.active && e.step == step && e.limb == limb)
                return &e;
        }
        return nullptr;
    }

    bool upsert(const UserLimbEdit& edit) noexcept
    {
        if (auto* existing = find(edit.step, edit.limb))
        {
            *existing = edit;
            existing->active = true;
            return true;
        }
        for (int i = 0; i < count; ++i)
        {
            if (!edits[static_cast<size_t>(i)].active)
            {
                edits[static_cast<size_t>(i)] = edit;
                edits[static_cast<size_t>(i)].active = true;
                return true;
            }
        }
        if (count < kMaxEdits)
        {
            edits[static_cast<size_t>(count)] = edit;
            edits[static_cast<size_t>(count)].active = true;
            ++count;
            return true;
        }
        return false;
    }

    void remove(uint8_t step, Limb limb) noexcept
    {
        if (auto* existing = find(step, limb))
            existing->active = false;
    }
};

// Deterministic fast PRNG hash for procedural per-bar musical variation (RT-safe).
inline uint32_t proceduralHash(uint32_t a, uint32_t b, uint32_t c, uint32_t d = 0x9E3779B9u) noexcept
{
    uint32_t h = a * 0x27D4EB2Du ^ (b * 0x165667B1u) ^ (c * 0x85EBCA6Bu) ^ d;
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

inline float hashToUnitFloat(uint32_t h) noexcept
{
    return static_cast<float>(h & 0x00FFFFFFu) / 16777216.0f;
}

} // namespace groovemind
