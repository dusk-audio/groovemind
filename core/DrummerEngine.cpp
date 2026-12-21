// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "DrummerEngine.hpp"

#include <algorithm>
#include <cmath>

namespace groovemind
{

DrummerEngine::DrummerEngine()
{
    for (uint32_t i = 0; i < PARAM_COUNT; ++i)
        params_[i].store(kParamSpecs[i].def, std::memory_order_relaxed);
    for (auto& pt : pocketTrimMs_)
        pt.store(0.0f, std::memory_order_relaxed);
    for (auto& e : pieceEnergy_)
        e.store(0.0f, std::memory_order_relaxed);
    for (auto& l : limbEnergy_)
        l.store(0.0f, std::memory_order_relaxed);

    prepare(48000.0, 1024);
    publishArrangerSnapshot();
    publishUserEditsSnapshot();
    publishLiveLoopSnapshot();
}

void DrummerEngine::prepare(double sampleRate, int maxBlockSize)
{
    sampleRate_   = std::clamp(sampleRate, 8000.0, 192000.0);
    maxBlockSize_ = std::clamp(maxBlockSize, 32, 8192);

    sampler_.prepare(sampleRate_, maxBlockSize_);
    mixer_.prepare(sampleRate_, maxBlockSize_);
    audioAnalyzer_.prepare(sampleRate_, maxBlockSize_);
    followController_.prepare(sampleRate_, maxBlockSize_);

    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        scratchBusL_[static_cast<size_t>(b)].assign(static_cast<size_t>(maxBlockSize_), 0.0f);
        scratchBusR_[static_cast<size_t>(b)].assign(static_cast<size_t>(maxBlockSize_), 0.0f);
    }

    reset();
    // Pre-compose bar 0 so Limb Editor has immediate content before playback starts.
    ensureBarComposed(0, lastKnownBpm_);
}

void DrummerEngine::reset() noexcept
{
    wasPlaying_           = false;
    internalPpq_          = 0.0;
    lastBlockEndPpq_      = -1.0;
    composedBarIndex_     = -1;
    barDirty_             = true;
    manualFillPending_    = false;
    lastBarTriggeredFill_ = -100;
    prevBarWasFill_       = false;
    barsSinceAutoFill_    = 0;

    for (auto& p : pendingNoteOffs_)
        p.active = false;
    for (auto& e : pieceEnergy_)
        e.store(0.0f, std::memory_order_relaxed);
    for (auto& l : limbEnergy_)
        l.store(0.0f, std::memory_order_relaxed);

    sampler_.reset();
    mixer_.reset();
    audioAnalyzer_.reset();
    followController_.reset();
}

bool DrummerEngine::loadFeelStats(const std::filesystem::path& timingStatsPath)
{
    return feelEngine_.loadTimingStats(timingStatsPath);
}

int DrummerEngine::scanExpansions(const std::filesystem::path& expansionsDir)
{
    return expansions_.scanDirectory(expansionsDir, styles_, drummers_);
}

void DrummerEngine::refreshSfzKits()
{
    expansions_.refreshSfzKits(true);
}

void DrummerEngine::setParameter(uint32_t index, float value) noexcept
{
    if (index >= PARAM_COUNT)
        return;
    const float snapped = normalizeParamValue(index, value);
    const float prev = params_[index].exchange(snapped, std::memory_order_relaxed);

    if (index == PARAM_STYLE && std::abs(snapped - prev) > 1e-4f)
        activeStyleOverride_.store(-1, std::memory_order_relaxed);
    if (index == PARAM_DRUMMER && std::abs(snapped - prev) > 1e-4f)
        activeDrummerOverride_.store(-1, std::memory_order_relaxed);

    if (index == PARAM_KIT)
        sampler_.setSynthKitTone(static_cast<int>(snapped + 0.5f));
    else if (index == PARAM_DYNAMIC_SCALING)
        sampler_.setDynamicScalingAmount(snapped);
    else if (index == PARAM_ACCUMULATION)
        sampler_.setAccumulationAmount(snapped);
    else if (index == PARAM_MAIN_GAIN_DB)
        mixer_.setChannelGainDb(BUS_MAIN, snapped);
    else if (index == PARAM_DELAY_MIX)
    {
        auto ds = mixer_.getDelaySettings();
        ds.mix = snapped;
        mixer_.setDelaySettings(ds);
    }
    else if (index == PARAM_FILL_TRIGGER && snapped >= 0.5f && prev < 0.5f)
    {
        manualFillPending_ = true;
    }

    if (index != PARAM_MAIN_GAIN_DB && index != PARAM_DELAY_MIX
        && index != PARAM_DYNAMIC_SCALING && index != PARAM_ACCUMULATION
        && index != PARAM_INTERNAL_PLAY && std::abs(snapped - prev) > 1e-4f)
    {
        barDirty_ = true;
    }
}

float DrummerEngine::getParameter(uint32_t index) const noexcept
{
    if (index >= PARAM_COUNT)
        return 0.0f;
    return params_[index].load(std::memory_order_relaxed);
}

void DrummerEngine::triggerManualFill() noexcept
{
    manualFillPending_ = true;
    barDirty_ = true;
}

void DrummerEngine::handleIncomingMidiNote(uint8_t note, uint8_t velocity, int delaySamples) noexcept
{
    if (velocity == 0)
        return;
    const float normVel = static_cast<float>(std::min<uint8_t>(velocity, 127)) / 127.0f;
    const DrumPiece piece = midiNoteToPiece(static_cast<int>(note), sampler_.keymap());
    sampler_.triggerHit(piece, normVel, Limb::RightHand, delaySamples);
    pieceEnergy_[static_cast<size_t>(piece)].store(std::max(normVel, pieceEnergy_[static_cast<size_t>(piece)].load(std::memory_order_relaxed)),
                                                   std::memory_order_relaxed);
}

