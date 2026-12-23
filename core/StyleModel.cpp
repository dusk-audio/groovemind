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

template <size_t N>
void loadFloatArray(const JsonValue& obj, const char* key, std::array<float, N>& dst)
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

namespace
{
// Fill in the session traits a style leaves open, so that an expansion works without them.
StyleModel withSessionTraits(StyleModel m)
{
    auto& t = m.session;
    if (*std::max_element(t.kick.begin(), t.kick.end()) <= 0.0f)
        t.kick = m.kickWeights;
    if (t.sixteenths < 0.0f)
        t.sixteenths = std::clamp((m.syncopationBias - 0.30f) / 0.45f, 0.0f, 1.0f);
    if (t.busyHats < 0.0f)
    {
        float between = 0.0f;
        for (size_t st = 1; st < 16; st += 2)
            between += m.ostinatoWeights[st] / 8.0f;
        t.busyHats = std::max(0.0f, 1.30f - 1.2f * between);
    }
    if (t.openHats < 0.0f)
        t.openHats = m.primaryOstinatoPiece == DrumPiece::HiHatOpen ? 0.45f : 0.92f;
    if (t.ghosts < 0.0f)
        t.ghosts = std::clamp(m.ghostDensity / 0.45f, 0.15f, 1.6f);
    if (t.phraseCrash < 0.0f)
        t.phraseCrash = m.crashOnPhraseStart * 0.75f;
    if (t.fillToms < 0.0f)
        t.fillToms = m.fillVocabulary == FillVocabulary::SnareRoll ? 0.35f : 0.45f;
    if (t.looseness < 0.0f)
        t.looseness = 1.0f;
    if (t.halfTimeBpm < 0.0f)
        t.halfTimeBpm = std::clamp(m.tempoMaxBpm * 1.25f, 160.0f, 300.0f);
    if (t.swirl < 0.0f)
        t.swirl = 1.0f;
    if (t.force < 0.0f)
        t.force = 1.0f;
    static constexpr std::array<float, 3> kUsualTime{ 0.80f, 0.58f, 0.36f };
    for (size_t i = 0; i < t.time.size(); ++i)
        if (t.time[i] < 0.0f)
            t.time[i] = kUsualTime[i];
    if (t.timeOpen < 0.0f)
        t.timeOpen = t.time[1];
    if (t.timeRide < 0.0f)
        t.timeRide = t.time[1];
    return m;
}
} // namespace

bool StyleLibrary::addStyle(const StyleModel& model)
{
    const int existing = findById(model.id);
    if (existing >= 0)
    {
        styles_[static_cast<size_t>(existing)] = withSessionTraits(model);
        return true;
    }
    if (count_ >= kMaxStyles)
        return false;
    styles_[static_cast<size_t>(count_++)] = withSessionTraits(model);
    return true;
}

bool StyleLibrary::addFills(const std::string& styleId, const RecordedFillPool& fills)
{
    const int index = findById(styleId);
    if (index < 0)
        return false;
    auto& own  = styles_[static_cast<size_t>(index)].recordedFills;
    auto  pool = own ? std::make_shared<RecordedFillPool>(*own) : std::make_shared<RecordedFillPool>();
    pool->add(fills);
    own = std::move(pool);
    return true;
}

