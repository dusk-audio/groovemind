// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "DrummerEngine.hpp"
#include "MiniJson.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>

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
    prevBarBoundary_.clear();
    hasPrevBarBoundary_   = false;
    currentIncomingBoundary_.clear();
    hasCurrentIncomingBoundary_ = false;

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

    bool overrideCleared = false;
    if (index == PARAM_STYLE)
    {
        if (activeStyleOverride_.exchange(-1, std::memory_order_relaxed) >= 0)
            overrideCleared = true;
    }
    if (index == PARAM_DRUMMER)
    {
        if (activeDrummerOverride_.exchange(-1, std::memory_order_relaxed) >= 0)
            overrideCleared = true;
    }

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

    if (overrideCleared
        || (index != PARAM_MAIN_GAIN_DB && index != PARAM_DELAY_MIX
            && index != PARAM_DYNAMIC_SCALING && index != PARAM_ACCUMULATION
            && index != PARAM_INTERNAL_PLAY && std::abs(snapped - prev) > 1e-4f))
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
    // Pick up any validated non-RT workstation state restore atomically on the audio thread.
    const uint64_t pendingGen = pendingRtStateGen_.load(std::memory_order_acquire);
    if (appliedRtStateGen_.load(std::memory_order_relaxed) != pendingGen)
    {
        const RestoredRtState restored = inboundRtState_.snapshot();
        // The snapshot carries its own generation, so a restore published while we
        // were snapshotting is applied exactly once (and never re-applied over
        // commands that ran after its first application).
        if (restored.gen != appliedRtStateGen_.load(std::memory_order_relaxed))
        {
            arranger_  = restored.arranger;
            userEdits_ = restored.userEdits;
            liveLoop_  = restored.liveLoop;
            prevBarBoundary_.clear();
            hasPrevBarBoundary_ = false;
            currentIncomingBoundary_.clear();
            hasCurrentIncomingBoundary_ = false;
            barDirty_ = true;
            publishArrangerSnapshot();
            publishUserEditsSnapshot();
            publishLiveLoopSnapshot();
            appliedRtStateGen_.store(restored.gen, std::memory_order_release);
        }
    }

    EngineCommand cmd;
    const uint64_t appliedGen = appliedRtStateGen_.load(std::memory_order_relaxed);
    while (cmdQueue_.pop(cmd))
    {
        // Discard commands submitted before the latest state restore was
        // requested; commands submitted after it keep the restored generation.
        if (cmd.workstationGen < appliedGen)
            continue;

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
                liveLoop_.setOriginBar(startBar);
                LimbBoundaryState capBoundary{};
                bool hasCapBoundary = false;
                for (int i = 0; i < len; ++i)
                {
                    ArrangerBarDecision dec{};
                    const auto ctx = buildContextForBar(startBar + i, lastKnownBpm_, dec);
                    ComposedBar b;
                    composer_.composeBar(ctx, styles_, drummers_, feelEngine_,
                                         (i == 0 && userEdits_.count > 0) ? &userEdits_ : nullptr,
                                         b, hasCapBoundary ? &capBoundary : nullptr);
                    capBoundary = LimbSimulator::extractTerminalState(b, drummers_.get(ctx.drummerIndex), ctx.bpm, true);
                    hasCapBoundary = true;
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
                liveLoop_.setOriginBar(startBar);
                LimbBoundaryState capBoundary{};
                bool hasCapBoundary = false;
                for (int i = 0; i < len; ++i)
                {
                    ArrangerBarDecision dec{};
                    const auto ctx = buildContextForBar(startBar + i, lastKnownBpm_, dec);
                    ComposedBar b;
                    composer_.composeBar(ctx, styles_, drummers_, feelEngine_, nullptr,
                                         b, hasCapBoundary ? &capBoundary : nullptr);
                    capBoundary = LimbSimulator::extractTerminalState(b, drummers_.get(ctx.drummerIndex), ctx.bpm, true);
                    hasCapBoundary = true;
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
                activeStyleOverride_.store(cmd.a < 0 ? -1 : std::clamp(cmd.a, 0, std::max(0, styles_.count() - 1)),
                                           std::memory_order_relaxed);
                barDirty_ = true;
                break;
            case EngineCommandKind::SetExpansionDrummerIndex:
                activeDrummerOverride_.store(cmd.a < 0 ? -1 : std::clamp(cmd.a, 0, std::max(0, drummers_.count() - 1)),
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
    const int fillMode    = static_cast<int>(getParameter(PARAM_FILL_MODE) + 0.5f);
    ctx.enableGrooveLayer = enableGrooveLayer_.load(std::memory_order_relaxed);
    ctx.enableAccentLayer = enableAccentLayer_.load(std::memory_order_relaxed);
    ctx.enableFillLayer   = enableFillLayer_.load(std::memory_order_relaxed) && (fillMode != 2);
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
        ctx.followDensity = std::clamp(analysis.onsetDensity, 0.0f, 1.0f);
        for (size_t i = 0; i < 16; ++i)
            ctx.followAccentGrid[i] = extracted.isValid
                ? std::clamp(extracted.velocityMultipliers[i] - 0.5f, 0.0f, 1.0f)
                : 0.0f;
    }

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
    if (fillMode != 2
        && (manualFillPending_.load(std::memory_order_relaxed) || ctx.barIndex == lastBarTriggeredFill_))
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
    const int fillMode    = static_cast<int>(getParameter(PARAM_FILL_MODE) + 0.5f);
    ctx.enableGrooveLayer = enableGrooveLayer_.load(std::memory_order_relaxed);
    ctx.enableAccentLayer = enableAccentLayer_.load(std::memory_order_relaxed);
    ctx.enableFillLayer   = enableFillLayer_.load(std::memory_order_relaxed) && (fillMode != 2);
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

ComposedBar DrummerEngine::applyUserEditsToLiveLoopBar(const ComposedBar& baseBar,
                                                       const UserBarEditSet& edits,
                                                       double bpm,
                                                       const LimbBoundaryState* prevBoundary) const noexcept
{
    const auto& drummer = drummers_.get(baseBar.drummerIndex);
    const double safeBpm = std::clamp(bpm, 30.0, 300.0);
    const double msPerBeat = 60000.0 / safeBpm;

    if (edits.count <= 0)
    {
        ComposedBar result = baseBar;
        if (prevBoundary != nullptr)
            LimbSimulator::enforcePerformedPlayability(result, drummer, safeBpm, prevBoundary);
        return result;
    }

    // Build candidate bar preserving the frozen LiveLoop's original events and feel
    // timings while layering UserEdit additions through LimbSimulator playability checks.
    ComposedBar candidates = baseBar;
    const double stepBeats = candidates.barLengthBeats / static_cast<double>(std::max(1, candidates.subdivisions));

    // Compact any muted slots before adding edits.
    int writeIdx = 0;
    for (int j = 0; j < candidates.count; ++j)
    {
        if (!candidates.events[static_cast<size_t>(j)].muted)
        {
            if (writeIdx != j)
                candidates.events[static_cast<size_t>(writeIdx)] = candidates.events[static_cast<size_t>(j)];
            ++writeIdx;
        }
    }
    candidates.count = writeIdx;

    for (int i = 0; i < edits.count; ++i)
    {
        const auto& ed = edits.edits[static_cast<size_t>(i)];
        if (!ed.active || !ed.addHit || ed.step >= static_cast<uint8_t>(candidates.subdivisions))
            continue;

        // A newer edit for the same step+limb replaces any frozen UserEdit already
        // captured in the loop (otherwise both would compete and the frozen hit
        // would win the same-limb conflict in the solver).
        {
            int keep = 0;
            for (int j = 0; j < candidates.count; ++j)
            {
                const auto& ev = candidates.events[static_cast<size_t>(j)];
                const bool staleUserEdit = (ev.layer == EventLayer::UserEdit)
                    && ev.stepIndex == ed.step && ev.limb == ed.limb;
                if (!staleUserEdit)
                {
                    if (keep != j)
                        candidates.events[static_cast<size_t>(keep)] = ev;
                    ++keep;
                }
            }
            candidates.count = keep;
        }

        if (candidates.count >= ComposedBar::kMaxEvents)
        {
            int victim = -1;
            int lowestLayer = static_cast<int>(EventLayer::UserEdit);
            for (int j = 0; j < candidates.count; ++j)
            {
                const int lyr = static_cast<int>(candidates.events[static_cast<size_t>(j)].layer);
                if (lyr < lowestLayer)
                {
                    lowestLayer = lyr;
                    victim = j;
                }
            }
            if (victim >= 0)
            {
                candidates.events[static_cast<size_t>(victim)] = candidates.events[static_cast<size_t>(candidates.count - 1)];
                --candidates.count;
            }
        }

        DrumEvent ev{};
        ev.beatPosition   = static_cast<double>(ed.step) * stepBeats;
        ev.timingOffsetMs = std::clamp(ed.timingOffsetMs, -30.0f, 30.0f);
        ev.playedBeat     = std::clamp(ev.beatPosition + static_cast<double>(ev.timingOffsetMs) / msPerBeat,
                                       0.0, candidates.barLengthBeats - 1e-4);
        ev.velocity       = std::clamp(ed.velocity, 0.05f, 1.0f);
        ev.piece          = ed.piece;
        ev.limb           = ed.limb;
        ev.layer          = EventLayer::UserEdit;
        ev.stepIndex      = ed.step;
        candidates.add(ev);
    }

    // Run biomechanical 4-limb solver so LiveLoop user edits obey the exact same
    // stroke-rate, reach, hi-hat exclusivity, and cross-bar limits as live composition.
    ComposedBar solved{};
    liveLoopLimbSim_.solve(candidates, drummer, safeBpm, solved, prevBoundary);

    // Apply post-solve muteProcedural strictly against resolved limbs.
    int outIdx = 0;
    for (int j = 0; j < solved.count; ++j)
    {
        const auto& ev = solved.events[static_cast<size_t>(j)];
        bool suppressed = false;
        if (ev.layer != EventLayer::UserEdit)
        {
            for (int i = 0; i < edits.count; ++i)
            {
                const auto& ed = edits.edits[static_cast<size_t>(i)];
                if (ed.active && ed.muteProcedural && ev.stepIndex == ed.step && ev.limb == ed.limb)
                {
                    suppressed = true;
                    break;
                }
            }
        }
        if (!suppressed)
        {
            if (outIdx != j)
                solved.events[static_cast<size_t>(outIdx)] = ev;
            ++outIdx;
        }
    }
    solved.count = outIdx;

    LimbSimulator::enforcePerformedPlayability(solved, drummer, safeBpm, prevBoundary);
    return solved;
}

void DrummerEngine::ensureBarComposed(int barIndex, double bpm) noexcept
{
    // Consume the dirty flag before composing so a parameter change arriving
    // concurrently during composition stays pending for the next block.
    const bool dirty = barDirty_.exchange(false, std::memory_order_relaxed);
    if (!dirty && barIndex == composedBarIndex_)
        return;

    const bool sequential = (composedBarIndex_ >= 0 && barIndex == composedBarIndex_ + 1);
    const bool sameBar    = (composedBarIndex_ >= 0 && barIndex == composedBarIndex_);
    // Sequential bar advance uses the previous bar's terminal state; a same-bar
    // recomposition (e.g. parameter edit) retains the incoming boundary the bar
    // was originally composed with so early strokes keep their cross-bar constraint.
    const LimbBoundaryState* boundaryPtr = nullptr;
    if (sequential && hasPrevBarBoundary_)
        boundaryPtr = &prevBarBoundary_;
    else if (sameBar && hasCurrentIncomingBoundary_)
        boundaryPtr = &currentIncomingBoundary_;

    const bool liveLoopWanted = getParameter(PARAM_LIVELOOP_ENABLED) >= 0.5f;
    if (liveLoopWanted && liveLoop_.capturedBars() > 0)
    {
        const bool wasActive = liveLoop_.isActive();
        liveLoop_.setActive(true);
        // Publish the activation transition so LiveLoop exports see the active
        // loop that playback just started (restored loops may be inactive on load).
        if (!wasActive)
            publishLiveLoopSnapshot();
        const ComposedBar& frozen = liveLoop_.getBarForPlayback(barIndex);
        // Check wrap-around / sequential limb boundary when replaying the frozen loop.
        currentBar_ = applyUserEditsToLiveLoopBar(frozen, userEdits_, bpm, boundaryPtr);
        if (boundaryPtr != nullptr)
        {
            currentIncomingBoundary_     = *boundaryPtr;
            hasCurrentIncomingBoundary_  = true;
        }
        else
        {
            currentIncomingBoundary_.clear();
            hasCurrentIncomingBoundary_  = false;
        }
        prevBarBoundary_    = LimbSimulator::extractTerminalState(currentBar_, drummers_.get(currentBar_.drummerIndex), bpm, true);
        hasPrevBarBoundary_ = true;
        composedBarIndex_   = barIndex;
        publishDisplayBar(currentBar_);
        return;
    }

    liveLoop_.setActive(false);

    if (manualFillPending_.exchange(false, std::memory_order_relaxed))
        lastBarTriggeredFill_ = barIndex;

    ArrangerBarDecision arrDec{};
    auto ctx = buildContextForBar(barIndex, bpm, arrDec);
    if (prevBarWasFill_ && sequential)
        ctx.crashOnDownbeat = true;

    lastLimbStats_ = composer_.composeBar(ctx, styles_, drummers_, feelEngine_,
                                          userEdits_.count > 0 ? &userEdits_ : nullptr,
                                          currentBar_, boundaryPtr);
    currentArrDec_      = arrDec;
    prevBarWasFill_     = currentBar_.isFillBar;
    if (boundaryPtr != nullptr)
    {
        currentIncomingBoundary_    = *boundaryPtr;
        hasCurrentIncomingBoundary_ = true;
    }
    else
    {
        currentIncomingBoundary_.clear();
        hasCurrentIncomingBoundary_ = false;
    }
    prevBarBoundary_    = LimbSimulator::extractTerminalState(currentBar_, drummers_.get(currentBar_.drummerIndex), bpm, true);
    hasPrevBarBoundary_ = true;
    composedBarIndex_   = barIndex;

    // Rolling background LiveLoop capture while LiveLoop is inactive:
    // keeps the most recent `lengthBars()` distinct bars ready so flipping
    // LiveLoop ON freezes the current groove rather than stale early bars.
    liveLoop_.pushRollingBar(currentBar_);
    publishLiveLoopSnapshot();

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
                composedBarIndex_   = -1;
                hasPrevBarBoundary_ = false;
                prevBarBoundary_.clear();
                hasCurrentIncomingBoundary_ = false;
                currentIncomingBoundary_.clear();
                barDirty_ = true;
            }
            internalPpq_ = startPpq + blockBeats;
        }
        else
        {
            if (!wasPlaying_)
            {
                internalPpq_        = 0.0;
                composedBarIndex_   = -1;
                hasPrevBarBoundary_ = false;
                prevBarBoundary_.clear();
                hasCurrentIncomingBoundary_ = false;
                currentIncomingBoundary_.clear();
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

                    // Emit MIDI note-on (channel 10) + sample-accurate note-off
                    // (emitting inside the current block when it fits, otherwise
                    // carrying only the remaining samples into the next block).
                    const uint8_t midiNote = pieceToMidiNote(ev.piece, keymap);
                    const uint8_t midiVel = static_cast<uint8_t>(std::clamp(
                        static_cast<int>(std::lround(ev.velocity * 127.0f)), 1, 127));
                    midiOut.addNoteOn(10, midiNote, midiVel, sampleOffset);

                    const int offOffsetInBlock = sampleOffset + noteDurSamples;
                    if (offOffsetInBlock < numSamples)
                    {
                        midiOut.addNoteOff(10, midiNote, offOffsetInBlock);
                    }
                    else
                    {
                        for (auto& off : pendingNoteOffs_)
                        {
                            if (!off.active)
                            {
                                off.active = true;
                                off.note = midiNote;
                                off.samplesRemaining = offOffsetInBlock - numSamples;
                                break;
                            }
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

    // Emit events in ascending sample-offset order: pending note-offs from the
    // previous block are appended before newly generated note-ons earlier in this
    // block, which would otherwise produce decreasing timestamps for hosts.
    midiOut.sortBySampleOffset();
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
    if (!ll.isActive() || ll.capturedBars() <= 0)
        return {}; // No captured/active LiveLoop: decline rather than export a different performance.

    const auto edits = getUserEditsSnapshot();
    std::vector<ComposedBar> bars;
    const double bpm = telBpm_.load(std::memory_order_relaxed);
    const int n = std::clamp(std::min(ll.lengthBars(), ll.capturedBars()), 1, LiveLoopBuffer::kMaxBars);
    LimbBoundaryState boundary{};
    bool hasBoundary = false;
    for (int i = 0; i < n; ++i)
    {
        const ComposedBar edited = applyUserEditsToLiveLoopBar(
            ll.barAt(i), edits, bpm, hasBoundary ? &boundary : nullptr);
        boundary = LimbSimulator::extractTerminalState(
            edited, drummers_.get(edited.drummerIndex), bpm, true);
        hasBoundary = true;
        bars.push_back(edited);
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

namespace
{
void appendJsonEscapedString(std::ostringstream& oss, const std::string& s)
{
    oss << '"';
    for (unsigned char c : s)
    {
        switch (c)
        {
            case '"':  oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b";  break;
            case '\f': oss << "\\f";  break;
            case '\n': oss << "\\n";  break;
            case '\r': oss << "\\r";  break;
            case '\t': oss << "\\t";  break;
            default:
                if (c < 0x20u)
                    oss << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(c) << std::dec;
                else
                    oss << static_cast<char>(c);
                break;
        }
    }
    oss << '"';
}

bool readStrictBool(const JsonValue& obj, std::string_view key, bool& out) noexcept
{
    if (!obj.has(key)) return false;
    const auto& v = obj.get(key);
    if (!v.isBool()) return false;
    out = v.asBool();
    return true;
}

bool readStrictInt(const JsonValue& obj, std::string_view key, int minV, int maxV, int& out) noexcept
{
    if (!obj.has(key)) return false;
    const auto& v = obj.get(key);
    if (!v.isNumber()) return false;
    const double d = v.asDouble();
    if (!std::isfinite(d) || std::floor(d) != d) return false;
    if (d < static_cast<double>(minV) || d > static_cast<double>(maxV)) return false;
    out = static_cast<int>(d);
    return true;
}

bool readStrictFloat(const JsonValue& obj, std::string_view key, float minV, float maxV, float& out) noexcept
{
    if (!obj.has(key)) return false;
    const auto& v = obj.get(key);
    if (!v.isNumber()) return false;
    const double d = v.asDouble();
    if (!std::isfinite(d)) return false;
    if (d < static_cast<double>(minV) - 1e-4 || d > static_cast<double>(maxV) + 1e-4) return false;
    out = std::clamp(static_cast<float>(d), minV, maxV);
    return true;
}

bool readStrictDouble(const JsonValue& obj, std::string_view key, double minV, double maxV, double& out) noexcept
{
    if (!obj.has(key)) return false;
    const auto& v = obj.get(key);
    if (!v.isNumber()) return false;
    const double d = v.asDouble();
    if (!std::isfinite(d)) return false;
    if (d < minV - 1e-4 || d > maxV + 1e-4) return false;
    out = std::clamp(d, minV, maxV);
    return true;
}
} // namespace

std::string DrummerEngine::serializeWorkstationStateJson() const
{
    SongArranger   arr{};
    UserBarEditSet edits{};
    LiveLoopBuffer ll{};

    // If a non-RT restore has not yet been consumed by processBlock(), serialize
    // from the cached validated restore so immediate getState() after setState()
    // is byte-for-byte deterministic without waiting for an audio block.
    {
        std::lock_guard<std::mutex> lock(stateRestoreMutex_);
        if (pendingRtStateGen_.load(std::memory_order_acquire) != appliedRtStateGen_.load(std::memory_order_acquire))
        {
            arr   = cachedRestoredRtState_.arranger;
            edits = cachedRestoredRtState_.userEdits;
            ll    = cachedRestoredRtState_.liveLoop;
        }
        else
        {
            arr   = getArrangerSnapshot();
            edits = getUserEditsSnapshot();
            ll    = getLiveLoopSnapshot();
        }
    }

    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(6);

    const int styleOv = activeStyleOverride_.load(std::memory_order_relaxed);
    const int drumOv  = activeDrummerOverride_.load(std::memory_order_relaxed);
    const std::string styleOvId = (styleOv >= 0 && styleOv < styles_.count()) ? styles_.get(styleOv).id : std::string();
    const std::string drumOvId  = (drumOv  >= 0 && drumOv  < drummers_.count()) ? drummers_.get(drumOv).id : std::string();

    oss << "{\"version\":1";
    oss << ",\"style_override_id\":"; appendJsonEscapedString(oss, styleOvId);
    oss << ",\"drummer_override_id\":"; appendJsonEscapedString(oss, drumOvId);
    oss << ",\"layers\":{\"groove\":" << (enableGrooveLayer_.load(std::memory_order_relaxed) ? "true" : "false")
        << ",\"accent\":" << (enableAccentLayer_.load(std::memory_order_relaxed) ? "true" : "false")
        << ",\"fill\":"   << (enableFillLayer_.load(std::memory_order_relaxed)   ? "true" : "false") << "}";

    oss << ",\"feel\":{\"timing_var\":" << timingVariation_.load(std::memory_order_relaxed)
        << ",\"power_var\":" << powerVariation_.load(std::memory_order_relaxed)
        << ",\"pocket_ms\":[";
    for (int f = 0; f < kNumDrumFamilies; ++f)
    {
        if (f > 0) oss << ',';
        oss << pocketTrimMs_[static_cast<size_t>(f)].load(std::memory_order_relaxed);
    }
    oss << "]}";

    // Arranger
    oss << ",\"arranger\":{\"loop_song\":" << (arr.isLoopingSong() ? "true" : "false") << ",\"parts\":[";
    for (int i = 0; i < arr.partCount(); ++i)
    {
        if (i > 0) oss << ',';
        const auto& p = arr.part(i);
        oss << "{\"sec\":" << p.sectionIndex
            << ",\"bars\":" << p.bars
            << ",\"e\":" << p.energyOverride
            << ",\"c\":" << p.complexityOverride
            << ",\"l\":" << p.loudnessOverride
            << ",\"tf\":" << (p.transitionFill ? "true" : "false")
            << ",\"tfb\":" << p.transitionFillBeats
            << ",\"tfi\":" << p.transitionIntensity
            << ",\"rfe\":" << p.repetitionFillEvery
            << ",\"rfb\":" << p.repetitionFillBeats
            << ",\"rfi\":" << p.repetitionIntensity << "}";
    }
    oss << "]}";

    // Limb Bar Editor edits
    oss << ",\"user_edits\":[";
    bool firstEdit = true;
    for (int i = 0; i < edits.count; ++i)
    {
        const auto& e = edits.edits[static_cast<size_t>(i)];
        if (!e.active) continue;
        if (!firstEdit) oss << ',';
        firstEdit = false;
        oss << "{\"step\":" << static_cast<int>(e.step)
            << ",\"limb\":" << static_cast<int>(e.limb)
            << ",\"piece\":" << static_cast<int>(e.piece)
            << ",\"vel\":" << e.velocity
            << ",\"nudge\":" << e.timingOffsetMs
            << ",\"add\":" << (e.addHit ? "true" : "false")
            << ",\"mute\":" << (e.muteProcedural ? "true" : "false") << "}";
    }
    oss << "]";

    // Captured LiveLoop buffer
    oss << ",\"liveloop\":{\"len\":" << ll.lengthBars()
        << ",\"origin\":" << ll.originBar()
        << ",\"active\":" << (ll.isActive() ? "true" : "false")
        << ",\"bars\":[";
    const int capBars = std::clamp(ll.capturedBars(), 0, LiveLoopBuffer::kMaxBars);
    for (int b = 0; b < capBars; ++b)
    {
        if (b > 0) oss << ',';
        const auto& bar = ll.barAt(b);
        oss << "{\"idx\":" << bar.barIndex
            << ",\"sub\":" << bar.subdivisions
            << ",\"len\":" << bar.barLengthBeats
            << ",\"fill\":" << (bar.isFillBar ? "true" : "false")
            << ",\"fstart\":" << static_cast<int>(bar.fillStartStep)
            << ",\"st\":" << bar.styleIndex
            << ",\"dr\":" << bar.drummerIndex
            << ",\"sc\":" << bar.sectionIndex
            << ",\"ev\":[";
        for (int i = 0; i < bar.count; ++i)
        {
            if (i > 0) oss << ',';
            const auto& ev = bar.events[static_cast<size_t>(i)];
            oss << "{\"bp\":" << ev.beatPosition
                << ",\"pb\":" << ev.playedBeat
                << ",\"p\":" << static_cast<int>(ev.piece)
                << ",\"l\":" << static_cast<int>(ev.limb)
                << ",\"v\":" << ev.velocity
                << ",\"t\":" << ev.timingOffsetMs
                << ",\"ly\":" << static_cast<int>(ev.layer)
                << ",\"st\":" << static_cast<int>(ev.stepIndex)
                << ",\"fl\":" << (ev.flam ? "true" : "false")
                << ",\"m\":"  << (ev.muted ? "true" : "false") << "}";
        }
        oss << "]}";
    }
    oss << "]}";

    // 8-Bus Mixer channels & delay
    oss << ",\"mixer\":{\"buses\":[";
    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        if (b > 0) oss << ',';
        const auto ch = mixer_.getChannelSettings(b);
        oss << "{\"g\":" << ch.gainDb
            << ",\"pan\":" << ch.pan
            << ",\"m\":" << (ch.mute ? "true" : "false")
            << ",\"s\":" << (ch.solo ? "true" : "false")
            << ",\"rm\":" << (ch.routeToMain ? "true" : "false")
            << ",\"eq\":" << (ch.eqEnabled ? "true" : "false")
            << ",\"lo\":" << ch.eqLowDb
            << ",\"mid\":" << ch.eqMidDb
            << ",\"hi\":" << ch.eqHighDb
            << ",\"ce\":" << (ch.compEnabled ? "true" : "false")
            << ",\"ct\":" << ch.compThresholdDb
            << ",\"cr\":" << ch.compRatio
            << ",\"cm\":" << ch.compMakeupDb
            << ",\"ds\":" << ch.delaySend << "}";
    }
    const auto ds = mixer_.getDelaySettings();
    oss << "],\"delay\":{\"en\":" << (ds.enabled ? "true" : "false")
        << ",\"sync\":" << ds.syncIndex
        << ",\"fb\":" << ds.feedback
        << ",\"mix\":" << ds.mix
        << ",\"tone\":" << ds.toneHz
        << ",\"pp\":" << ds.pingPong << "}}";

    // 128-CC MIDI Controller Map
    oss << ",\"midi_map\":[";
    bool firstCc = true;
    for (int cc = 0; cc < 128; ++cc)
    {
        const auto tgt = midiMap_.targetForCc(static_cast<uint8_t>(cc));
        if (tgt == MidiControlTarget::None)
            continue;
        if (!firstCc) oss << ',';
        firstCc = false;
        oss << "{\"cc\":" << cc << ",\"t\":" << static_cast<int>(tgt) << "}";
    }
    oss << "]}";

    return oss.str();
}

bool DrummerEngine::applyWorkstationStateJson(const std::string& jsonText)
{
    if (jsonText.empty())
        return false;

    JsonValue root;
    if (!MiniJsonParser::parse(jsonText, root) || !root.isObject())
        return false;

    int version = 0;
    if (!readStrictInt(root, "version", 1, 1, version))
        return false;

    // 1. Validate EVERY field into temporaries before mutating any live state.
    int tmpStyleOv = -1;
    int tmpDrumOv  = -1;
    if (root.has("style_override_id"))
    {
        const auto& v = root.get("style_override_id");
        if (!v.isString()) return false;
        if (!v.asString().empty())
            tmpStyleOv = styles_.findById(v.asString());
    }
    if (root.has("drummer_override_id"))
    {
        const auto& v = root.get("drummer_override_id");
        if (!v.isString()) return false;
        if (!v.asString().empty())
            tmpDrumOv = drummers_.findById(v.asString());
    }

    bool tmpGroove = true, tmpAccent = true, tmpFill = true;
    if (!root.has("layers") || !root.get("layers").isObject()) return false;
    {
        const auto& ly = root.get("layers");
        if (!readStrictBool(ly, "groove", tmpGroove)
            || !readStrictBool(ly, "accent", tmpAccent)
            || !readStrictBool(ly, "fill",   tmpFill))
            return false;
    }

    float tmpTimingVar = 0.5f, tmpPowerVar = 0.5f;
    std::array<float, kNumDrumFamilies> tmpPocket{};
    if (!root.has("feel") || !root.get("feel").isObject()) return false;
    {
        const auto& fl = root.get("feel");
        if (!readStrictFloat(fl, "timing_var", 0.0f, 1.0f, tmpTimingVar)
            || !readStrictFloat(fl, "power_var", 0.0f, 1.0f, tmpPowerVar)
            || !fl.has("pocket_ms") || !fl.get("pocket_ms").isArray())
            return false;
        const auto& arr = fl.get("pocket_ms").asArray();
        if (arr.size() != static_cast<size_t>(kNumDrumFamilies)) return false;
        for (size_t f = 0; f < arr.size(); ++f)
        {
            if (!arr[f].isNumber() || !std::isfinite(arr[f].asDouble())) return false;
            const double d = arr[f].asDouble();
            if (d < -25.1 || d > 25.1) return false;
            tmpPocket[f] = std::clamp(static_cast<float>(d), -25.0f, 25.0f);
        }
    }

    // Arranger
    SongArranger tmpArr;
    if (!root.has("arranger") || !root.get("arranger").isObject()) return false;
    {
        const auto& ao = root.get("arranger");
        bool loopSong = true;
        if (!readStrictBool(ao, "loop_song", loopSong)
            || !ao.has("parts") || !ao.get("parts").isArray())
            return false;
        const auto& pa = ao.get("parts").asArray();
        if (pa.empty() || pa.size() > static_cast<size_t>(SongArranger::kMaxParts))
            return false;
        // Clear default arrangement by resetting and overwriting slots cleanly.
        SongArranger freshArr;
        while (freshArr.partCount() > 1)
            freshArr.removePart(freshArr.partCount() - 1);
        freshArr.setLoopingSong(loopSong);
        for (size_t i = 0; i < pa.size(); ++i)
        {
            if (!pa[i].isObject()) return false;
            SongPart p{};
            if (!readStrictInt(pa[i],   "sec",  0, 6,     p.sectionIndex)
                || !readStrictInt(pa[i],   "bars", 1, 32,    p.bars)
                || !readStrictFloat(pa[i], "e",   -1.0f, 1.0f, p.energyOverride)
                || !readStrictFloat(pa[i], "c",   -1.0f, 1.0f, p.complexityOverride)
                || !readStrictFloat(pa[i], "l",   -1.0f, 1.0f, p.loudnessOverride)
                || !readStrictBool(pa[i],  "tf",  p.transitionFill)
                || !readStrictInt(pa[i],   "tfb", 1, 8,      p.transitionFillBeats)
                || !readStrictFloat(pa[i], "tfi", 0.0f, 1.0f, p.transitionIntensity)
                || !readStrictInt(pa[i],   "rfe", 0, 16,     p.repetitionFillEvery)
                || !readStrictInt(pa[i],   "rfb", 1, 4,      p.repetitionFillBeats)
                || !readStrictFloat(pa[i], "rfi", 0.0f, 1.0f, p.repetitionIntensity))
                return false;
            if (i == 0)
                freshArr.part(0) = p;
            else if (!freshArr.addPart(p))
                return false;
        }
        tmpArr = freshArr;
    }

    // User Limb Edits
    UserBarEditSet tmpEdits{};
    if (!root.has("user_edits") || !root.get("user_edits").isArray()) return false;
    {
        const auto& ea = root.get("user_edits").asArray();
        if (ea.size() > static_cast<size_t>(UserBarEditSet::kMaxEdits)) return false;
        for (const auto& item : ea)
        {
            if (!item.isObject()) return false;
            int step = 0, limb = 0, piece = 0;
            UserLimbEdit ed{};
            ed.active = true;
            if (!readStrictInt(item,   "step",  0, 31,                  step)
                || !readStrictInt(item,   "limb",  0, kNumLimbs - 1,       limb)
                || !readStrictInt(item,   "piece", 0, kNumDrumPieces - 1,  piece)
                || !readStrictFloat(item, "vel",   0.05f, 1.0f,            ed.velocity)
                || !readStrictFloat(item, "nudge", -30.0f, 30.0f,          ed.timingOffsetMs)
                || !readStrictBool(item,  "add",   ed.addHit)
                || !readStrictBool(item,  "mute",  ed.muteProcedural))
                return false;
            ed.step  = static_cast<uint8_t>(step);
            ed.limb  = static_cast<Limb>(limb);
            ed.piece = static_cast<DrumPiece>(piece);
            tmpEdits.upsert(ed);
        }
    }

    // Captured LiveLoop
    LiveLoopBuffer tmpLiveLoop{};
    tmpLiveLoop.clear();
    if (!root.has("liveloop") || !root.get("liveloop").isObject()) return false;
    {
        const auto& lo = root.get("liveloop");
        int llLen = 2, llOrigin = 0;
        bool llActive = false;
        if (!readStrictInt(lo, "len", 1, 4, llLen)
            || !readStrictInt(lo, "origin", 0, 1000000, llOrigin)
            || !readStrictBool(lo, "active", llActive)
            || !lo.has("bars") || !lo.get("bars").isArray())
            return false;
        tmpLiveLoop.setLengthBars(llLen);
        tmpLiveLoop.setOriginBar(llOrigin);
        const auto& ba = lo.get("bars").asArray();
        if (ba.size() > static_cast<size_t>(LiveLoopBuffer::kMaxBars)) return false;
        for (size_t b = 0; b < ba.size(); ++b)
        {
            if (!ba[b].isObject()) return false;
            ComposedBar bar{};
            int fstart = 16;
            if (!readStrictInt(ba[b], "idx", 0, 1000000, bar.barIndex)
                || !readStrictInt(ba[b], "sub", 1, 32, bar.subdivisions)
                || !readStrictDouble(ba[b], "len", 1.0, 16.0, bar.barLengthBeats)
                || !readStrictBool(ba[b], "fill", bar.isFillBar)
                || !readStrictInt(ba[b], "fstart", 0, 32, fstart)
                || !readStrictInt(ba[b], "st", 0, std::max(0, styles_.count() - 1), bar.styleIndex)
                || !readStrictInt(ba[b], "dr", 0, std::max(0, drummers_.count() - 1), bar.drummerIndex)
                || !readStrictInt(ba[b], "sc", 0, 6, bar.sectionIndex)
                || !ba[b].has("ev") || !ba[b].get("ev").isArray())
                return false;
            bar.fillStartStep = static_cast<uint8_t>(fstart);
            const auto& eva = ba[b].get("ev").asArray();
            if (eva.size() > static_cast<size_t>(ComposedBar::kMaxEvents)) return false;
            for (const auto& ej : eva)
            {
                if (!ej.isObject()) return false;
                DrumEvent ev{};
                int p = 0, l = 0, ly = 0, st = 0;
                if (!readStrictDouble(ej, "bp", 0.0, 16.0, ev.beatPosition)
                    || !readStrictDouble(ej, "pb", 0.0, 16.0, ev.playedBeat)
                    || !readStrictInt(ej, "p", 0, kNumDrumPieces - 1, p)
                    || !readStrictInt(ej, "l", 0, kNumLimbs - 1, l)
                    || !readStrictFloat(ej, "v", 0.0f, 1.0f, ev.velocity)
                    || !readStrictFloat(ej, "t", -100.0f, 100.0f, ev.timingOffsetMs)
                    || !readStrictInt(ej, "ly", 0, 3, ly)
                    || !readStrictInt(ej, "st", 0, 31, st)
                    || !readStrictBool(ej, "fl", ev.flam)
                    || !readStrictBool(ej, "m", ev.muted))
                    return false;
                ev.piece     = static_cast<DrumPiece>(p);
                ev.limb      = static_cast<Limb>(l);
                ev.layer     = static_cast<EventLayer>(ly);
                ev.stepIndex = static_cast<uint8_t>(st);
                bar.add(ev);
            }
            tmpLiveLoop.storeBar(static_cast<int>(b), bar);
        }
        tmpLiveLoop.setActive(llActive);
    }

    // 8-Bus Mixer
    std::array<MixerChannelSettings, kNumMixerBuses> tmpBuses{};
    MixerDelaySettings tmpDelay{};
    if (!root.has("mixer") || !root.get("mixer").isObject()) return false;
    {
        const auto& mo = root.get("mixer");
        if (!mo.has("buses") || !mo.get("buses").isArray()
            || !mo.has("delay") || !mo.get("delay").isObject())
            return false;
        const auto& ba = mo.get("buses").asArray();
        if (ba.size() != static_cast<size_t>(kNumMixerBuses)) return false;
        for (size_t b = 0; b < ba.size(); ++b)
        {
            if (!ba[b].isObject()) return false;
            auto& ch = tmpBuses[b];
            if (!readStrictFloat(ba[b], "g",   -48.0f, 12.0f, ch.gainDb)
                || !readStrictFloat(ba[b], "pan", -1.0f,  1.0f,  ch.pan)
                || !readStrictBool(ba[b],  "m",   ch.mute)
                || !readStrictBool(ba[b],  "s",   ch.solo)
                || !readStrictBool(ba[b],  "rm",  ch.routeToMain)
                || !readStrictBool(ba[b],  "eq",  ch.eqEnabled)
                || !readStrictFloat(ba[b], "lo",  -12.0f, 12.0f, ch.eqLowDb)
                || !readStrictFloat(ba[b], "mid", -12.0f, 12.0f, ch.eqMidDb)
                || !readStrictFloat(ba[b], "hi",  -12.0f, 12.0f, ch.eqHighDb)
                || !readStrictBool(ba[b],  "ce",  ch.compEnabled)
                || !readStrictFloat(ba[b], "ct",  -36.0f,  0.0f, ch.compThresholdDb)
                || !readStrictFloat(ba[b], "cr",    1.0f, 12.0f, ch.compRatio)
                || !readStrictFloat(ba[b], "cm",    0.0f, 18.0f, ch.compMakeupDb)
                || !readStrictFloat(ba[b], "ds",    0.0f,  1.0f, ch.delaySend))
                return false;
        }
        const auto& d = mo.get("delay");
        if (!readStrictBool(d,  "en",   tmpDelay.enabled)
            || !readStrictInt(d,   "sync", 0, 3,          tmpDelay.syncIndex)
            || !readStrictFloat(d, "fb",   0.0f, 0.85f,   tmpDelay.feedback)
            || !readStrictFloat(d, "mix",  0.0f, 1.0f,    tmpDelay.mix)
            || !readStrictFloat(d, "tone", 800.0f, 12000.0f, tmpDelay.toneHz)
            || !readStrictFloat(d, "pp",   0.0f, 1.0f,    tmpDelay.pingPong))
            return false;
    }

    // MIDI Controller Map
    std::array<int16_t, 128> tmpCcMap{};
    tmpCcMap.fill(static_cast<int16_t>(MidiControlTarget::None));
    if (!root.has("midi_map") || !root.get("midi_map").isArray()) return false;
    {
        const auto& ma = root.get("midi_map").asArray();
        if (ma.size() > 128) return false;
        for (const auto& item : ma)
        {
            if (!item.isObject()) return false;
            int cc = 0, tgt = 0;
            if (!readStrictInt(item, "cc", 0, 127, cc)
                || !readStrictInt(item, "t", 0, kNumMidiTargets - 1, tgt))
                return false;
            tmpCcMap[static_cast<size_t>(cc)] = static_cast<int16_t>(tgt);
        }
    }

    // 2. All fields validated cleanly — commit atomically in one pass!
    activeStyleOverride_.store(tmpStyleOv, std::memory_order_relaxed);
    activeDrummerOverride_.store(tmpDrumOv, std::memory_order_relaxed);
    enableGrooveLayer_.store(tmpGroove, std::memory_order_relaxed);
    enableAccentLayer_.store(tmpAccent, std::memory_order_relaxed);
    enableFillLayer_.store(tmpFill, std::memory_order_relaxed);
    timingVariation_.store(tmpTimingVar, std::memory_order_relaxed);
    powerVariation_.store(tmpPowerVar, std::memory_order_relaxed);
    for (int f = 0; f < kNumDrumFamilies; ++f)
        pocketTrimMs_[static_cast<size_t>(f)].store(tmpPocket[static_cast<size_t>(f)], std::memory_order_relaxed);

    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        const auto& ch = tmpBuses[static_cast<size_t>(b)];
        mixer_.setChannelGainDb(b, ch.gainDb);
        mixer_.setChannelPan(b, ch.pan);
        mixer_.setChannelMute(b, ch.mute);
        mixer_.setChannelSolo(b, ch.solo);
        mixer_.setChannelRouteToMain(b, ch.routeToMain);
        mixer_.setChannelEqEnabled(b, ch.eqEnabled);
        mixer_.setChannelEq(b, ch.eqLowDb, ch.eqMidDb, ch.eqHighDb);
        mixer_.setChannelCompEnabled(b, ch.compEnabled);
        mixer_.setChannelComp(b, ch.compThresholdDb, ch.compRatio, ch.compMakeupDb);
        mixer_.setChannelDelaySend(b, ch.delaySend);
    }
    mixer_.setDelaySettings(tmpDelay);
    params_[PARAM_MAIN_GAIN_DB].store(normalizeParamValue(PARAM_MAIN_GAIN_DB, tmpBuses[BUS_MAIN].gainDb), std::memory_order_relaxed);
    params_[PARAM_DELAY_MIX].store(normalizeParamValue(PARAM_DELAY_MIX, tmpDelay.mix), std::memory_order_relaxed);

    midiMap_.clearAll();
    for (int cc = 0; cc < 128; ++cc)
    {
        const auto tgt = static_cast<MidiControlTarget>(tmpCcMap[static_cast<size_t>(cc)]);
        if (tgt != MidiControlTarget::None)
            midiMap_.assign(static_cast<uint8_t>(cc), tgt);
    }

    // Publish RT-owned Arranger / UserEdits / LiveLoop wait-free to the audio thread
    // and cache for immediate deterministic getState() readback.
    {
        std::lock_guard<std::mutex> lock(stateRestoreMutex_);
        const uint64_t newGen = pendingRtStateGen_.load(std::memory_order_relaxed) + 1u;
        cachedRestoredRtState_.gen       = newGen;
        cachedRestoredRtState_.arranger  = tmpArr;
        cachedRestoredRtState_.userEdits = tmpEdits;
        cachedRestoredRtState_.liveLoop  = tmpLiveLoop;
        inboundRtState_.publish(cachedRestoredRtState_);
        pendingRtStateGen_.store(newGen, std::memory_order_release);
    }

    return true;
}

} // namespace groovemind