void DrummerEngine::applyMidiCcAction(const MidiCcAction& action) noexcept
{
    const float v = std::clamp(action.normValue, 0.0f, 1.0f);
    switch (action.target)
    {
        case MidiControlTarget::Style:
            setParameter(PARAM_STYLE, std::floor(v * static_cast<float>(kNumStyles - 1) + 0.5f));
            break;
        case MidiControlTarget::Drummer:
            setParameter(PARAM_DRUMMER, std::floor(v * static_cast<float>(kNumDrummers - 1) + 0.5f));
            break;
        case MidiControlTarget::Section:
            setParameter(PARAM_SECTION, std::floor(v * static_cast<float>(kNumSections - 1) + 0.5f));
            break;
        case MidiControlTarget::Complexity:    setParameter(PARAM_COMPLEXITY, v); break;
        case MidiControlTarget::Loudness:      setParameter(PARAM_LOUDNESS, v); break;
        case MidiControlTarget::Energy:        setParameter(PARAM_ENERGY, v); break;
        case MidiControlTarget::GrooveFeel:    setParameter(PARAM_GROOVE, v); break;
        case MidiControlTarget::PushPull:      setParameter(PARAM_PUSH_PULL, v * 2.0f - 1.0f); break;
        case MidiControlTarget::Swing:         setParameter(PARAM_SWING, v); break;
        case MidiControlTarget::AccentAmount:  setParameter(PARAM_ACCENT_AMOUNT, v); break;
        case MidiControlTarget::FillMode:
            setParameter(PARAM_FILL_MODE, std::floor(v * static_cast<float>(kNumFillModes - 1) + 0.5f));
            break;
        case MidiControlTarget::FillIntensity: setParameter(PARAM_FILL_INTENSITY, v); break;
        case MidiControlTarget::FillLength:
            setParameter(PARAM_FILL_LENGTH, std::floor(v * static_cast<float>(kNumFillLengths - 1) + 0.5f));
            break;
        case MidiControlTarget::TriggerFill:
            if (v >= 0.5f) triggerManualFill();
            break;
        case MidiControlTarget::LiveLoopToggle:
            setParameter(PARAM_LIVELOOP_ENABLED, v >= 0.5f ? 1.0f : 0.0f);
            break;
        case MidiControlTarget::ArrangerToggle:
            setParameter(PARAM_ARRANGER_ENABLED, v >= 0.5f ? 1.0f : 0.0f);
            break;
        case MidiControlTarget::FollowAmount:  setParameter(PARAM_FOLLOW_AMOUNT, v); break;
        case MidiControlTarget::MixerMainGain:
            setParameter(PARAM_MAIN_GAIN_DB, -48.0f + v * 60.0f);
            break;
        case MidiControlTarget::MixerKickGain:      mixer_.setChannelGainDb(BUS_KICK,      -48.0f + v * 60.0f); break;
        case MidiControlTarget::MixerSnareGain:     mixer_.setChannelGainDb(BUS_SNARE,     -48.0f + v * 60.0f); break;
        case MidiControlTarget::MixerHiHatGain:     mixer_.setChannelGainDb(BUS_HIHAT,     -48.0f + v * 60.0f); break;
        case MidiControlTarget::MixerTomsGain:      mixer_.setChannelGainDb(BUS_TOMS,      -48.0f + v * 60.0f); break;
        case MidiControlTarget::MixerOverheadsGain: mixer_.setChannelGainDb(BUS_OVERHEADS, -48.0f + v * 60.0f); break;
        case MidiControlTarget::MixerRoomGain:      mixer_.setChannelGainDb(BUS_ROOM,      -48.0f + v * 60.0f); break;
        case MidiControlTarget::MixerPercGain:      mixer_.setChannelGainDb(BUS_AUX_PERC,  -48.0f + v * 60.0f); break;
        case MidiControlTarget::MixerDelaySend:     setParameter(PARAM_DELAY_MIX, v); break;
        case MidiControlTarget::MixerDelayFeedback:
        {
            auto ds = mixer_.getDelaySettings();
            ds.feedback = v * 0.85f;
            mixer_.setDelaySettings(ds);
            break;
        }
        case MidiControlTarget::None:
        default:
            break;
    }
}

void DrummerEngine::handleIncomingMidiCc(uint8_t cc, uint8_t value) noexcept
{
    const auto action = midiMap_.handleIncomingCc(cc, value);
    if (action.target != MidiControlTarget::None)
        applyMidiCcAction(action);
}

