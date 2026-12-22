// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "StyleModel.hpp"
#include "MiniJson.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace groovemind
{

namespace
{
FillVocabulary parseFillVocab(const std::string& s)
{
    if (s == "snare_roll") return FillVocabulary::SnareRoll;
    if (s == "linear")     return FillVocabulary::LinearGroove;
    if (s == "syncopated") return FillVocabulary::SyncopatedKickHand;
    if (s == "jazz")       return FillVocabulary::JazzComping;
    if (s == "latin")      return FillVocabulary::LatinCascara;
    if (s == "punk")       return FillVocabulary::PunkDrive;
    return FillVocabulary::TomCascade;
}

void loadFloatArray(const JsonValue& obj, const char* key,
                    std::array<float, StyleModel::kMaxSteps>& dst)
{
    const auto& val = obj[key];
    if (!val.isArray())
        return;
    const auto& arr = val.asArray();
    const size_t n = std::min(arr.size(), dst.size());
    for (size_t i = 0; i < n; ++i)
        dst[i] = std::clamp(arr[i].asFloat(0.0f), 0.0f, 1.0f);
}
} // namespace

StyleLibrary::StyleLibrary()
{
    initBuiltInStyles();
}

const StyleModel& StyleLibrary::get(int index) const noexcept
{
    if (count_ <= 0)
        return styles_[0];
    const int clamped = std::clamp(index, 0, count_ - 1);
    return styles_[static_cast<size_t>(clamped)];
}

int StyleLibrary::findById(const std::string& id) const noexcept
{
    for (int i = 0; i < count_; ++i)
    {
        if (styles_[static_cast<size_t>(i)].id == id)
            return i;
    }
    return -1;
}

bool StyleLibrary::addStyle(const StyleModel& model)
{
    const int existing = findById(model.id);
    if (existing >= 0)
    {
        styles_[static_cast<size_t>(existing)] = model;
        return true;
    }
    if (count_ >= kMaxStyles)
        return false;
    styles_[static_cast<size_t>(count_++)] = model;
    return true;
}

bool StyleLibrary::loadExpansionJson(const std::filesystem::path& filePath, std::string* errorOut)
{
    JsonValue root;
    if (!MiniJsonParser::parseFile(filePath, root) || !root.isObject())
    {
        if (errorOut) *errorOut = "Could not parse style model JSON";
        return false;
    }

    StyleModel m;
    m.id = root["id"].asString();
    m.name = root["name"].asString();
    m.category = root["category"].asString("Expansion");
    if (m.id.empty() || m.name.empty())
    {
        if (errorOut) *errorOut = "Style JSON missing required id or name";
        return false;
    }

    const int sub = root["subdivisions"].asInt(16);
    m.subdivisions = (sub == 12) ? 12 : 16;
    m.defaultSwing = std::clamp(root["default_swing"].asFloat(0.0f), 0.0f, 1.0f);
    m.tempoMinBpm  = root["tempo_min"].asFloat(70.0f);
    m.tempoMaxBpm  = root["tempo_max"].asFloat(160.0f);
    m.syncopationBias = std::clamp(root["syncopation_bias"].asFloat(0.35f), 0.0f, 1.0f);
    m.ghostDensity    = std::clamp(root["ghost_density"].asFloat(0.35f), 0.0f, 1.0f);
    m.crashOnPhraseStart = std::clamp(root["crash_on_phrase_start"].asFloat(0.85f), 0.0f, 1.0f);
    m.tomAccentBias   = std::clamp(root["tom_accent_bias"].asFloat(0.25f), 0.0f, 1.0f);
    m.preferRimshotOnLoud = root["prefer_rimshot_on_loud"].asBool(false);
    m.halfTimeFeel    = root["half_time"].asBool(false);
    m.fillVocabulary  = parseFillVocab(root["fill_vocabulary"].asString("tom_cascade"));
    m.styleKickPocketMs  = root["kick_pocket_ms"].asFloat(0.0f);
    m.styleSnarePocketMs = root["snare_pocket_ms"].asFloat(2.0f);
    m.styleHiHatPocketMs = root["hihat_pocket_ms"].asFloat(-1.5f);

    m.metricAccent.fill(0.70f);
    loadFloatArray(root, "kick_weights",     m.kickWeights);
    loadFloatArray(root, "snare_weights",    m.snareWeights);
    loadFloatArray(root, "ghost_weights",    m.ghostWeights);
    loadFloatArray(root, "ostinato_weights", m.ostinatoWeights);
    loadFloatArray(root, "open_hat_weights", m.openHatWeights);
    loadFloatArray(root, "foot_hat_weights", m.footHatWeights);
    loadFloatArray(root, "accent_weights",   m.accentWeights);
    loadFloatArray(root, "perc_weights",     m.percWeights);
    loadFloatArray(root, "metric_accent",    m.metricAccent);

    return addStyle(m);
}

void StyleLibrary::initBuiltInStyles()
{
    count_ = 0;

    // 0: Rock — driving 8th-note foundation, strong backbeat 2 & 4, energetic syncopated kick
    {
        StyleModel s;
        s.id = "rock"; s.name = "Rock"; s.category = "Rock";
        s.subdivisions = 16; s.defaultSwing = 0.0f; s.tempoMinBpm = 90; s.tempoMaxBpm = 155;
        s.kickWeights     = { 0.99f, 0.04f, 0.28f, 0.14f,  0.05f, 0.08f, 0.30f, 0.22f,
                              0.82f, 0.10f, 0.56f, 0.18f,  0.05f, 0.12f, 0.36f, 0.16f };
        s.snareWeights    = { 0.02f, 0.00f, 0.04f, 0.06f,  0.99f, 0.02f, 0.06f, 0.10f,
                              0.04f, 0.08f, 0.04f, 0.06f,  0.99f, 0.02f, 0.12f, 0.18f };
        s.ghostWeights    = { 0.00f, 0.08f, 0.06f, 0.14f,  0.00f, 0.16f, 0.10f, 0.32f,
                              0.00f, 0.24f, 0.08f, 0.18f,  0.00f, 0.14f, 0.12f, 0.28f };
        s.ostinatoWeights = { 0.98f, 0.14f, 0.95f, 0.14f,  0.98f, 0.14f, 0.95f, 0.16f,
                              0.98f, 0.14f, 0.95f, 0.16f,  0.98f, 0.14f, 0.95f, 0.18f };
        s.openHatWeights  = { 0.00f, 0.00f, 0.14f, 0.00f,  0.00f, 0.00f, 0.24f, 0.00f,
                              0.00f, 0.00f, 0.20f, 0.00f,  0.00f, 0.00f, 0.42f, 0.00f };
        s.footHatWeights  = { 0.10f, 0.00f, 0.00f, 0.00f,  0.30f, 0.00f, 0.00f, 0.00f,
                              0.10f, 0.00f, 0.00f, 0.00f,  0.30f, 0.00f, 0.00f, 0.00f };
        s.accentWeights   = { 0.90f, 0.00f, 0.15f, 0.00f,  0.75f, 0.00f, 0.20f, 0.00f,
                              0.55f, 0.00f, 0.30f, 0.00f,  0.78f, 0.00f, 0.35f, 0.15f };
        s.metricAccent    = { 1.00f, 0.55f, 0.78f, 0.58f,  0.96f, 0.55f, 0.76f, 0.60f,
                              0.90f, 0.55f, 0.80f, 0.58f,  0.98f, 0.56f, 0.82f, 0.62f };
        s.primaryOstinatoPiece = DrumPiece::HiHatClosed;
        s.chorusOstinatoPiece  = DrumPiece::Ride;
        s.preferRimshotOnLoud  = true;
        s.syncopationBias      = 0.35f;
        s.ghostDensity         = 0.28f;
        s.crashOnPhraseStart   = 0.92f;
        s.tomAccentBias        = 0.35f;
        s.fillVocabulary       = FillVocabulary::TomCascade;
        s.styleKickPocketMs = -0.5f; s.styleSnarePocketMs = 2.0f; s.styleHiHatPocketMs = -1.5f;
        addStyle(s);
    }

    // 1: Pop — clean modern pocket, four-on-the-floor or syncopated 16th kick, tight crisp hat
    {
        StyleModel s;
        s.id = "pop"; s.name = "Pop"; s.category = "Pop";
        s.subdivisions = 16; s.defaultSwing = 0.0f; s.tempoMinBpm = 95; s.tempoMaxBpm = 135;
        s.kickWeights     = { 0.99f, 0.02f, 0.18f, 0.26f,  0.25f, 0.04f, 0.38f, 0.10f,
                              0.86f, 0.04f, 0.44f, 0.14f,  0.22f, 0.06f, 0.24f, 0.18f };
        s.snareWeights    = { 0.00f, 0.00f, 0.00f, 0.02f,  0.99f, 0.00f, 0.04f, 0.08f,
                              0.02f, 0.02f, 0.00f, 0.04f,  0.99f, 0.00f, 0.08f, 0.10f };
        s.ghostWeights    = { 0.00f, 0.06f, 0.04f, 0.12f,  0.00f, 0.10f, 0.06f, 0.22f,
                              0.00f, 0.16f, 0.04f, 0.14f,  0.00f, 0.10f, 0.08f, 0.16f };
        s.ostinatoWeights = { 0.96f, 0.38f, 0.94f, 0.36f,  0.96f, 0.38f, 0.94f, 0.38f,
                              0.96f, 0.38f, 0.94f, 0.36f,  0.96f, 0.38f, 0.94f, 0.40f };
        s.openHatWeights  = { 0.00f, 0.00f, 0.22f, 0.00f,  0.00f, 0.00f, 0.20f, 0.00f,
                              0.00f, 0.00f, 0.26f, 0.00f,  0.00f, 0.00f, 0.46f, 0.00f };
        s.percWeights     = { 0.08f, 0.00f, 0.24f, 0.00f,  0.55f, 0.00f, 0.20f, 0.00f,
                              0.10f, 0.00f, 0.24f, 0.00f,  0.55f, 0.00f, 0.24f, 0.00f };
        s.accentWeights   = { 0.85f, 0.00f, 0.20f, 0.10f,  0.80f, 0.00f, 0.20f, 0.00f,
                              0.60f, 0.00f, 0.28f, 0.00f,  0.82f, 0.00f, 0.30f, 0.10f };
        s.metricAccent    = { 1.00f, 0.50f, 0.76f, 0.52f,  0.96f, 0.50f, 0.74f, 0.54f,
                              0.88f, 0.50f, 0.76f, 0.52f,  0.96f, 0.52f, 0.78f, 0.56f };
        s.primaryOstinatoPiece = DrumPiece::HiHatClosed;
        s.chorusOstinatoPiece  = DrumPiece::HiHatClosed;
        s.syncopationBias      = 0.32f;
        s.ghostDensity         = 0.22f;
        s.crashOnPhraseStart   = 0.80f;
        s.fillVocabulary       = FillVocabulary::TomCascade;
        s.styleKickPocketMs = 0.0f; s.styleSnarePocketMs = 1.0f; s.styleHiHatPocketMs = -1.0f;
        addStyle(s);
    }

    // 2: Funk — crisp 16th-note linear/syncopated pocket, busy ghost notes, barking hi-hat
    {
        StyleModel s;
        s.id = "funk"; s.name = "Funk"; s.category = "Funk";
        s.subdivisions = 16; s.defaultSwing = 0.12f; s.tempoMinBpm = 88; s.tempoMaxBpm = 122;
        s.kickWeights     = { 0.99f, 0.08f, 0.38f, 0.30f,  0.04f, 0.14f, 0.28f, 0.44f,
                              0.32f, 0.22f, 0.76f, 0.34f,  0.04f, 0.18f, 0.36f, 0.26f };
        s.snareWeights    = { 0.00f, 0.00f, 0.04f, 0.06f,  0.99f, 0.00f, 0.04f, 0.26f,
                              0.00f, 0.24f, 0.04f, 0.06f,  0.99f, 0.00f, 0.10f, 0.22f };
        s.ghostWeights    = { 0.00f, 0.24f, 0.14f, 0.42f,  0.00f, 0.36f, 0.18f, 0.72f,
                              0.12f, 0.68f, 0.14f, 0.44f,  0.00f, 0.38f, 0.18f, 0.62f };
        s.ostinatoWeights = { 0.98f, 0.76f, 0.96f, 0.72f,  0.96f, 0.76f, 0.96f, 0.64f,
                              0.98f, 0.68f, 0.96f, 0.74f,  0.96f, 0.76f, 0.96f, 0.70f };
        s.openHatWeights  = { 0.00f, 0.00f, 0.32f, 0.12f,  0.00f, 0.00f, 0.38f, 0.00f,
                              0.00f, 0.00f, 0.34f, 0.00f,  0.00f, 0.00f, 0.56f, 0.14f };
        s.percWeights     = { 0.18f, 0.00f, 0.28f, 0.14f,  0.22f, 0.00f, 0.30f, 0.18f,
                              0.22f, 0.00f, 0.28f, 0.14f,  0.24f, 0.00f, 0.32f, 0.14f };
        s.accentWeights   = { 0.92f, 0.00f, 0.35f, 0.22f,  0.88f, 0.00f, 0.35f, 0.30f,
                              0.45f, 0.28f, 0.52f, 0.22f,  0.90f, 0.00f, 0.48f, 0.25f };
        s.metricAccent    = { 1.00f, 0.46f, 0.74f, 0.54f,  0.98f, 0.46f, 0.76f, 0.64f,
                              0.86f, 0.58f, 0.80f, 0.54f,  0.98f, 0.48f, 0.80f, 0.60f };
        s.primaryOstinatoPiece = DrumPiece::HiHatClosed;
        s.chorusOstinatoPiece  = DrumPiece::HiHatClosed;
        s.preferRimshotOnLoud  = true;
        s.syncopationBias      = 0.78f;
        s.ghostDensity         = 0.82f;
        s.crashOnPhraseStart   = 0.68f;
        s.fillVocabulary       = FillVocabulary::LinearGroove;
        s.styleKickPocketMs = -1.5f; s.styleSnarePocketMs = 3.0f; s.styleHiHatPocketMs = -2.0f;
        addStyle(s);
    }

    // 3: Soul — warm laid-back groove, deep snare pocket, tasteful ghost notes, lush open hats
    {
        StyleModel s;
        s.id = "soul"; s.name = "Soul"; s.category = "Soul";
        s.subdivisions = 16; s.defaultSwing = 0.24f; s.tempoMinBpm = 68; s.tempoMaxBpm = 108;
        s.kickWeights     = { 0.98f, 0.02f, 0.22f, 0.34f,  0.04f, 0.06f, 0.32f, 0.28f,
                              0.46f, 0.14f, 0.74f, 0.22f,  0.04f, 0.10f, 0.26f, 0.18f };
        s.snareWeights    = { 0.00f, 0.00f, 0.02f, 0.04f,  0.99f, 0.00f, 0.04f, 0.12f,
                              0.02f, 0.14f, 0.02f, 0.04f,  0.99f, 0.00f, 0.08f, 0.14f };
        s.ghostWeights    = { 0.00f, 0.14f, 0.10f, 0.28f,  0.00f, 0.22f, 0.14f, 0.48f,
                              0.06f, 0.44f, 0.10f, 0.28f,  0.00f, 0.24f, 0.14f, 0.38f };
        s.ostinatoWeights = { 0.94f, 0.34f, 0.90f, 0.34f,  0.94f, 0.34f, 0.90f, 0.36f,
                              0.94f, 0.34f, 0.90f, 0.34f,  0.94f, 0.34f, 0.90f, 0.38f };
        s.openHatWeights  = { 0.00f, 0.00f, 0.18f, 0.00f,  0.00f, 0.00f, 0.28f, 0.00f,
                              0.00f, 0.00f, 0.22f, 0.00f,  0.00f, 0.00f, 0.38f, 0.00f };
        s.percWeights     = { 0.00f, 0.00f, 0.16f, 0.00f,  0.65f, 0.00f, 0.16f, 0.00f,
                              0.00f, 0.00f, 0.16f, 0.00f,  0.65f, 0.00f, 0.16f, 0.00f };
        s.accentWeights   = { 0.80f, 0.00f, 0.22f, 0.18f,  0.88f, 0.00f, 0.25f, 0.14f,
                              0.50f, 0.14f, 0.42f, 0.12f,  0.88f, 0.00f, 0.30f, 0.14f };
        s.metricAccent    = { 0.98f, 0.44f, 0.72f, 0.52f,  0.98f, 0.46f, 0.74f, 0.56f,
                              0.84f, 0.52f, 0.78f, 0.50f,  0.98f, 0.46f, 0.76f, 0.54f };
        s.primaryOstinatoPiece = DrumPiece::HiHatClosed;
        s.chorusOstinatoPiece  = DrumPiece::Ride;
        s.syncopationBias      = 0.54f;
        s.ghostDensity         = 0.58f;
        s.crashOnPhraseStart   = 0.65f;
        s.fillVocabulary       = FillVocabulary::SnareRoll;
        s.styleKickPocketMs = 1.5f; s.styleSnarePocketMs = 7.5f; s.styleHiHatPocketMs = -0.5f;
        addStyle(s);
    }

    // 4: Jazz — 12-step triplet swing ride spang-a-lang, 2 & 4 foot hi-hat, interactive comping
    {
        StyleModel s;
        s.id = "jazz"; s.name = "Jazz"; s.category = "Jazz";
        s.subdivisions = 12; s.defaultSwing = 0.65f; s.tempoMinBpm = 80; s.tempoMaxBpm = 240;
        // 12 steps = 4 beats * 3 triplets: 0(1),1(1t),2(1a), 3(2),4(2t),5(2a), 6(3),7(3t),8(3a), 9(4),10(4t),11(4a)
        s.kickWeights     = { 0.55f, 0.06f, 0.24f,  0.14f, 0.08f, 0.26f,  0.42f, 0.08f, 0.28f,  0.14f, 0.08f, 0.34f, 0,0,0,0 };
        s.snareWeights    = { 0.08f, 0.14f, 0.32f,  0.16f, 0.18f, 0.42f,  0.14f, 0.16f, 0.36f,  0.22f, 0.18f, 0.44f, 0,0,0,0 };
        s.ghostWeights    = { 0.10f, 0.28f, 0.38f,  0.12f, 0.32f, 0.36f,  0.10f, 0.30f, 0.40f,  0.14f, 0.34f, 0.38f, 0,0,0,0 };
        s.ostinatoWeights = { 0.99f, 0.04f, 0.14f,  0.99f, 0.04f, 0.96f,  0.99f, 0.04f, 0.18f,  0.99f, 0.04f, 0.96f, 0,0,0,0 };
        s.openHatWeights  = { 0.00f, 0.00f, 0.06f,  0.00f, 0.00f, 0.08f,  0.00f, 0.00f, 0.06f,  0.00f, 0.00f, 0.10f, 0,0,0,0 };
        s.footHatWeights  = { 0.06f, 0.00f, 0.00f,  0.99f, 0.00f, 0.00f,  0.06f, 0.00f, 0.00f,  0.99f, 0.00f, 0.00f, 0,0,0,0 };
        s.accentWeights   = { 0.50f, 0.00f, 0.38f,  0.60f, 0.00f, 0.52f,  0.48f, 0.00f, 0.42f,  0.62f, 0.00f, 0.58f, 0,0,0,0 };
        s.metricAccent    = { 0.88f, 0.48f, 0.68f,  0.94f, 0.48f, 0.82f,  0.86f, 0.48f, 0.70f,  0.94f, 0.50f, 0.84f, 0.6f,0.6f,0.6f,0.6f };
        s.primaryOstinatoPiece = DrumPiece::Ride;
        s.chorusOstinatoPiece  = DrumPiece::Ride;
        s.softSnarePiece       = DrumPiece::Snare;
        s.syncopationBias      = 0.84f;
        s.ghostDensity         = 0.66f;
        s.crashOnPhraseStart   = 0.35f;
        s.tomAccentBias        = 0.45f;
        s.fillVocabulary       = FillVocabulary::JazzComping;
        s.styleKickPocketMs = 1.0f; s.styleSnarePocketMs = 3.5f; s.styleHiHatPocketMs = -2.5f;
        addStyle(s);
    }

    // 5: Blues — 12-step shuffle pocket, heavy 2 & 4 snare, gritty ride/hat shuffle
    {
        StyleModel s;
        s.id = "blues"; s.name = "Blues"; s.category = "Blues";
        s.subdivisions = 12; s.defaultSwing = 0.72f; s.tempoMinBpm = 58; s.tempoMaxBpm = 135;
        s.kickWeights     = { 0.99f, 0.00f, 0.30f,  0.06f, 0.00f, 0.24f,  0.88f, 0.00f, 0.42f,  0.08f, 0.00f, 0.36f, 0,0,0,0 };
        s.snareWeights    = { 0.00f, 0.00f, 0.06f,  0.99f, 0.00f, 0.14f,  0.02f, 0.00f, 0.08f,  0.99f, 0.00f, 0.24f, 0,0,0,0 };
        s.ghostWeights    = { 0.00f, 0.16f, 0.22f,  0.00f, 0.20f, 0.34f,  0.00f, 0.16f, 0.26f,  0.00f, 0.22f, 0.32f, 0,0,0,0 };
        s.ostinatoWeights = { 0.99f, 0.12f, 0.96f,  0.99f, 0.12f, 0.96f,  0.99f, 0.12f, 0.96f,  0.99f, 0.12f, 0.96f, 0,0,0,0 };
        s.openHatWeights  = { 0.00f, 0.00f, 0.12f,  0.00f, 0.00f, 0.16f,  0.00f, 0.00f, 0.18f,  0.00f, 0.00f, 0.32f, 0,0,0,0 };
        s.footHatWeights  = { 0.00f, 0.00f, 0.00f,  0.65f, 0.00f, 0.00f,  0.00f, 0.00f, 0.00f,  0.65f, 0.00f, 0.00f, 0,0,0,0 };
        s.accentWeights   = { 0.85f, 0.00f, 0.24f,  0.92f, 0.00f, 0.28f,  0.72f, 0.00f, 0.30f,  0.92f, 0.00f, 0.36f, 0,0,0,0 };
        s.metricAccent    = { 1.00f, 0.45f, 0.74f,  0.98f, 0.46f, 0.76f,  0.90f, 0.46f, 0.76f,  0.98f, 0.48f, 0.78f, 0.6f,0.6f,0.6f,0.6f };
        s.primaryOstinatoPiece = DrumPiece::HiHatClosed;
        s.chorusOstinatoPiece  = DrumPiece::Ride;
        s.syncopationBias      = 0.40f;
        s.ghostDensity         = 0.46f;
        s.crashOnPhraseStart   = 0.70f;
        s.fillVocabulary       = FillVocabulary::SnareRoll;
        s.styleKickPocketMs = 2.0f; s.styleSnarePocketMs = 6.0f; s.styleHiHatPocketMs = 1.0f;
        addStyle(s);
    }

    // 6: Hip-Hop — deep boom-bap / modern pocket, heavy syncopated kick, crispy snare, Dilla sway
    {
        StyleModel s;
        s.id = "hiphop"; s.name = "Hip-Hop"; s.category = "Urban";
        s.subdivisions = 16; s.defaultSwing = 0.36f; s.tempoMinBpm = 72; s.tempoMaxBpm = 108;
        s.kickWeights     = { 0.99f, 0.04f, 0.14f, 0.48f,  0.02f, 0.04f, 0.18f, 0.42f,
                              0.52f, 0.12f, 0.82f, 0.24f,  0.02f, 0.08f, 0.32f, 0.34f };
        s.snareWeights    = { 0.00f, 0.00f, 0.00f, 0.02f,  0.99f, 0.00f, 0.02f, 0.06f,
                              0.00f, 0.08f, 0.00f, 0.04f,  0.99f, 0.00f, 0.06f, 0.12f };
        s.ghostWeights    = { 0.00f, 0.08f, 0.04f, 0.16f,  0.00f, 0.10f, 0.06f, 0.32f,
                              0.00f, 0.24f, 0.06f, 0.18f,  0.00f, 0.12f, 0.08f, 0.24f };
        s.ostinatoWeights = { 0.96f, 0.44f, 0.94f, 0.48f,  0.96f, 0.42f, 0.94f, 0.50f,
                              0.96f, 0.44f, 0.94f, 0.48f,  0.96f, 0.44f, 0.94f, 0.56f };
        s.openHatWeights  = { 0.00f, 0.00f, 0.16f, 0.00f,  0.00f, 0.00f, 0.30f, 0.00f,
                              0.00f, 0.00f, 0.20f, 0.00f,  0.00f, 0.00f, 0.46f, 0.00f };
        s.percWeights     = { 0.06f, 0.00f, 0.10f, 0.08f,  0.40f, 0.00f, 0.10f, 0.12f,
                              0.08f, 0.00f, 0.12f, 0.08f,  0.42f, 0.00f, 0.16f, 0.10f };
        s.accentWeights   = { 0.92f, 0.00f, 0.12f, 0.32f,  0.95f, 0.00f, 0.18f, 0.24f,
                              0.52f, 0.00f, 0.58f, 0.16f,  0.95f, 0.00f, 0.32f, 0.20f };
        s.metricAccent    = { 1.00f, 0.44f, 0.72f, 0.58f,  0.98f, 0.44f, 0.70f, 0.58f,
                              0.86f, 0.48f, 0.80f, 0.54f,  0.98f, 0.46f, 0.74f, 0.60f };
        s.primaryOstinatoPiece = DrumPiece::HiHatClosed;
        s.chorusOstinatoPiece  = DrumPiece::HiHatClosed;
        s.syncopationBias      = 0.68f;
        s.ghostDensity         = 0.42f;
        s.crashOnPhraseStart   = 0.55f;
        s.fillVocabulary       = FillVocabulary::SyncopatedKickHand;
        s.styleKickPocketMs = 2.0f; s.styleSnarePocketMs = 8.5f; s.styleHiHatPocketMs = -1.5f;
        addStyle(s);
    }

    // 7: R&B — neo-soul / modern R&B, ultra-deep pocket, off-grid 16th syncopation & delicate hats
    {
        StyleModel s;
        s.id = "rnb"; s.name = "R&B"; s.category = "Urban";
        s.subdivisions = 16; s.defaultSwing = 0.42f; s.tempoMinBpm = 66; s.tempoMaxBpm = 104;
        s.kickWeights     = { 0.98f, 0.04f, 0.12f, 0.42f,  0.02f, 0.06f, 0.22f, 0.38f,
                              0.30f, 0.18f, 0.78f, 0.28f,  0.02f, 0.12f, 0.24f, 0.26f };
        s.snareWeights    = { 0.00f, 0.00f, 0.00f, 0.04f,  0.98f, 0.00f, 0.04f, 0.10f,
                              0.00f, 0.12f, 0.00f, 0.06f,  0.98f, 0.00f, 0.08f, 0.12f };
        s.ghostWeights    = { 0.00f, 0.12f, 0.08f, 0.26f,  0.00f, 0.20f, 0.12f, 0.48f,
                              0.04f, 0.42f, 0.08f, 0.30f,  0.00f, 0.22f, 0.10f, 0.36f };
        s.ostinatoWeights = { 0.92f, 0.56f, 0.88f, 0.52f,  0.92f, 0.54f, 0.88f, 0.50f,
                              0.92f, 0.54f, 0.88f, 0.52f,  0.92f, 0.56f, 0.88f, 0.58f };
        s.openHatWeights  = { 0.00f, 0.00f, 0.14f, 0.00f,  0.00f, 0.00f, 0.26f, 0.00f,
                              0.00f, 0.00f, 0.18f, 0.00f,  0.00f, 0.00f, 0.34f, 0.00f };
        s.accentWeights   = { 0.86f, 0.00f, 0.16f, 0.26f,  0.90f, 0.00f, 0.20f, 0.18f,
                              0.44f, 0.14f, 0.46f, 0.16f,  0.90f, 0.00f, 0.26f, 0.18f };
        s.metricAccent    = { 0.98f, 0.42f, 0.68f, 0.54f,  0.96f, 0.42f, 0.70f, 0.56f,
                              0.82f, 0.48f, 0.76f, 0.52f,  0.96f, 0.44f, 0.72f, 0.56f };
        s.primaryOstinatoPiece = DrumPiece::HiHatClosed;
        s.chorusOstinatoPiece  = DrumPiece::HiHatClosed;
        s.softSnarePiece       = DrumPiece::SnareSidestick;
        s.syncopationBias      = 0.66f;
        s.ghostDensity         = 0.56f;
        s.crashOnPhraseStart   = 0.48f;
        s.fillVocabulary       = FillVocabulary::LinearGroove;
        s.styleKickPocketMs = 2.5f; s.styleSnarePocketMs = 9.0f; s.styleHiHatPocketMs = -1.0f;
        addStyle(s);
    }

    // 8: Electronic — four-on-the-floor / breakbeat hybrid, surgical precision, offbeat open hats
    {
        StyleModel s;
        s.id = "electronic"; s.name = "Electronic"; s.category = "Electronic";
        s.subdivisions = 16; s.defaultSwing = 0.04f; s.tempoMinBpm = 115; s.tempoMaxBpm = 140;
        s.kickWeights     = { 0.99f, 0.04f, 0.14f, 0.18f,  0.94f, 0.04f, 0.16f, 0.18f,
                              0.99f, 0.04f, 0.16f, 0.22f,  0.94f, 0.06f, 0.22f, 0.26f };
        s.snareWeights    = { 0.00f, 0.00f, 0.04f, 0.04f,  0.96f, 0.00f, 0.06f, 0.12f,
                              0.00f, 0.04f, 0.04f, 0.08f,  0.96f, 0.00f, 0.10f, 0.16f };
        s.ghostWeights    = { 0.00f, 0.10f, 0.06f, 0.16f,  0.00f, 0.10f, 0.08f, 0.22f,
                              0.00f, 0.12f, 0.08f, 0.18f,  0.00f, 0.12f, 0.10f, 0.24f };
        s.ostinatoWeights = { 0.65f, 0.58f, 0.99f, 0.56f,  0.65f, 0.58f, 0.99f, 0.56f,
                              0.65f, 0.58f, 0.99f, 0.56f,  0.65f, 0.58f, 0.99f, 0.62f };
        s.openHatWeights  = { 0.00f, 0.00f, 0.88f, 0.00f,  0.00f, 0.00f, 0.88f, 0.00f,
                              0.00f, 0.00f, 0.88f, 0.00f,  0.00f, 0.00f, 0.92f, 0.00f };
        s.percWeights     = { 0.16f, 0.20f, 0.30f, 0.24f,  0.45f, 0.18f, 0.32f, 0.24f,
                              0.16f, 0.22f, 0.30f, 0.26f,  0.45f, 0.20f, 0.36f, 0.28f };
        s.accentWeights   = { 0.92f, 0.00f, 0.64f, 0.12f,  0.90f, 0.00f, 0.64f, 0.14f,
                              0.92f, 0.00f, 0.64f, 0.16f,  0.90f, 0.00f, 0.68f, 0.20f };
        s.metricAccent    = { 1.00f, 0.52f, 0.88f, 0.56f,  0.96f, 0.52f, 0.88f, 0.56f,
                              0.98f, 0.52f, 0.88f, 0.58f,  0.96f, 0.54f, 0.90f, 0.60f };
        s.primaryOstinatoPiece = DrumPiece::HiHatClosed;
        s.chorusOstinatoPiece  = DrumPiece::HiHatClosed;
        s.syncopationBias      = 0.45f;
        s.ghostDensity         = 0.24f;
        s.crashOnPhraseStart   = 0.78f;
        s.fillVocabulary       = FillVocabulary::SnareRoll;
        s.styleKickPocketMs = 0.0f; s.styleSnarePocketMs = 0.0f; s.styleHiHatPocketMs = 0.0f;
        addStyle(s);
    }

    // 9: Latin — Afro-Cuban / Bossa / Songo inspired clave-aligned groove, tumbao kick, cascara/ride
    {
        StyleModel s;
        s.id = "latin"; s.name = "Latin"; s.category = "World";
        s.subdivisions = 16; s.defaultSwing = 0.0f; s.tempoMinBpm = 92; s.tempoMaxBpm = 148;
        s.kickWeights     = { 0.92f, 0.00f, 0.14f, 0.78f,  0.22f, 0.00f, 0.84f, 0.08f,
                              0.72f, 0.00f, 0.14f, 0.78f,  0.24f, 0.00f, 0.86f, 0.10f };
        s.snareWeights    = { 0.76f, 0.00f, 0.08f, 0.66f,  0.14f, 0.00f, 0.72f, 0.12f,
                              0.10f, 0.00f, 0.68f, 0.10f,  0.64f, 0.00f, 0.16f, 0.22f };
        s.ghostWeights    = { 0.00f, 0.22f, 0.18f, 0.16f,  0.24f, 0.28f, 0.12f, 0.34f,
                              0.18f, 0.32f, 0.14f, 0.22f,  0.14f, 0.30f, 0.22f, 0.36f };
        s.ostinatoWeights = { 0.98f, 0.30f, 0.94f, 0.42f,  0.96f, 0.26f, 0.94f, 0.46f,
                              0.98f, 0.30f, 0.94f, 0.42f,  0.96f, 0.26f, 0.94f, 0.46f };
        s.footHatWeights  = { 0.20f, 0.00f, 0.00f, 0.00f,  0.86f, 0.00f, 0.00f, 0.00f,
                              0.20f, 0.00f, 0.00f, 0.00f,  0.86f, 0.00f, 0.00f, 0.00f };
        s.percWeights     = { 0.88f, 0.00f, 0.32f, 0.74f,  0.24f, 0.00f, 0.76f, 0.20f,
                              0.44f, 0.00f, 0.74f, 0.22f,  0.68f, 0.00f, 0.34f, 0.24f };
        s.accentWeights   = { 0.86f, 0.00f, 0.26f, 0.74f,  0.35f, 0.00f, 0.78f, 0.20f,
                              0.55f, 0.00f, 0.70f, 0.24f,  0.68f, 0.00f, 0.42f, 0.20f };
        s.metricAccent    = { 0.96f, 0.50f, 0.74f, 0.84f,  0.76f, 0.52f, 0.86f, 0.56f,
                              0.88f, 0.50f, 0.82f, 0.62f,  0.84f, 0.52f, 0.82f, 0.58f };
        s.primaryOstinatoPiece = DrumPiece::Ride;
        s.chorusOstinatoPiece  = DrumPiece::RideBell;
        s.softSnarePiece       = DrumPiece::SnareSidestick;
        s.syncopationBias      = 0.86f;
        s.ghostDensity         = 0.54f;
        s.crashOnPhraseStart   = 0.60f;
        s.tomAccentBias        = 0.58f;
        s.fillVocabulary       = FillVocabulary::LatinCascara;
        s.styleKickPocketMs = -1.0f; s.styleSnarePocketMs = 0.5f; s.styleHiHatPocketMs = -2.0f;
        addStyle(s);
    }

    // 10: Country — train beat / two-step pocket, brisk 16th brushed/ghosted snare, solid 1 & 3 kick
    {
        StyleModel s;
        s.id = "country"; s.name = "Country"; s.category = "Country";
        s.subdivisions = 16; s.defaultSwing = 0.08f; s.tempoMinBpm = 86; s.tempoMaxBpm = 148;
        s.kickWeights     = { 0.99f, 0.00f, 0.10f, 0.08f,  0.04f, 0.00f, 0.18f, 0.10f,
                              0.98f, 0.00f, 0.16f, 0.08f,  0.04f, 0.00f, 0.24f, 0.14f };
        s.snareWeights    = { 0.00f, 0.00f, 0.06f, 0.04f,  0.99f, 0.00f, 0.08f, 0.06f,
                              0.00f, 0.00f, 0.06f, 0.04f,  0.99f, 0.00f, 0.10f, 0.12f };
        s.ghostWeights    = { 0.34f, 0.30f, 0.38f, 0.32f,  0.00f, 0.34f, 0.38f, 0.34f,
                              0.34f, 0.30f, 0.38f, 0.32f,  0.00f, 0.34f, 0.38f, 0.36f };
        s.ostinatoWeights = { 0.96f, 0.18f, 0.94f, 0.18f,  0.96f, 0.18f, 0.94f, 0.18f,
                              0.96f, 0.18f, 0.94f, 0.18f,  0.96f, 0.18f, 0.94f, 0.20f };
        s.openHatWeights  = { 0.00f, 0.00f, 0.10f, 0.00f,  0.00f, 0.00f, 0.14f, 0.00f,
                              0.00f, 0.00f, 0.12f, 0.00f,  0.00f, 0.00f, 0.26f, 0.00f };
        s.accentWeights   = { 0.88f, 0.00f, 0.18f, 0.00f,  0.94f, 0.00f, 0.20f, 0.00f,
                              0.86f, 0.00f, 0.20f, 0.00f,  0.94f, 0.00f, 0.24f, 0.00f };
        s.metricAccent    = { 1.00f, 0.48f, 0.74f, 0.50f,  0.98f, 0.48f, 0.74f, 0.50f,
                              0.94f, 0.48f, 0.74f, 0.50f,  0.98f, 0.50f, 0.76f, 0.52f };
        s.primaryOstinatoPiece = DrumPiece::HiHatClosed;
        s.chorusOstinatoPiece  = DrumPiece::Ride;
        s.softSnarePiece       = DrumPiece::SnareSidestick;
        s.syncopationBias      = 0.24f;
        s.ghostDensity         = 0.60f;
        s.crashOnPhraseStart   = 0.72f;
        s.fillVocabulary       = FillVocabulary::SnareRoll;
        s.styleKickPocketMs = -1.0f; s.styleSnarePocketMs = 1.5f; s.styleHiHatPocketMs = -1.5f;
        addStyle(s);
    }

    // 11: Punk — high-velocity driving D-beat / skate punk push, relentless open hat & snare
    {
        StyleModel s;
        s.id = "punk"; s.name = "Punk"; s.category = "Rock";
        s.subdivisions = 16; s.defaultSwing = 0.0f; s.tempoMinBpm = 140; s.tempoMaxBpm = 210;
        s.kickWeights     = { 0.99f, 0.06f, 0.42f, 0.26f,  0.04f, 0.14f, 0.52f, 0.34f,
                              0.92f, 0.10f, 0.68f, 0.28f,  0.04f, 0.16f, 0.48f, 0.30f };
        s.snareWeights    = { 0.00f, 0.00f, 0.06f, 0.04f,  0.99f, 0.00f, 0.10f, 0.12f,
                              0.02f, 0.06f, 0.06f, 0.04f,  0.99f, 0.00f, 0.14f, 0.22f };
        s.ghostWeights    = { 0.00f, 0.04f, 0.04f, 0.08f,  0.00f, 0.06f, 0.06f, 0.14f,
                              0.00f, 0.08f, 0.04f, 0.08f,  0.00f, 0.08f, 0.06f, 0.16f };
        s.ostinatoWeights = { 0.99f, 0.10f, 0.98f, 0.10f,  0.99f, 0.10f, 0.98f, 0.12f,
                              0.99f, 0.10f, 0.98f, 0.12f,  0.99f, 0.10f, 0.98f, 0.14f };
        s.openHatWeights  = { 0.42f, 0.00f, 0.52f, 0.00f,  0.42f, 0.00f, 0.58f, 0.00f,
                              0.44f, 0.00f, 0.54f, 0.00f,  0.44f, 0.00f, 0.68f, 0.00f };
        s.accentWeights   = { 0.96f, 0.00f, 0.40f, 0.00f,  0.94f, 0.00f, 0.42f, 0.00f,
                              0.88f, 0.00f, 0.44f, 0.00f,  0.94f, 0.00f, 0.48f, 0.18f };
        s.metricAccent    = { 1.00f, 0.64f, 0.88f, 0.66f,  1.00f, 0.64f, 0.88f, 0.68f,
                              0.96f, 0.64f, 0.88f, 0.68f,  1.00f, 0.66f, 0.90f, 0.72f };
        s.primaryOstinatoPiece = DrumPiece::HiHatOpen;
        s.chorusOstinatoPiece  = DrumPiece::Crash1;
        s.preferRimshotOnLoud  = true;
        s.syncopationBias      = 0.42f;
        s.ghostDensity         = 0.12f;
        s.crashOnPhraseStart   = 0.96f;
        s.tomAccentBias        = 0.48f;
        s.fillVocabulary       = FillVocabulary::PunkDrive;
        s.styleKickPocketMs = -3.0f; s.styleSnarePocketMs = -2.0f; s.styleHiHatPocketMs = -3.5f;
        addStyle(s);
    }
}

} // namespace groovemind
