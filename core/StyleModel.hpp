// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// StyleModel.hpp — Procedural rhythm grammar for each musical style (no static
// patterns or MIDI loops). Built-in library of 14 styles + JSON expansion loader.

#pragma once

#include "DrumKits.hpp"
#include "DrumTypes.hpp"
#include "RecordedFills.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace groovemind
{

enum class FillVocabulary : uint8_t
{
    TomCascade = 0,
    SnareRoll,
    LinearGroove,
    SyncopatedKickHand,
    JazzComping,
    LatinCascara,
    PunkDrive
};

// How the session player approaches a style, beyond its step weights. Negative values are
// worked out from the style's other fields when it is added to the library.
struct SessionTraits
{
    // How readily the style puts a kick on each step: 1 = first choice, 0 = never. Left empty,
    // kickWeights are used.
    std::array<float, 16> kick{};
    float sixteenths  = -1.0f; // kick thinks in eighths (0) .. in sixteenths (1)
    float busyHats    = -1.0f; // complexity from which the hat runs in sixteenths, above 1 = never
    float openHats    = -1.0f; // intensity from which the hat stays open, above 1 = never
    float ghosts      = -1.0f; // scales the Ghost Notes setting
    float phraseCrash = -1.0f; // chance that a fill inside a region ends on a crash
    float fillToms    = -1.0f; // fills stay on the snare (0) .. live on the toms (1)
    float looseness   = -1.0f; // how much a player's timing wanders: 0 = on the grid, 1 = like a band
    float halfTimeBpm = -1.0f; // tempo from which the automatic feel drops to half-time
    float swirl       = -1.0f; // with brushes, how much the free hand stirs: 0 = both hands play
    bool  brushes     = false; // played with brushes unless told otherwise
    int   kit         = KIT_OF_THE_DRUMMER; // a StockKit the style cannot do without

    // Touch, as levels before Intensity: 1 = as hard as it gets.
    float force       = -1.0f; // how hard the whole kit is played, 1 = usual
    std::array<float, 3> time{ -1.0f, -1.0f, -1.0f }; // the hand that keeps time on the beat, between beats, on sixteenths
    float timeOpen    = -1.0f; // between beats once the hat is open
    float timeRide    = -1.0f; // between beats on a ride cymbal
};

struct StyleModel
{
    static constexpr int kMaxSteps = 16;

    std::string id;
    std::string name;
    std::string category;

    // Rhythmic grid: 16 = 16th-note straight/swung, 12 = triplet / 12/8 feel.
    int   subdivisions = 16;
    float defaultSwing = 0.0f; // [0..1]
    float tempoMinBpm  = 70.0f;
    float tempoMaxBpm  = 160.0f;

    // Step-level probability weights [0..1] for procedural groove synthesis.
    // Core backbeat / anchor steps have weight >= 0.90; syncopation & ghost
    // slots scale continuously with Complexity, Energy, and bar variation.
    std::array<float, kMaxSteps> kickWeights{};
    std::array<float, kMaxSteps> snareWeights{};
    std::array<float, kMaxSteps> ghostWeights{};
    std::array<float, kMaxSteps> ostinatoWeights{};
    std::array<float, kMaxSteps> openHatWeights{};
    std::array<float, kMaxSteps> footHatWeights{};
    std::array<float, kMaxSteps> accentWeights{};
    std::array<float, kMaxSteps> percWeights{};

    // Metric velocity profile per step [0.3..1.0].
    std::array<float, kMaxSteps> metricAccent{};

    // Idiomatic orchestration preferences.
    DrumPiece primaryOstinatoPiece  = DrumPiece::HiHatClosed;
    DrumPiece chorusOstinatoPiece   = DrumPiece::Ride;
    DrumPiece softSnarePiece        = DrumPiece::SnareSidestick;
    bool      preferRimshotOnLoud   = false;
    bool      halfTimeFeel          = false;
    bool      doubleTimeHatPossible = true;
    float     syncopationBias       = 0.35f; // [0..1]
    float     ghostDensity          = 0.35f; // [0..1]
    float     crashOnPhraseStart    = 0.85f; // [0..1]
    float     tomAccentBias         = 0.25f; // [0..1]
    FillVocabulary fillVocabulary   = FillVocabulary::TomCascade;

    // Style-specific pocket character (ms, added to drummer pocket).
    float styleKickPocketMs   = 0.0f;
    float styleSnarePocketMs  = 2.0f;
    float styleHiHatPocketMs  = -1.5f;

    SessionTraits session{};

    // Fills somebody played for this style (style JSON `session.recorded_fills`, or `fills` in the
    // manifest of any pack). Without them the session player makes up its own.
    std::shared_ptr<const RecordedFillPool> recordedFills;
};

class StyleLibrary
{
public:
    static constexpr int kMaxStyles = 32;

    StyleLibrary();

    int count() const noexcept { return count_; }
    const StyleModel& get(int index) const noexcept;
    int findById(const std::string& id) const noexcept;

    // Load an expansion StyleModel JSON file (non-RT). `packDir` is the pack its recorded fills are in;
    // without it, the folder above the one of the file.
    bool loadExpansionJson(const std::filesystem::path& filePath, std::string* errorOut = nullptr,
                           const std::filesystem::path& packDir = {});
    bool addStyle(const StyleModel& model);

    // Give a style recorded fills, on top of those it has (non-RT). False if there is no such style.
    bool addFills(const std::string& styleId, const RecordedFillPool& fills);

private:
    void initBuiltInStyles();

    std::array<StyleModel, kMaxStyles> styles_{};
    int count_ = 0;
};

} // namespace groovemind