void DrummerEngine::drainCommands() noexcept
{
    EngineCommand cmd;
    while (cmdQueue_.pop(cmd))
    {
        switch (cmd.kind)
        {
            case EngineCommandKind::AuditionPiece:
            {
                const auto piece = static_cast<DrumPiece>(std::clamp(cmd.a, 0, kNumDrumPieces - 1));
                const float vel = std::clamp(cmd.f0, 0.1f, 1.0f);
                const Limb limb = getPieceInfo(piece).isFootPiece
                    ? (piece == DrumPiece::Kick ? Limb::RightFoot : Limb::LeftFoot)
                    : Limb::RightHand;
                sampler_.triggerHit(piece, vel, limb, 0);
                pieceEnergy_[static_cast<size_t>(piece)].store(vel, std::memory_order_relaxed);
                limbEnergy_[static_cast<size_t>(limb)].store(vel, std::memory_order_relaxed);
                break;
            }
            case EngineCommandKind::UpsertLimbEdit:
                userEdits_.upsert(cmd.limbEdit);
                publishUserEditsSnapshot();
                barDirty_ = true;
                break;
            case EngineCommandKind::RemoveLimbEdit:
                userEdits_.remove(static_cast<uint8_t>(cmd.a), static_cast<Limb>(std::clamp(cmd.b, 0, 3)));
                publishUserEditsSnapshot();
                barDirty_ = true;
                break;
            case EngineCommandKind::ClearLimbEdits:
                userEdits_.clear();
                publishUserEditsSnapshot();
                barDirty_ = true;
                break;
            case EngineCommandKind::CaptureLiveLoop:
            {
                const int len = liveLoop_.lengthBars();
                const int startBar = std::max(0, composedBarIndex_);
                liveLoop_.clear();
                for (int i = 0; i < len; ++i)
                {
                    ArrangerBarDecision dec{};
                    const auto ctx = buildContextForBar(startBar + i, lastKnownBpm_, dec);
                    ComposedBar b;
                    composer_.composeBar(ctx, styles_, drummers_, feelEngine_,
                                         (i == 0 && userEdits_.count > 0) ? &userEdits_ : nullptr, b);
                    liveLoop_.storeBar(i, b);
                }
                liveLoop_.setActive(true);
                params_[PARAM_LIVELOOP_ENABLED].store(1.0f, std::memory_order_relaxed);
                publishLiveLoopSnapshot();
                barDirty_ = true;
                break;
            }
            case EngineCommandKind::RerollLiveLoop:
            {
                variationSeed_.fetch_add(1u, std::memory_order_relaxed);
                const int len = liveLoop_.lengthBars();
                const int startBar = std::max(0, composedBarIndex_);
                liveLoop_.clear();
                for (int i = 0; i < len; ++i)
                {
                    ArrangerBarDecision dec{};
                    const auto ctx = buildContextForBar(startBar + i, lastKnownBpm_, dec);
                    ComposedBar b;
                    composer_.composeBar(ctx, styles_, drummers_, feelEngine_, nullptr, b);
                    liveLoop_.storeBar(i, b);
                }
                liveLoop_.setActive(true);
                params_[PARAM_LIVELOOP_ENABLED].store(1.0f, std::memory_order_relaxed);
                publishLiveLoopSnapshot();
                barDirty_ = true;
                break;
            }
            case EngineCommandKind::SetLiveLoopLength:
                liveLoop_.setLengthBars(cmd.a);
                publishLiveLoopSnapshot();
                barDirty_ = true;
                break;
            case EngineCommandKind::AddArrangerPart:
                arranger_.addPart(cmd.songPart);
                publishArrangerSnapshot();
                barDirty_ = true;
                break;
            case EngineCommandKind::UpdateArrangerPart:
                if (cmd.a >= 0 && cmd.a < arranger_.partCount())
                {
                    arranger_.part(cmd.a) = cmd.songPart;
                    publishArrangerSnapshot();
                    barDirty_ = true;
                }
                break;
            case EngineCommandKind::RemoveArrangerPart:
                if (arranger_.removePart(cmd.a))
                {
                    publishArrangerSnapshot();
                    barDirty_ = true;
                }
                break;
            case EngineCommandKind::MoveArrangerPart:
                if (arranger_.movePart(cmd.a, cmd.b))
                {
                    publishArrangerSnapshot();
                    barDirty_ = true;
                }
                break;
            case EngineCommandKind::ResetArranger:
                arranger_.resetDefaultArrangement();
                publishArrangerSnapshot();
                barDirty_ = true;
                break;
            case EngineCommandKind::SetPocketTrim:
                if (cmd.a >= 0 && cmd.a < kNumDrumFamilies)
                {
                    pocketTrimMs_[static_cast<size_t>(cmd.a)].store(
                        std::clamp(cmd.f0, -25.0f, 25.0f), std::memory_order_relaxed);
                    barDirty_ = true;
                }
                break;
            case EngineCommandKind::SetLayerFlags:
                enableGrooveLayer_.store((cmd.a & 1) != 0, std::memory_order_relaxed);
                enableAccentLayer_.store((cmd.a & 2) != 0, std::memory_order_relaxed);
                enableFillLayer_.store((cmd.a & 4) != 0, std::memory_order_relaxed);
                barDirty_ = true;
                break;
            case EngineCommandKind::SetFeelVariations:
                timingVariation_.store(std::clamp(cmd.f0, 0.0f, 1.0f), std::memory_order_relaxed);
                powerVariation_.store(std::clamp(cmd.f1, 0.0f, 1.0f), std::memory_order_relaxed);
                barDirty_ = true;
                break;
            case EngineCommandKind::SetExpansionStyleIndex:
                activeStyleOverride_.store(std::clamp(cmd.a, 0, std::max(0, styles_.count() - 1)),
                                           std::memory_order_relaxed);
                barDirty_ = true;
                break;
            case EngineCommandKind::SetExpansionDrummerIndex:
                activeDrummerOverride_.store(std::clamp(cmd.a, 0, std::max(0, drummers_.count() - 1)),
                                             std::memory_order_relaxed);
                barDirty_ = true;
                break;
        }
    }
}