bool StyleLibrary::loadExpansionJson(const std::filesystem::path& filePath, std::string* errorOut,
                                     const std::filesystem::path& packDir)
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

    const auto& session = root["session"];
    if (session.isObject())
    {
        loadFloatArray(session, "kick_weights", m.session.kick);
        m.session.sixteenths  = std::min(session["sixteenths"].asFloat(-1.0f), 1.0f);
        m.session.busyHats    = session["busy_hats"].asFloat(-1.0f);
        m.session.openHats    = session["open_hats"].asFloat(-1.0f);
        m.session.ghosts      = std::min(session["ghosts"].asFloat(-1.0f), 2.0f);
        m.session.phraseCrash = std::min(session["phrase_crash"].asFloat(-1.0f), 1.0f);
        m.session.fillToms    = std::min(session["fill_toms"].asFloat(-1.0f), 1.0f);
        m.session.looseness   = std::min(session["looseness"].asFloat(-1.0f), 1.5f);
        m.session.halfTimeBpm = session["half_time_bpm"].asFloat(-1.0f);
        m.session.swirl       = std::min(session["swirl"].asFloat(-1.0f), 1.0f);
        m.session.brushes     = session["brushes"].asBool(false);
        m.session.kit         = stockKitById(session["kit"].asString(""), KIT_OF_THE_DRUMMER);
        m.session.force       = std::min(session["force"].asFloat(-1.0f), 1.25f);
        loadFloatArray(session, "time_levels", m.session.time);
        m.session.timeOpen    = std::min(session["time_open"].asFloat(-1.0f), 1.0f);
        m.session.timeRide    = std::min(session["time_ride"].asFloat(-1.0f), 1.0f);

        // A pool that is missing or broken costs the style its recorded fills, nothing else.
        auto pool = std::make_shared<RecordedFillPool>();
        if (pool->load(fillPoolPath(packDir.empty() ? filePath.parent_path().parent_path() : packDir,
                                    session["recorded_fills"].asString())))
            m.recordedFills = std::move(pool);
    }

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
        s.session.kick    = { 1.00f, 0.03f, 0.42f, 0.26f,  0.00f, 0.04f, 0.60f, 0.38f,
                              0.66f, 0.08f, 0.64f, 0.18f,  0.00f, 0.18f, 0.46f, 0.22f };
        s.session.sixteenths = 0.15f; s.session.busyHats = 1.10f; s.session.openHats = 0.88f;
        s.session.ghosts = 0.90f; s.session.phraseCrash = 0.95f; s.session.fillToms = 0.32f;
        s.session.force = 1.06f; s.session.time = { 0.84f, 0.61f, 0.44f }; s.session.timeOpen = 0.80f; s.session.timeRide = 0.56f;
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
        s.session.kick    = { 1.00f, 0.00f, 0.34f, 0.06f,  0.08f, 0.00f, 0.66f, 0.06f,
                              0.56f, 0.00f, 0.70f, 0.06f,  0.00f, 0.03f, 0.42f, 0.06f };
        s.session.sixteenths = 0.00f; s.session.busyHats = 0.95f; s.session.openHats = 0.94f;
        s.session.ghosts = 0.90f; s.session.phraseCrash = 0.30f; s.session.fillToms = 0.32f;
        s.session.force = 1.035f; s.session.time = { 0.80f, 0.60f, 0.35f }; s.session.timeRide = 0.42f;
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
        s.session.kick    = { 1.00f, 0.04f, 0.42f, 0.40f,  0.00f, 0.10f, 0.30f, 0.60f,
                              0.36f, 0.14f, 0.86f, 0.22f,  0.00f, 0.40f, 0.30f, 0.18f };
        s.session.sixteenths = 0.85f; s.session.busyHats = 0.66f; s.session.openHats = 1.10f;
        s.session.ghosts = 1.20f; s.session.phraseCrash = 0.90f; s.session.fillToms = 0.45f;
        s.session.force = 1.03f; s.session.time = { 0.66f, 0.62f, 0.18f }; s.session.timeRide = 0.52f;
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
        s.session.kick    = { 1.00f, 0.02f, 0.36f, 0.20f,  0.00f, 0.03f, 0.40f, 0.38f,
                              0.52f, 0.08f, 0.76f, 0.20f,  0.00f, 0.26f, 0.46f, 0.14f };
        s.session.sixteenths = 0.32f; s.session.busyHats = 0.95f; s.session.openHats = 1.10f;
        s.session.ghosts = 0.70f; s.session.phraseCrash = 0.15f; s.session.fillToms = 0.34f;
        s.session.force = 0.955f; s.session.time = { 0.78f, 0.66f, 0.36f }; s.session.timeRide = 0.50f;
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
        s.session.sixteenths = 1.00f; s.session.busyHats = 1.10f; s.session.openHats = 1.10f;
        s.session.ghosts = 1.20f; s.session.phraseCrash = 0.30f; s.session.fillToms = 0.40f;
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
        s.session.sixteenths = 0.30f; s.session.busyHats = 1.10f; s.session.openHats = 0.95f;
        s.session.ghosts = 0.80f; s.session.phraseCrash = 0.50f; s.session.fillToms = 0.40f;
        addStyle(s);
    }

    // 6: Hip-Hop — deep boom-bap / modern pocket, heavy syncopated kick, crispy snare, Dilla sway
    {
        StyleModel s;
        s.id = "hiphop"; s.name = "Hip-Hop"; s.category = "Urban";
        s.session.kit = KIT_DUSTY;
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
        s.session.kick    = { 1.00f, 0.04f, 0.24f, 0.46f,  0.00f, 0.06f, 0.30f, 0.54f,
                              0.36f, 0.14f, 0.80f, 0.34f,  0.00f, 0.20f, 0.28f, 0.30f };
        s.session.sixteenths = 0.90f; s.session.busyHats = 0.85f; s.session.openHats = 1.10f;
        s.session.ghosts = 0.35f; s.session.phraseCrash = 0.35f; s.session.fillToms = 0.25f;
        s.session.force = 1.02f; s.session.time = { 0.82f, 0.66f, 0.42f };
        s.session.looseness = 0.45f; s.session.halfTimeBpm = 112.0f;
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
        s.session.kick    = { 1.00f, 0.05f, 0.34f, 0.40f,  0.00f, 0.10f, 0.40f, 0.52f,
                              0.62f, 0.08f, 0.52f, 0.30f,  0.00f, 0.42f, 0.12f, 0.32f };
        s.session.sixteenths = 0.85f; s.session.busyHats = 0.70f; s.session.openHats = 1.10f;
        s.session.ghosts = 0.90f; s.session.phraseCrash = 0.90f; s.session.fillToms = 0.60f;
        s.session.force = 1.04f; s.session.time = { 0.72f, 0.45f, 0.20f }; s.session.timeRide = 0.32f;
        addStyle(s);
    }

    // 8: Electronic — four-on-the-floor / breakbeat hybrid, surgical precision, offbeat open hats
    {
        StyleModel s;
        s.id = "electronic"; s.name = "Electronic"; s.category = "Electronic";
        s.session.kit = KIT_CLUB;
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
        s.session.kick    = { 1.00f, 0.02f, 0.14f, 0.14f,  0.95f, 0.02f, 0.16f, 0.16f,
                              1.00f, 0.02f, 0.18f, 0.14f,  0.95f, 0.06f, 0.34f, 0.20f };
        s.session.sixteenths = 0.40f; s.session.busyHats = 0.45f; s.session.openHats = 1.10f;
        s.session.ghosts = 0.10f; s.session.phraseCrash = 0.75f; s.session.fillToms = 0.15f;
        s.session.force = 1.08f; s.session.time = { 0.92f, 0.72f, 0.45f };
        s.session.looseness = 0.10f;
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
        s.session.sixteenths = 1.00f; s.session.busyHats = 0.60f; s.session.openHats = 1.10f;
        s.session.ghosts = 0.80f; s.session.phraseCrash = 0.50f; s.session.fillToms = 0.28f;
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
        s.session.kick    = { 1.00f, 0.03f, 0.30f, 0.18f,  0.04f, 0.00f, 0.28f, 0.22f,
                              0.86f, 0.10f, 0.42f, 0.16f,  0.00f, 0.12f, 0.50f, 0.06f };
        s.session.sixteenths = 0.45f; s.session.busyHats = 0.95f; s.session.openHats = 1.10f;
        s.session.ghosts = 1.40f; s.session.phraseCrash = 0.08f; s.session.fillToms = 0.32f;
        s.session.force = 0.94f; s.session.time = { 0.68f, 0.64f, 0.36f }; s.session.timeRide = 0.48f;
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
        s.session.kick    = { 1.00f, 0.00f, 0.72f, 0.05f,  0.00f, 0.06f, 0.52f, 0.05f,
                              0.46f, 0.03f, 0.70f, 0.04f,  0.00f, 0.12f, 0.56f, 0.03f };
        s.session.sixteenths = 0.05f; s.session.busyHats = 1.10f; s.session.openHats = 0.40f;
        s.session.ghosts = 0.15f; s.session.phraseCrash = 0.92f; s.session.fillToms = 0.32f;
        s.session.force = 1.07f; s.session.time = { 0.80f, 0.58f, 0.40f }; s.session.timeRide = 0.56f;
        addStyle(s);
    }

    // 12: Brush Ballad — one brush stirs in time with the song while the other taps the backbeat,
    // on a swung pulse the kick only hints at
    {
        StyleModel s;
        s.id = "brush_ballad"; s.name = "Brush Ballad"; s.category = "Brushes";
        s.subdivisions = 12; s.defaultSwing = 0.10f; s.tempoMinBpm = 54; s.tempoMaxBpm = 128;
        s.kickWeights     = { 0.96f, 0.00f, 0.06f,  0.00f, 0.00f, 0.62f,  0.24f, 0.00f, 0.30f,  0.00f, 0.00f, 0.26f, 0,0,0,0 };
        s.snareWeights    = { 0.00f, 0.00f, 0.02f,  0.99f, 0.00f, 0.06f,  0.02f, 0.00f, 0.06f,  0.99f, 0.00f, 0.10f, 0,0,0,0 };
        s.ghostWeights    = { 0.00f, 0.08f, 0.36f,  0.00f, 0.38f, 0.10f,  0.24f, 0.30f, 0.20f,  0.00f, 0.42f, 0.22f, 0,0,0,0 };
        s.ostinatoWeights = { 0.20f, 0.00f, 0.20f,  0.20f, 0.00f, 0.20f,  0.20f, 0.00f, 0.20f,  0.20f, 0.00f, 0.20f, 0,0,0,0 };
        s.footHatWeights  = { 0.00f, 0.00f, 0.00f,  0.95f, 0.00f, 0.00f,  0.00f, 0.00f, 0.00f,  0.95f, 0.00f, 0.00f, 0,0,0,0 };
        s.metricAccent    = { 0.92f, 0.44f, 0.68f,  0.96f, 0.46f, 0.72f,  0.84f, 0.46f, 0.68f,  0.96f, 0.48f, 0.72f, 0.6f,0.6f,0.6f,0.6f };
        s.primaryOstinatoPiece = DrumPiece::Snare;
        s.chorusOstinatoPiece  = DrumPiece::Snare;
        s.softSnarePiece       = DrumPiece::Snare;
        s.syncopationBias      = 0.30f;
        s.ghostDensity         = 0.24f;
        s.crashOnPhraseStart   = 0.10f;
        s.tomAccentBias        = 0.20f;
        s.fillVocabulary       = FillVocabulary::JazzComping;
        s.styleKickPocketMs = 1.0f; s.styleSnarePocketMs = 4.0f; s.styleHiHatPocketMs = 0.0f;
        s.session.kick    = { 1.00f, 0.00f, 0.04f,  0.00f, 0.00f, 0.88f,  0.10f, 0.00f, 0.56f,  0.00f, 0.00f, 0.50f, 0,0,0,0 };
        s.session.sixteenths = 0.00f; s.session.busyHats = 1.10f; s.session.openHats = 1.10f;
        s.session.ghosts = 0.60f; s.session.phraseCrash = 0.10f; s.session.fillToms = 0.20f;
        s.session.swirl = 1.0f; s.session.brushes = true; s.session.kit = KIT_SOFT_BRUSHES;
        addStyle(s);
    }

    // 13: Brush Train — both brushes roll in sixteenths and lean on every offbeat, foot hat along
    // with them
    {
        StyleModel s;
        s.id = "brush_train"; s.name = "Brush Train"; s.category = "Brushes";
        s.subdivisions = 16; s.defaultSwing = 0.06f; s.tempoMinBpm = 80; s.tempoMaxBpm = 132;
        s.kickWeights     = { 0.98f, 0.00f, 0.00f, 0.02f,  0.56f, 0.00f, 0.00f, 0.44f,
                              0.94f, 0.00f, 0.00f, 0.04f,  0.42f, 0.00f, 0.00f, 0.08f };
        // The offbeats carry the groove; the others lean in as the part gets busier.
        s.snareWeights    = { 0.00f, 0.00f, 0.99f, 0.00f,  0.00f, 0.00f, 0.99f, 0.00f,
                              0.00f, 0.00f, 0.99f, 0.62f,  0.00f, 0.34f, 0.99f, 0.38f };
        s.ghostWeights    = { 0.30f, 0.20f, 0.00f, 0.32f,  0.30f, 0.20f, 0.00f, 0.32f,
                              0.30f, 0.20f, 0.00f, 0.32f,  0.30f, 0.20f, 0.00f, 0.32f };
        s.ostinatoWeights = { 0.98f, 0.92f, 0.98f, 0.95f,  0.98f, 0.92f, 0.98f, 0.95f,
                              0.98f, 0.92f, 0.98f, 0.95f,  0.98f, 0.92f, 0.98f, 0.95f };
        s.footHatWeights  = { 0.00f, 0.00f, 0.99f, 0.00f,  0.00f, 0.00f, 0.99f, 0.00f,
                              0.00f, 0.00f, 0.99f, 0.00f,  0.00f, 0.00f, 0.99f, 0.00f };
        s.metricAccent    = { 0.90f, 0.40f, 0.96f, 0.48f,  0.86f, 0.40f, 0.96f, 0.48f,
                              0.90f, 0.40f, 0.96f, 0.56f,  0.86f, 0.44f, 0.96f, 0.52f };
        s.primaryOstinatoPiece = DrumPiece::Snare;
        s.chorusOstinatoPiece  = DrumPiece::Snare;
        s.softSnarePiece       = DrumPiece::Snare;
        s.syncopationBias      = 0.30f;
        s.ghostDensity         = 0.60f;
        s.crashOnPhraseStart   = 0.80f;
        s.fillVocabulary       = FillVocabulary::SnareRoll;
        s.styleKickPocketMs = -0.5f; s.styleSnarePocketMs = 1.0f; s.styleHiHatPocketMs = -1.0f;
        s.session.kick    = { 1.00f, 0.00f, 0.00f, 0.02f,  0.70f, 0.00f, 0.00f, 0.80f,
                              0.92f, 0.00f, 0.00f, 0.04f,  0.36f, 0.00f, 0.00f, 0.06f };
        s.session.sixteenths = 0.70f; s.session.busyHats = 0.10f; s.session.openHats = 1.10f;
        s.session.ghosts = 0.60f; s.session.phraseCrash = 0.85f; s.session.fillToms = 0.30f;
        s.session.halfTimeBpm = 150.0f;
        s.session.swirl = 0.0f; s.session.brushes = true; s.session.kit = KIT_TRAIN_BRUSHES;
        addStyle(s);
    }
}

} // namespace groovemind
