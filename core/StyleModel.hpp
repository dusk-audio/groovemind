// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// StyleModel.hpp — Procedural rhythm grammar for each musical style (no static
// patterns or MIDI loops). Built-in library of 12 styles + JSON expansion loader.

#pragma once

#include "DrumTypes.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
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
};

class StyleLibrary
{
public:
    static constexpr int kMaxStyles = 32;

    StyleLibrary();

    int count() const noexcept { return count_; }
    const StyleModel& get(int index) const noexcept;
    int findById(const std::string& id) const noexcept;

    // Load an expansion StyleModel JSON file (non-RT).
    bool loadExpansionJson(const std::filesystem::path& filePath, std::string* errorOut = nullptr);
    bool addStyle(const StyleModel& model);

private:
    void initBuiltInStyles();

    std::array<StyleModel, kMaxStyles> styles_{};
    int count_ = 0;
};

} // namespace groovemind