CompositionContext DrummerEngine::buildContextForBar(int barIndex,
                                                     double bpm,
                                                     ArrangerBarDecision& outArrDec) const noexcept
{
    CompositionContext ctx{};
    const int styleOv = activeStyleOverride_.load(std::memory_order_relaxed);
    const int drumOv  = activeDrummerOverride_.load(std::memory_order_relaxed);
    ctx.styleIndex   = (styleOv >= 0) ? styleOv : static_cast<int>(getParameter(PARAM_STYLE) + 0.5f);
    ctx.drummerIndex = (drumOv >= 0)  ? drumOv  : static_cast<int>(getParameter(PARAM_DRUMMER) + 0.5f);
    ctx.sectionIndex = static_cast<int>(getParameter(PARAM_SECTION) + 0.5f);
    ctx.barIndex     = std::max(0, barIndex);
    ctx.barInSection = ctx.barIndex;
    ctx.bpm          = std::clamp(bpm, 30.0, 300.0);

    ctx.complexity        = getParameter(PARAM_COMPLEXITY);
    ctx.loudness          = getParameter(PARAM_LOUDNESS);
    ctx.energy            = getParameter(PARAM_ENERGY);
    ctx.accentAmount      = getParameter(PARAM_ACCENT_AMOUNT);
    ctx.enableGrooveLayer = enableGrooveLayer_.load(std::memory_order_relaxed);
    ctx.enableAccentLayer = enableAccentLayer_.load(std::memory_order_relaxed);
    ctx.enableFillLayer   = enableFillLayer_.load(std::memory_order_relaxed);
    ctx.variationSeed     = variationSeed_.load(std::memory_order_relaxed);

    ctx.familyEnabled = {
        getParameter(PARAM_KICK_ENABLED) >= 0.5f,
        getParameter(PARAM_SNARE_ENABLED) >= 0.5f,
        getParameter(PARAM_HIHAT_ENABLED) >= 0.5f,
        getParameter(PARAM_TOMS_ENABLED) >= 0.5f,
        getParameter(PARAM_CYMBALS_ENABLED) >= 0.5f
    };

    ctx.feel.grooveAmount    = getParameter(PARAM_GROOVE);
    ctx.feel.pushPull        = getParameter(PARAM_PUSH_PULL);
    ctx.feel.swing           = getParameter(PARAM_SWING);
    ctx.feel.loudness        = ctx.loudness;
    ctx.feel.timingVariation = timingVariation_.load(std::memory_order_relaxed);
    ctx.feel.powerVariation  = powerVariation_.load(std::memory_order_relaxed);
    for (int f = 0; f < kNumDrumFamilies; ++f)
        ctx.feel.pocketTrimMs[static_cast<size_t>(f)] = pocketTrimMs_[static_cast<size_t>(f)].load(std::memory_order_relaxed);

    // Follow Mode input modulation.
    const bool followOn = getParameter(PARAM_FOLLOW_ENABLED) >= 0.5f;
    const auto& analysis = audioAnalyzer_.getAnalysis();
    const auto& extracted = followController_.getExtractedGroove();
    if (followOn && (analysis.isActive || extracted.isValid))
    {
        ctx.followActive  = true;
        ctx.followAmount  = getParameter(PARAM_FOLLOW_AMOUNT);
        ctx.followEnergy  = std::clamp(analysis.smoothedEnergy, 0.0f, 1.0f);
        ctx.followDensity = std::clamp(analysis.onsetDensity * 0.25f, 0.0f, 1.0f);
        for (size_t i = 0; i < 16; ++i)
            ctx.followAccentGrid[i] = extracted.isValid
                ? std::clamp(extracted.velocityMultipliers[i] - 0.5f, 0.0f, 1.0f)
                : 0.0f;
    }

    const int fillMode = static_cast<int>(getParameter(PARAM_FILL_MODE) + 0.5f); // 0=Auto, 1=Manual, 2=Off
    ctx.fillIntensity   = getParameter(PARAM_FILL_INTENSITY);
    ctx.fillLengthBeats = fillLengthIndexToBeats(static_cast<int>(getParameter(PARAM_FILL_LENGTH) + 0.5f));

    // Arranger evaluation (overrides section, energy, transition & repetition fills).
    const bool arrangerOn = getParameter(PARAM_ARRANGER_ENABLED) >= 0.5f;
    if (arrangerOn && arranger_.partCount() > 0)
    {
        outArrDec = arranger_.evaluateBar(ctx.barIndex);
        ctx.sectionIndex    = outArrDec.sectionIndex;
        ctx.barInSection    = outArrDec.barInPart;
        ctx.crashOnDownbeat = outArrDec.crashOnDownbeat;
        if (outArrDec.energyOverride >= 0.0f)     ctx.energy     = outArrDec.energyOverride;
        if (outArrDec.complexityOverride >= 0.0f) ctx.complexity = outArrDec.complexityOverride;
        if (outArrDec.loudnessOverride >= 0.0f)
        {
            ctx.loudness      = outArrDec.loudnessOverride;
            ctx.feel.loudness = outArrDec.loudnessOverride;
        }

        if (fillMode != 2 && outArrDec.triggerFill)
        {
            ctx.fillActive      = true;
            ctx.fillLengthBeats = outArrDec.fillLengthBeats;
            ctx.fillBarOffset   = outArrDec.fillBarOffset;
            ctx.fillIntensity   = outArrDec.fillIntensity;
        }
    }
    else
    {
        outArrDec = ArrangerBarDecision{};
        outArrDec.sectionIndex = ctx.sectionIndex;
        outArrDec.barInPart    = ctx.barIndex % 4;
        outArrDec.partTotalBars = 4;

        // Free-play Auto Fill every 4th bar (bar 3, 7, 11, ...) when Fill Mode == Auto.
        if (fillMode == 0 && (ctx.barIndex % 4) == 3)
        {
            ctx.fillActive = true;
        }
        if ((ctx.barIndex % 4) == 0 && ctx.barIndex > 0)
            ctx.crashOnDownbeat = true;
    }

    // Manual fill override takes highest priority unless Fill Mode == Off.
    if (fillMode != 2 && (manualFillPending_ || ctx.barIndex == lastBarTriggeredFill_))
    {
        ctx.fillActive = true;
    }

    return ctx;
}

