// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// RecordedFills.hpp — Fills somebody played, and how the session player picks one: it plans a fill as
// always (where, how long, how busy) and takes a recording that is close to the plan, the closer the
// more likely. When none is close it makes the fill up. Loading allocates; choosing does not and is
// safe on the audio thread.

#pragma once

#include "DrumTypes.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace groovemind
{

class JsonValue;

struct RecordedNote
{
    float     beat     = 0.0f; // from the start of the fill, as it was played: rarely on the grid
    float     velocity = 0.0f; // [0..1]
    DrumPiece piece    = DrumPiece::Snare;
};

struct RecordedFill
{
    static constexpr float    kMaxBeats = 4.0f; // a fill is planned within one bar
    static constexpr uint32_t kMaxNotes = 256;

    float beats = 1.0f;   // it ends on the accent, so it starts this much earlier
    float bpm   = 120.0f; // recorded at
    uint32_t firstNote = 0;
    uint32_t noteCount = 0;

    // Worked out by RecordedFillPool from the notes.
    float loudest  = 1.0f;  // velocity of the loudest note
    float strokes  = 1.0f;  // moments something is hit, per beat
    float busy     = 0.5f;  // place among the pool's fills, 0 = fewest strokes .. 1 = most
    float triplets = -1.0f; // how much of what lies between the beats is triplets [0..1], < 0 = nothing does
    bool  hatFoot  = false; // the recording has the foot on the hi-hat, too
    // Whether it can also be joined this many beats before its end: bit n = something is hit there.
    uint8_t joinAt = 0;
};

// Read `beats`, `bpm` and `notes` (flat list: beat, General MIDI note, velocity, beat, ...) of one fill
// and append the notes, sorted by time. False if they make no sense; `notes` is then as before.
bool readRecordedFill(const JsonValue& item, RecordedFill& fill, std::vector<RecordedNote>& notes);

struct RecordedFillPool
{
    // The audio thread looks through all of them. What comes after that many is left out.
    static constexpr size_t kMaxFills = 2048;

    std::vector<RecordedFill> fills;
    std::vector<RecordedNote> notes; // of all fills, each fill's in playing order

    // Read a pack's fills/<pool>.json (non-RT). Entries that make no sense are left out.
    bool load(const std::filesystem::path& file, std::string* errorOut = nullptr);

    // Take in the fills of `other` as well. In which order pools come together makes no difference,
    // as long as there is room for all.
    void add(const RecordedFillPool& other);

private:
    void measure();
};

struct RecordedFillRequest
{
    float  beats    = 1.0f;   // how long it should be
    bool   exact    = false;  // ... because the user said so
    float  room     = 4.0f;   // beats there are; nothing longer is chosen
    float  busy     = 0.5f;   // [0..1] as RecordedFill::busy
    bool   triplets = false;  // the bar is played in triplets
    double bpm      = 120.0;
};

struct RecordedFillChoice
{
    int   fill  = -1;   // index in the pool, -1 = none comes close
    float beats = 0.0f; // how much of it is played, counted from its end
};

// The fill to play: all of one, or the last beats of a longer one. `draw` [0..1) picks.
RecordedFillChoice chooseRecordedFill(const RecordedFillPool& pool, const RecordedFillRequest& request, float draw) noexcept;

// Path of `name` in the fills folder of a pack, empty if there is no such file or it is really somewhere else.
std::filesystem::path fillPoolPath(const std::filesystem::path& packDir, const std::string& name);

} // namespace groovemind