CompositionContext DrummerEngine::buildExportBaseContext(double bpm) const noexcept
{
    CompositionContext ctx{};
    const int styleOv = activeStyleOverride_.load(std::memory_order_relaxed);
    const int drumOv  = activeDrummerOverride_.load(std::memory_order_relaxed);
    ctx.styleIndex   = (styleOv >= 0) ? styleOv : static_cast<int>(getParameter(PARAM_STYLE) + 0.5f);
    ctx.drummerIndex = (drumOv >= 0)  ? drumOv  : static_cast<int>(getParameter(PARAM_DRUMMER) + 0.5f);
    ctx.sectionIndex = static_cast<int>(getParameter(PARAM_SECTION) + 0.5f);
    ctx.barIndex     = 0;
    ctx.barInSection = 0;
    ctx.bpm          = std::clamp(bpm, 30.0, 300.0);

    ctx.complexity        = getParameter(PARAM_COMPLEXITY);
    ctx.loudness          = getParameter(PARAM_LOUDNESS);
    ctx.energy            = getParameter(PARAM_ENERGY);
    ctx.accentAmount      = getParameter(PARAM_ACCENT_AMOUNT);
    ctx.enableGrooveLayer = enableGrooveLayer_.load(std::memory_order_relaxed);
    ctx.enableAccentLayer = enableAccentLayer_.load(std::memory_order_relaxed);
    ctx.enableFillLayer   = enableFillLayer_.load(std::memory_order_relaxed);
    ctx.variationSeed     = variationSeed_.load(std::memory_order_relaxed);

    ctx.familyEnabled = {
        getParameter(PARAM_KICK_ENABLED) >= 0.5f,
        getParameter(PARAM_SNARE_ENABLED) >= 0.5f,
        getParameter(PARAM_HIHAT_ENABLED) >= 0.5f,
        getParameter(PARAM_TOMS_ENABLED) >= 0.5f,
        getParameter(PARAM_CYMBALS_ENABLED) >= 0.5f
    };

    ctx.feel.grooveAmount    = getParameter(PARAM_GROOVE);
    ctx.feel.pushPull        = getParameter(PARAM_PUSH_PULL);
    ctx.feel.swing           = getParameter(PARAM_SWING);
    ctx.feel.loudness        = ctx.loudness;
    ctx.feel.timingVariation = timingVariation_.load(std::memory_order_relaxed);
    ctx.feel.powerVariation  = powerVariation_.load(std::memory_order_relaxed);
    for (int f = 0; f < kNumDrumFamilies; ++f)
        ctx.feel.pocketTrimMs[static_cast<size_t>(f)] = pocketTrimMs_[static_cast<size_t>(f)].load(std::memory_order_relaxed);

    ctx.fillIntensity   = getParameter(PARAM_FILL_INTENSITY);
    ctx.fillLengthBeats = fillLengthIndexToBeats(static_cast<int>(getParameter(PARAM_FILL_LENGTH) + 0.5f));
    return ctx;
}

void DrummerEngine::ensureBarComposed(int barIndex, double bpm) noexcept
{
    if (!barDirty_ && barIndex == composedBarIndex_)
        return;

    const bool liveLoopWanted = getParameter(PARAM_LIVELOOP_ENABLED) >= 0.5f;
    if (liveLoopWanted && liveLoop_.capturedBars() > 0)
    {
        liveLoop_.setActive(true);
        currentBar_ = liveLoop_.getBarForPlayback(barIndex);
        // Apply live Limb Editor overrides on top of the frozen LiveLoop if present!
        if (userEdits_.count > 0)
        {
            // Keep LiveLoop's bar identity while injecting user edits cleanly.
            for (int i = 0; i < userEdits_.count; ++i)
            {
                const auto& ed = userEdits_.edits[static_cast<size_t>(i)];
                if (!ed.active) continue;
                for (int j = 0; j < currentBar_.count; ++j)
                {
                    auto& ev = currentBar_.events[static_cast<size_t>(j)];
                    if (ev.stepIndex == ed.step && ev.limb == ed.limb && (ed.muteProcedural || ed.addHit))
                        ev.muted = true;
                }
                if (ed.addHit)
                {
                    DrumEvent ev;
                    ev.beatPosition   = static_cast<double>(ed.step) * (currentBar_.barLengthBeats / std::max(1, currentBar_.subdivisions));
                    ev.playedBeat     = std::clamp(ev.beatPosition + static_cast<double>(ed.timingOffsetMs) / (60000.0 / std::clamp(bpm, 30.0, 300.0)), 0.0, currentBar_.barLengthBeats - 1e-4);
                    ev.velocity       = ed.velocity;
                    ev.timingOffsetMs = ed.timingOffsetMs;
                    ev.piece          = ed.piece;
                    ev.limb           = ed.limb;
                    ev.layer          = EventLayer::UserEdit;
                    ev.stepIndex      = ed.step;
                    currentBar_.add(ev);
                }
            }
            currentBar_.sortByPlayedBeat();
        }
        composedBarIndex_ = barIndex;
        barDirty_ = false;
        publishDisplayBar(currentBar_);
        return;
    }

    liveLoop_.setActive(false);

    if (manualFillPending_)
    {
        lastBarTriggeredFill_ = barIndex;
        manualFillPending_ = false;
    }

    ArrangerBarDecision arrDec{};
    auto ctx = buildContextForBar(barIndex, bpm, arrDec);
    if (prevBarWasFill_ && barIndex == composedBarIndex_ + 1)
        ctx.crashOnDownbeat = true;

    lastLimbStats_ = composer_.composeBar(ctx, styles_, drummers_, feelEngine_,
                                          userEdits_.count > 0 ? &userEdits_ : nullptr,
                                          currentBar_);
    currentArrDec_    = arrDec;
    prevBarWasFill_   = currentBar_.isFillBar;
    composedBarIndex_ = barIndex;
    barDirty_         = false;

    // Auto-populate LiveLoop buffer contiguously behind the scenes so flipping
    // LiveLoop ON immediately captures the live groove without gaps or silence,
    // even if playback begins at an arbitrary bar index!
    // If the same barIndex is recomposed (e.g. prepare() -> playback start on bar 0,
    // or a live parameter edit), refresh its existing slot in place instead of
    // duplicating it and consuming the next bar's slot.
    const int captured = liveLoop_.capturedBars();
    int existingSlot = -1;
    for (int i = 0; i < captured; ++i)
    {
        if (liveLoop_.barAt(i).barIndex == currentBar_.barIndex)
        {
            existingSlot = i;
            break;
        }
    }
    if (existingSlot >= 0)
    {
        liveLoop_.storeBar(existingSlot, currentBar_);
        publishLiveLoopSnapshot();
    }
    else if (captured < liveLoop_.lengthBars())
    {
        liveLoop_.storeBar(captured, currentBar_);
        publishLiveLoopSnapshot();
    }

    telDroppedConflicts_.store(lastLimbStats_.droppedConflicts, std::memory_order_relaxed);
    telReassignedLimbs_.store(lastLimbStats_.reassignedLimbs, std::memory_order_relaxed);
    publishDisplayBar(currentBar_);
}

void DrummerEngine::publishDisplayBar(const ComposedBar& bar) noexcept
{
    publishedBar_.publish(bar);
}

void DrummerEngine::publishArrangerSnapshot() noexcept
{
    publishedArranger_.publish(arranger_);
}

void DrummerEngine::publishUserEditsSnapshot() noexcept
{
    publishedEdits_.publish(userEdits_);
}

void DrummerEngine::publishLiveLoopSnapshot() noexcept
{
    publishedLiveLoop_.publish(liveLoop_);
}

LiveLoopBuffer DrummerEngine::getLiveLoopSnapshot() const noexcept
{
    return publishedLiveLoop_.snapshot();
}

ComposedBar DrummerEngine::getDisplayBarSnapshot() const noexcept
{
    return publishedBar_.snapshot();
}

SongArranger DrummerEngine::getArrangerSnapshot() const noexcept
{
    return publishedArranger_.snapshot();
}

UserBarEditSet DrummerEngine::getUserEditsSnapshot() const noexcept
{
    return publishedEdits_.snapshot();
}

void DrummerEngine::processBlock(const float* audioInL,
                                 const float* audioInR,
                                 float* const outL[kNumMixerBuses],
                                 float* const outR[kNumMixerBuses],
                                 int numSamples,
                                 MidiEventBuffer& midiOut,
                                 bool hostPlaying,
                                 double hostBpm,
                                 double hostPpqPosition) noexcept
{
    if (numSamples <= 0)
        return;

    midiOut.clear();
    drainCommands();

    const double bpm = std::clamp(hostBpm > 10.0 ? hostBpm : lastKnownBpm_, 30.0, 300.0);
    lastKnownBpm_ = bpm;

    // 1. Audio Follow Mode analysis (optional stereo sidechain/input).
    const bool followEnabled = getParameter(PARAM_FOLLOW_ENABLED) >= 0.5f;
    followController_.setEnabled(followEnabled);
    if (followEnabled && audioInL != nullptr)
    {
        const double followPpq = hostPlaying ? std::max(0.0, hostPpqPosition) : internalPpq_;
        const float sens = getParameter(PARAM_FOLLOW_SENSITIVITY);
        audioAnalyzer_.setSensitivity(sens);
        audioAnalyzer_.processBlock(audioInL, audioInR ? audioInR : audioInL, numSamples, bpm, followPpq);
        followController_.setSensitivity(sens);
        followController_.setGrooveAmount(getParameter(PARAM_FOLLOW_AMOUNT));
        followController_.processAudio(audioInL, audioInR ? audioInR : audioInL, numSamples, bpm, followPpq);
    }

    // 2. Pending MIDI note-offs (keeps DAW MIDI monitor/samplers cleanly closed).
    for (auto& off : pendingNoteOffs_)
    {
        if (!off.active)
            continue;
        if (off.samplesRemaining < numSamples)
        {
            midiOut.addNoteOff(10, off.note, std::max(0, off.samplesRemaining));
            off.active = false;
        }
        else
        {
            off.samplesRemaining -= numSamples;
        }
    }

    // 3. Transport selection: host transport wins when playing; otherwise Preview Play toggle.
    const bool internalPlay = getParameter(PARAM_INTERNAL_PLAY) >= 0.5f;
    const bool isPlaying    = hostPlaying || internalPlay;

    const double beatsPerSample = bpm / (60.0 * sampleRate_);
    const double blockBeats     = static_cast<double>(numSamples) * beatsPerSample;

    if (isPlaying)
    {
        double startPpq = 0.0;
        if (hostPlaying)
        {
            startPpq = std::max(0.0, hostPpqPosition);
            // Detect host seek/jump so bar re-syncs immediately.
            if (!wasPlaying_ || (lastBlockEndPpq_ >= 0.0 && std::abs(startPpq - lastBlockEndPpq_) > 0.25))
            {
                composedBarIndex_ = -1;
                barDirty_ = true;
            }
            internalPpq_ = startPpq + blockBeats;
        }
        else
        {
            if (!wasPlaying_)
            {
                internalPpq_ = 0.0;
                composedBarIndex_ = -1;
                barDirty_ = true;
            }
            startPpq = internalPpq_;
            internalPpq_ += blockBeats;
        }

        const double endPpq = startPpq + blockBeats;
        lastBlockEndPpq_ = endPpq;

        const double barLen = 4.0;
        const int firstBar = static_cast<int>(std::floor(startPpq / barLen));
        const int lastBar  = static_cast<int>(std::floor(std::max(startPpq, endPpq - 1e-9) / barLen));
        const int noteDurSamples = std::max(32, static_cast<int>(0.05 * sampleRate_));
        const KitKeymap keymap = sampler_.keymap();

        for (int barIdx = firstBar; barIdx <= lastBar; ++barIdx)
        {
            ensureBarComposed(barIdx, bpm);
            const double barStartPpq = static_cast<double>(barIdx) * barLen;

            for (int i = 0; i < currentBar_.count; ++i)
            {
                const auto& ev = currentBar_.events[static_cast<size_t>(i)];
                if (ev.muted)
                    continue;
                const double absBeat = barStartPpq + ev.playedBeat;
                if (absBeat >= startPpq && absBeat < endPpq)
                {
                    const int sampleOffset = std::clamp(
                        static_cast<int>(std::llround((absBeat - startPpq) / beatsPerSample)),
                        0, numSamples - 1);

                    // Emit MIDI note-on (channel 10) + schedule note-off.
                    const uint8_t midiNote = pieceToMidiNote(ev.piece, keymap);
                    const uint8_t midiVel = static_cast<uint8_t>(std::clamp(
                        static_cast<int>(std::lround(ev.velocity * 127.0f)), 1, 127));
                    midiOut.addNoteOn(10, midiNote, midiVel, sampleOffset);

                    for (auto& off : pendingNoteOffs_)
                    {
                        if (!off.active)
                        {
                            off.active = true;
                            off.note = midiNote;
                            off.samplesRemaining = sampleOffset + noteDurSamples;
                            break;
                        }
                    }

                    // Trigger built-in SFZ / 4x-RR Drum Sampler directly with limb info!
                    sampler_.triggerHit(ev.piece, ev.velocity, ev.limb, sampleOffset);

                    // Push 3D Kit strike impulse & limb activity telemetry.
                    const auto pIdx = static_cast<size_t>(ev.piece);
                    const auto lIdx = static_cast<size_t>(ev.limb);
                    pieceEnergy_[pIdx].store(std::max(ev.velocity, pieceEnergy_[pIdx].load(std::memory_order_relaxed)),
                                             std::memory_order_relaxed);
                    limbEnergy_[lIdx].store(std::max(ev.velocity, limbEnergy_[lIdx].load(std::memory_order_relaxed)),
                                            std::memory_order_relaxed);
                }
            }
        }

        const double curBeatInBar = std::fmod(std::max(0.0, startPpq), barLen);
        telBar_.store(firstBar, std::memory_order_relaxed);
        telBeatInBar_.store(curBeatInBar, std::memory_order_relaxed);
    }
    else
    {
        if (wasPlaying_)
        {
            // Flush all active MIDI notes cleanly on stop.
            for (auto& off : pendingNoteOffs_)
            {
                if (off.active)
                {
                    midiOut.addNoteOff(10, off.note, 0);
                    off.active = false;
                }
            }
        }
        // Keep preview bar freshly composed if user edits parameters while stopped.
        ensureBarComposed(std::max(0, composedBarIndex_), bpm);
    }
    wasPlaying_ = isPlaying;

    // 4. Decay 3D kit piece & limb visual strike telemetry smoothly.
    const float visDecay = std::exp(-static_cast<float>(numSamples) / (0.14f * static_cast<float>(sampleRate_)));
    for (auto& e : pieceEnergy_)
        e.store(e.load(std::memory_order_relaxed) * visDecay, std::memory_order_relaxed);
    for (auto& l : limbEnergy_)
        l.store(l.load(std::memory_order_relaxed) * visDecay, std::memory_order_relaxed);

    // 5. Render SFZ / Fallback Sampler into 8 stereo scratch buses -> 8-Bus DrumMixer -> 16 plugin outputs!
    //    If host delivers a larger block than prepare(), chunk cleanly so scratch never overflows.
    int rendered = 0;
    while (rendered < numSamples)
    {
        const int chunk = std::min(numSamples - rendered, maxBlockSize_);
        float* sL[kNumMixerBuses];
        float* sR[kNumMixerBuses];
        float* oL[kNumMixerBuses];
        float* oR[kNumMixerBuses];
        for (int b = 0; b < kNumMixerBuses; ++b)
        {
            sL[b] = scratchBusL_[static_cast<size_t>(b)].data();
            sR[b] = scratchBusR_[static_cast<size_t>(b)].data();
            oL[b] = outL[b] + rendered;
            oR[b] = outR[b] + rendered;
        }
        sampler_.renderBlock(sL, sR, chunk);
        mixer_.process(sL, sR, oL, oR, chunk, bpm);
        rendered += chunk;
    }

    // 6. Publish lightweight live status telemetry.
    telPlaying_.store(isPlaying, std::memory_order_relaxed);
    telBpm_.store(bpm, std::memory_order_relaxed);
    telInFill_.store(currentBar_.isFillBar, std::memory_order_relaxed);
    telPartIndex_.store(currentArrDec_.partIndex, std::memory_order_relaxed);
    telBarInPart_.store(currentArrDec_.barInPart, std::memory_order_relaxed);
    telPartTotalBars_.store(currentArrDec_.partTotalBars, std::memory_order_relaxed);
    telLiveLoopActive_.store(liveLoop_.isActive(), std::memory_order_relaxed);
    telLiveLoopBars_.store(liveLoop_.lengthBars(), std::memory_order_relaxed);
    const auto& followAnalysis = audioAnalyzer_.getAnalysis();
    telFollowActive_.store(followEnabled && (followAnalysis.isActive || followController_.getExtractedGroove().isValid),
                           std::memory_order_relaxed);
    telFollowEnergy_.store(followAnalysis.smoothedEnergy, std::memory_order_relaxed);
}

EngineTelemetrySnapshot DrummerEngine::getTelemetry() const noexcept
{
    EngineTelemetrySnapshot s{};
    s.playing          = telPlaying_.load(std::memory_order_relaxed);
    s.bpm              = telBpm_.load(std::memory_order_relaxed);
    s.currentBar       = telBar_.load(std::memory_order_relaxed);
    s.beatInBar        = telBeatInBar_.load(std::memory_order_relaxed);
    s.inFill           = telInFill_.load(std::memory_order_relaxed);
    s.arrangerEnabled  = getParameter(PARAM_ARRANGER_ENABLED) >= 0.5f;
    s.activePartIndex  = telPartIndex_.load(std::memory_order_relaxed);
    s.barInPart        = telBarInPart_.load(std::memory_order_relaxed);
    s.partTotalBars    = telPartTotalBars_.load(std::memory_order_relaxed);
    s.liveLoopActive   = telLiveLoopActive_.load(std::memory_order_relaxed);
    s.liveLoopBars     = telLiveLoopBars_.load(std::memory_order_relaxed);
    s.followActive     = telFollowActive_.load(std::memory_order_relaxed);
    s.followEnergy     = telFollowEnergy_.load(std::memory_order_relaxed);
    const int styleOv  = activeStyleOverride_.load(std::memory_order_relaxed);
    const int drumOv   = activeDrummerOverride_.load(std::memory_order_relaxed);
    s.styleIndex       = (styleOv >= 0) ? styleOv : static_cast<int>(getParameter(PARAM_STYLE) + 0.5f);
    s.drummerIndex     = (drumOv >= 0)  ? drumOv  : static_cast<int>(getParameter(PARAM_DRUMMER) + 0.5f);
    s.sectionIndex     = static_cast<int>(getParameter(PARAM_SECTION) + 0.5f);
    s.droppedConflicts = telDroppedConflicts_.load(std::memory_order_relaxed);
    s.reassignedLimbs  = telReassignedLimbs_.load(std::memory_order_relaxed);
    s.gmdStatsLoaded   = feelEngine_.hasTimingStats();

    for (int i = 0; i < kNumDrumPieces; ++i)
        s.pieceEnergy[static_cast<size_t>(i)] = pieceEnergy_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
    for (int i = 0; i < kNumLimbs; ++i)
        s.limbEnergy[static_cast<size_t>(i)] = limbEnergy_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
    for (int b = 0; b < kNumMixerBuses; ++b)
        s.mixerMeters[static_cast<size_t>(b)] = mixer_.getMeters(b);
    return s;
}

std::vector<uint8_t> DrummerEngine::exportCurrentBarMidi() const
{
    std::vector<ComposedBar> bars { getDisplayBarSnapshot() };
    return MidiFileWriter::buildSmfFromBars(bars, telBpm_.load(std::memory_order_relaxed),
                                            sampler_.keymap(), "GrooveMind Bar");
}

std::vector<uint8_t> DrummerEngine::exportLiveLoopMidi() const
{
    const auto ll = getLiveLoopSnapshot();
    std::vector<ComposedBar> bars;
    const double bpm = telBpm_.load(std::memory_order_relaxed);
    if (ll.capturedBars() > 0)
    {
        const int n = std::clamp(std::min(ll.lengthBars(), ll.capturedBars()), 1, LiveLoopBuffer::kMaxBars);
        for (int i = 0; i < n; ++i)
            bars.push_back(ll.barAt(i));
    }
    else
    {
        bars.push_back(getDisplayBarSnapshot());
    }
    return MidiFileWriter::buildSmfFromBars(bars, bpm, sampler_.keymap(), "GrooveMind LiveLoop");
}

std::vector<uint8_t> DrummerEngine::exportArrangementMidi() const
{
    const auto arrCopy = getArrangerSnapshot();
    const double bpm = telBpm_.load(std::memory_order_relaxed);
    const auto baseCtx = buildExportBaseContext(bpm);
    return MidiFileWriter::exportArrangement(arrCopy, composer_, styles_, drummers_,
                                             feelEngine_, baseCtx, sampler_.keymap());
}

} // namespace groovemind
