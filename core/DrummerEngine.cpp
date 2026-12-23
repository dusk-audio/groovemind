// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "DrummerEngine.hpp"
#include "MiniJson.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <sstream>
#include <thread>

namespace groovemind
{

namespace
{
// What the editor's kit shows of a hit.
void raise(std::atomic<float>& energy, float level) noexcept
{
    energy.store(std::max(level, energy.load(std::memory_order_relaxed)), std::memory_order_relaxed);
}
} // namespace

DrummerEngine::DrummerEngine()
{
    for (uint32_t i = 0; i < PARAM_COUNT; ++i)
        params_[i].store(kParamSpecs[i].def, std::memory_order_relaxed);
    mixer_.setChannelGainDb(BUS_MAIN, kParamSpecs[PARAM_MAIN_GAIN_DB].def);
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
    listener_.prepare(sampleRate_);

    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        scratchBusL_[static_cast<size_t>(b)].assign(static_cast<size_t>(maxBlockSize_), 0.0f);
        scratchBusR_[static_cast<size_t>(b)].assign(static_cast<size_t>(maxBlockSize_), 0.0f);
    }

    reset();
    // Pre-compose bar 0 so the Bar Editor has immediate content before playback starts.
    ensureBarComposed(0, lastKnownBpm_);
}

void DrummerEngine::reset() noexcept
{
    wasPlaying_           = false;
    internalPpq_          = 0.0;
    lastBlockEndPpq_      = kNoPosition;
    idleHostPpq_          = 0.0;
    browsing_             = false;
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
    heldSwirl_       = HeldSwirl{};
    endedSwirlCount_ = 0;
    idleBeat_        = 0.0;
    for (auto& e : pieceEnergy_)
        e.store(0.0f, std::memory_order_relaxed);
    for (auto& l : limbEnergy_)
        l.store(0.0f, std::memory_order_relaxed);

    sampler_.reset();
    mixer_.reset();
    listener_.reset(); // what it has heard stays
}

bool DrummerEngine::loadFeelStats(const std::filesystem::path& timingStatsPath)
{
    return feelEngine_.loadTimingStats(timingStatsPath);
}

int DrummerEngine::scanExpansions(const std::filesystem::path& expansionsDir)
{
    const int found = expansions_.scanDirectory(expansionsDir, styles_, drummers_);
    sampler_.setStockKits(expansions_.stockKits(), expansions_.stockKitPack());
    return found;
}

bool DrummerEngine::settleKit(std::chrono::milliseconds patience)
{
    askForKit();
    return sampler_.waitForKit(patience);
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

    // A new Style or Drummer replaces the one chosen from an expansion. The same value again does not: hosts
    // repeat what they know, above all right after restoring a project, and nobody chose anything then.
    bool overrideCleared = false;
    if (index == PARAM_STYLE && !styleValueDue_.exchange(false, std::memory_order_relaxed) && snapped != prev)
        overrideCleared = activeStyleOverride_.exchange(-1, std::memory_order_relaxed) >= 0;
    if (index == PARAM_DRUMMER && !drummerValueDue_.exchange(false, std::memory_order_relaxed) && snapped != prev)
        overrideCleared = activeDrummerOverride_.exchange(-1, std::memory_order_relaxed) >= 0;

    if (index == PARAM_DYNAMIC_SCALING)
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
    else if (index == PARAM_REGENERATE && snapped >= 0.5f && prev < 0.5f)
    {
        regenerate();
    }

    if (overrideCleared
        || (index != PARAM_MAIN_GAIN_DB && index != PARAM_DELAY_MIX
            && index != PARAM_DYNAMIC_SCALING && index != PARAM_ACCUMULATION
            && index != PARAM_INTERNAL_PLAY && !isRetiredParam(index) && std::abs(snapped - prev) > 1e-4f))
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

void DrummerEngine::regenerate() noexcept
{
    const uint32_t seed = variationSeed_.fetch_add(1u, std::memory_order_relaxed) + 1u;
    if (getParameter(PARAM_FILL_LOCK) < 0.5f)
        fillSeed_.store(seed, std::memory_order_relaxed);
    barDirty_ = true;
}

void DrummerEngine::setManualStep(bool snare, int slot, bool on) noexcept
{
    if (slot < 0 || slot >= ManualPattern::kMaxBars * ManualPattern::kSlotsPerBar)
        return;
    const uint64_t bit = uint64_t{ 1 } << slot;
    auto& lane = snare ? manualSnare_ : manualKick_;
    if (on)
        lane.fetch_or(bit, std::memory_order_relaxed);
    else
        lane.fetch_and(~bit, std::memory_order_relaxed);
    barDirty_ = true;
}

void DrummerEngine::setManualBars(int bars) noexcept
{
    manualBars_.store(ManualPattern::sanitizeBars(bars), std::memory_order_relaxed);
    barDirty_ = true;
}

void DrummerEngine::clearManualPattern() noexcept
{
    manualKick_.store(0u, std::memory_order_relaxed);
    manualSnare_.store(0u, std::memory_order_relaxed);
    barDirty_ = true;
}

ManualPattern DrummerEngine::manualPattern() const noexcept
{
    ManualPattern m{};
    m.kick  = manualKick_.load(std::memory_order_relaxed);
    m.snare = manualSnare_.load(std::memory_order_relaxed);
    m.bars  = manualBars_.load(std::memory_order_relaxed);
    return m;
}

void DrummerEngine::handleIncomingMidiNote(uint8_t note, uint8_t velocity, int delaySamples) noexcept
{
    const float normVel = static_cast<float>(std::min<uint8_t>(velocity, 127)) / 127.0f;
    const DrumPiece piece = midiNoteToPiece(static_cast<int>(note), sampler_.keymap());
    if (isSustained(piece))
    {
        if (velocity == 0)
        {
            if (heldSwirl_.held && endedSwirlCount_ < static_cast<int>(endedSwirls_.size()))
            {
                heldSwirl_.to = delaySamples;
                endedSwirls_[static_cast<size_t>(endedSwirlCount_++)] = heldSwirl_;
            }
            heldSwirl_ = HeldSwirl{};
            return;
        }
        if (!heldSwirl_.held)
            heldSwirl_.from = delaySamples;
        heldSwirl_.held  = true;
        heldSwirl_.level = normVel;
        return;
    }
    if (velocity == 0)
        return;
    sampler_.triggerHit(piece, normVel, Limb::RightHand, delaySamples);
    raise(pieceEnergy_[static_cast<size_t>(piece)], normVel);
}

// Whoever turns a controller chooses, even the value that already lies under an expansion's style or drummer.
void DrummerEngine::chooseBuiltIn(uint32_t index, float value) noexcept
{
    auto& expansionsChoice = index == PARAM_STYLE ? activeStyleOverride_ : activeDrummerOverride_;
    if (expansionsChoice.exchange(-1, std::memory_order_relaxed) >= 0)
        barDirty_ = true;
    setParameter(index, value);
}

void DrummerEngine::applyMidiCcAction(const MidiCcAction& action) noexcept
{
    const float v = std::clamp(action.normValue, 0.0f, 1.0f);
    switch (action.target)
    {
        case MidiControlTarget::Style:
            chooseBuiltIn(PARAM_STYLE, std::floor(v * static_cast<float>(kNumStyles - 1) + 0.5f));
            break;
        case MidiControlTarget::Drummer:
            chooseBuiltIn(PARAM_DRUMMER, std::floor(v * static_cast<float>(kNumDrummers - 1) + 0.5f));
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
        case MidiControlTarget::FillComplexity: setParameter(PARAM_FILL_COMPLEXITY, v); break;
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
        case MidiControlTarget::KickSnarePattern:
            setParameter(PARAM_KICK_SNARE_PATTERN, std::floor(v * static_cast<float>(kNumKickSnarePatternNames - 1) + 0.5f));
            break;
        case MidiControlTarget::Timekeeper:
            setParameter(PARAM_TIMEKEEPER, std::floor(v * static_cast<float>(kNumTimekeeperNames - 1) + 0.5f));
            break;
        case MidiControlTarget::TimekeeperPattern:
            setParameter(PARAM_TIMEKEEPER_PATTERN, std::floor(v * static_cast<float>(kNumTimekeeperPatternNames - 1) + 0.5f));
            break;
        case MidiControlTarget::FillAmount:    setParameter(PARAM_FILL_AMOUNT, v); break;
        case MidiControlTarget::GhostNotes:    setParameter(PARAM_GHOST_NOTES, v); break;
        case MidiControlTarget::Dynamics:      setParameter(PARAM_DYNAMICS, v * 2.0f); break;
        case MidiControlTarget::Percussion:
            setParameter(PARAM_PERCUSSION, std::floor(v * static_cast<float>(kNumPercussionNames - 1) + 0.5f));
            break;
        case MidiControlTarget::Brushes:
            setParameter(PARAM_BRUSHES, std::floor(v * static_cast<float>(kNumBrushesNames - 1) + 0.5f));
            break;
        case MidiControlTarget::Swirl:         setParameter(PARAM_SWIRL, v); break;
        case MidiControlTarget::Regenerate:
            if (v >= 0.5f) regenerate();
            break;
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
                regenerate();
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
            case EngineCommandKind::SetPowerVariation:
                powerVariation_.store(std::clamp(cmd.f0, 0.0f, 1.0f), std::memory_order_relaxed);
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

int DrummerEngine::styleInUse() const noexcept
{
    const int expansion = activeStyleOverride_.load(std::memory_order_relaxed);
    return expansion >= 0 ? expansion : static_cast<int>(getParameter(PARAM_STYLE) + 0.5f);
}

int DrummerEngine::drummerInUse() const noexcept
{
    const int expansion = activeDrummerOverride_.load(std::memory_order_relaxed);
    return expansion >= 0 ? expansion : static_cast<int>(getParameter(PARAM_DRUMMER) + 0.5f);
}

bool DrummerEngine::prefersBrushes(int styleIndex, int drummerIndex) const noexcept
{
    if (styles_.get(styleIndex).session.brushes || drummers_.get(drummerIndex).brushes)
        return true;
    // Only a kit that somebody chose has a say. The drummer's own follows what is in their hands.
    return sampler_.hasOwnKit() ? sampler_.isBrushKit()
                                : stockKit(static_cast<int>(getParameter(PARAM_KIT) + 0.5f)).brushes;
}

bool DrummerEngine::brushesInHand(int styleIndex, int drummerIndex) const noexcept
{
    switch (static_cast<int>(getParameter(PARAM_BRUSHES) + 0.5f))
    {
        case 1:  return false;
        case 2:  return true;
        default: return prefersBrushes(styleIndex, drummerIndex);
    }
}

int DrummerEngine::stockKitInUse() const noexcept
{
    const int chosen = static_cast<int>(getParameter(PARAM_KIT) + 0.5f);
    if (chosen != KIT_OF_THE_DRUMMER)
        return chosen;
    const int   style   = styleInUse();
    const auto& drummer = drummers_.get(drummerInUse());
    const bool  brushes = brushesInHand(style, drummerInUse());
    const int   ofStyle = styles_.get(style).session.kit;
    if (ofStyle != KIT_OF_THE_DRUMMER && stockKit(ofStyle).brushes == brushes)
        return ofStyle;
    return brushes ? drummer.brushKit : drummer.kit;
}

void DrummerEngine::askForKit() noexcept
{
    const int kit = stockKitInUse();
    sampler_.setSynthKitTone(stockKit(kit).builtInTone);
    sampler_.selectStockKit(kit);
}

CompositionContext DrummerEngine::buildBaseContext(double bpm) const noexcept
{
    auto on     = [this](uint32_t index) noexcept { return getParameter(index) >= 0.5f; };
    auto choice = [this](uint32_t index) noexcept { return static_cast<int>(getParameter(index) + 0.5f); };

    CompositionContext ctx{};
    ctx.styleIndex   = styleInUse();
    ctx.drummerIndex = drummerInUse();
    ctx.sectionIndex = choice(PARAM_SECTION);
    ctx.bpm          = std::clamp(bpm, 30.0, 300.0);

    ctx.complexity        = getParameter(PARAM_COMPLEXITY);
    ctx.loudness          = getParameter(PARAM_LOUDNESS);
    ctx.energy            = getParameter(PARAM_ENERGY);
    ctx.accentAmount      = getParameter(PARAM_ACCENT_AMOUNT);
    const int fillMode    = choice(PARAM_FILL_MODE);
    ctx.enableGrooveLayer = enableGrooveLayer_.load(std::memory_order_relaxed);
    ctx.enableAccentLayer = enableAccentLayer_.load(std::memory_order_relaxed);
    ctx.enableFillLayer   = enableFillLayer_.load(std::memory_order_relaxed) && (fillMode != 2);
    ctx.variationSeed     = variationSeed_.load(std::memory_order_relaxed);
    ctx.familyEnabled     = { on(PARAM_KICK_ENABLED), on(PARAM_SNARE_ENABLED), on(PARAM_HIHAT_ENABLED),
                              on(PARAM_TOMS_ENABLED), on(PARAM_CYMBALS_ENABLED) };

    ctx.feel.grooveAmount    = getParameter(PARAM_GROOVE);
    ctx.feel.pushPull        = getParameter(PARAM_PUSH_PULL);
    ctx.feel.swing           = getParameter(PARAM_SWING);
    ctx.feel.swingGrid       = static_cast<SwingGrid>(choice(PARAM_SWING_GRID));
    ctx.feel.dynamics        = getParameter(PARAM_DYNAMICS);
    ctx.feel.loudness        = ctx.loudness;
    ctx.feel.timingVariation = getParameter(PARAM_HUMANIZE);
    ctx.feel.powerVariation  = powerVariation_.load(std::memory_order_relaxed);
    for (int f = 0; f < kNumDrumFamilies; ++f)
        ctx.feel.pocketTrimMs[static_cast<size_t>(f)] = pocketTrimMs_[static_cast<size_t>(f)].load(std::memory_order_relaxed);

    auto& session = ctx.session;
    session.enabled                = on(PARAM_SESSION_MODE);
    session.kickSnarePattern       = choice(PARAM_KICK_SNARE_PATTERN);
    session.timekeeper             = static_cast<TimekeeperFocus>(choice(PARAM_TIMEKEEPER));
    session.timekeeperPattern      = choice(PARAM_TIMEKEEPER_PATTERN);
    session.timekeeperArticulation = choice(PARAM_TIMEKEEPER_ARTICULATION);
    session.snareArticulation      = static_cast<SnareArticulation>(choice(PARAM_SNARE_ARTICULATION));
    session.percussion             = static_cast<PercussionPattern>(choice(PARAM_PERCUSSION));
    session.tempoFeel              = static_cast<TempoFeel>(choice(PARAM_TEMPO_FEEL));
    session.ghostNotes             = getParameter(PARAM_GHOST_NOTES);
    session.fillAmount             = getParameter(PARAM_FILL_AMOUNT);
    session.fillEnd                = static_cast<FillEndPreset>(choice(PARAM_FILL_END));
    session.autoFills              = fillMode == 0;
    session.regionBars             = regionLengthIndexToBars(choice(PARAM_REGION_LENGTH));
    session.manualPattern          = on(PARAM_MANUAL_PATTERN);
    session.manual                 = manualPattern();
    session.grooveSeed             = ctx.variationSeed;
    session.fillSeed               = fillSeed_.load(std::memory_order_relaxed);
    session.brushes                = brushesInHand(ctx.styleIndex, ctx.drummerIndex);
    session.swirl                  = getParameter(PARAM_SWIRL);

    // In a part that always rolls in sixteenths, eighth swing would leave holes.
    if (session.enabled && styles_.get(ctx.styleIndex).session.busyHats < 0.2f)
        ctx.feel.swingGrid = SwingGrid::Sixteenth;

    ctx.fillIntensity   = getParameter(PARAM_FILL_COMPLEXITY);
    ctx.fillLengthBeats = fillLengthIndexToBeats(choice(PARAM_FILL_LENGTH));

    ctx.follow       = on(PARAM_FOLLOW_ENABLED) ? &heard_ : nullptr;
    ctx.followAmount = getParameter(PARAM_FOLLOW_AMOUNT);
    return ctx;
}

CompositionContext DrummerEngine::buildContextForBar(int barIndex,
                                                     double bpm,
                                                     ArrangerBarDecision& outArrDec) const noexcept
{
    CompositionContext ctx = buildBaseContext(bpm);
    ctx.barIndex = std::max(0, barIndex);
    const int fillMode = static_cast<int>(getParameter(PARAM_FILL_MODE) + 0.5f);

    const CompositionContext globals = ctx;

    // Arranger evaluation (overrides section, energy, transition & repetition fills).
    const bool arrangerOn = getParameter(PARAM_ARRANGER_ENABLED) >= 0.5f && arranger_.partCount() > 0;
    if (arrangerOn)
    {
        outArrDec = arranger_.evaluateBar(ctx.barIndex);
        applyArrangerDecision(ctx, outArrDec);
    }
    else
    {
        const int phraseBars = ctx.session.enabled ? ctx.session.regionBars : 4;
        outArrDec = ArrangerBarDecision{};
        outArrDec.sectionIndex  = ctx.sectionIndex;
        outArrDec.barInPart     = ctx.barIndex % phraseBars;
        outArrDec.partTotalBars = phraseBars;
        applyFreePlay(ctx);
    }

    // Manual fill override takes highest priority unless Fill Mode == Off.
    if (fillMode != 2
        && (manualFillPending_.load(std::memory_order_relaxed) || ctx.barIndex == lastBarTriggeredFill_))
    {
        ctx.fillActive = true;
        if (ctx.session.enabled) // one bar at most: nothing continues it in the next bar
            ctx.fillLengthBeats = std::min(ctx.fillLengthBeats, 4);
    }

    resolveSessionBar(ctx, globals, arrangerOn ? &arranger_ : nullptr, styles_, drummers_,
                      ctx.barIndex == lastBarTriggeredFill_ + 1);
    return ctx;
}

SessionRegionPlan DrummerEngine::getSessionRegionPlan(int barIndex) const noexcept
{
    const auto arranger = getArrangerSnapshot();
    const bool arrangerOn = getParameter(PARAM_ARRANGER_ENABLED) >= 0.5f && arranger.partCount() > 0;
    const CompositionContext globals = buildBaseContext(telBpm_.load(std::memory_order_relaxed));

    const int bar = std::max(0, barIndex);
    const auto dec = arranger.evaluateBar(bar);
    SessionRegionPlan plan{};
    plan.bars     = std::clamp(arrangerOn ? dec.partTotalBars : globals.session.regionBars, 1, SessionRegionPlan::kMaxBars);
    plan.firstBar = std::max(0, bar - (arrangerOn ? dec.barInPart : bar % plan.bars));

    for (int i = 0; i < plan.bars; ++i)
    {
        CompositionContext ctx = globals;
        ctx.barIndex = plan.firstBar + i;
        if (arrangerOn)
            applyArrangerDecision(ctx, arranger.evaluateBar(ctx.barIndex));
        resolveSessionBar(ctx, globals, arrangerOn ? &arranger : nullptr, styles_, drummers_);
        plan.bar[static_cast<size_t>(i)] = ctx.session.bar;
        if (i == 0)
        {
            const StyleModel& style = styles_.get(ctx.styleIndex);
            plan.steps        = style.subdivisions;
            plan.sectionIndex = ctx.sectionIndex;
            plan.feel         = SessionDrummer::resolveTempoFeel(ctx, style);
            plan.timekeeper   = SessionDrummer::resolveTimekeeper(ctx, style, drummers_.get(ctx.drummerIndex));
            plan.brushes      = ctx.session.brushes;
            plan.followed     = followTrack(ctx, style, drummers_.get(ctx.drummerIndex), plan.firstBar, plan.bars,
                                            plan.feel == TempoFeel::HalfTime ? 2 : 1);
        }
    }
    return plan;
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
        ev.lengthBeats    = usualLengthBeats(ed.piece);
        candidates.add(ev);
    }

    // Run biomechanical 4-limb solver so LiveLoop user edits obey the exact same
    // stroke-rate, reach, hi-hat exclusivity, lane mute/replacement, and cross-bar limits
    // as live composition. The frozen hits already have their hands: edits are matched
    // against those, exactly as the editor shows them.
    ComposedBar solved{};
    liveLoopLimbSim_.solve(candidates, drummer, safeBpm, solved, prevBoundary, &edits, true);

    LimbSimulator::enforcePerformedPlayability(solved, drummer, safeBpm, prevBoundary);
    return solved;
}

void DrummerEngine::ensureBarComposed(int barIndex, double bpm, bool keepForLoop) noexcept
{
    // Consume the dirty flag before composing so a parameter change arriving
    // concurrently during composition stays pending for the next block.
    const bool dirty = barDirty_.exchange(false, std::memory_order_relaxed);
    if (!dirty && barIndex == composedBarIndex_)
        return;
    heardGeneration_ = heard_.generation();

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
    if (prevBarWasFill_ && sequential && !ctx.session.enabled)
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
    if (keepForLoop)
    {
        liveLoop_.pushRollingBar(currentBar_);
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

DrummerEngine::RestoredRtState DrummerEngine::readRtState() const noexcept
{
    std::lock_guard<std::mutex> lock(stateRestoreMutex_);
    if (pendingRtStateGen_.load(std::memory_order_acquire) != appliedRtStateGen_.load(std::memory_order_acquire))
        return cachedRestoredRtState_;

    RestoredRtState state{};
    state.arranger  = publishedArranger_.snapshot();
    state.userEdits = publishedEdits_.snapshot();
    state.liveLoop  = publishedLiveLoop_.snapshot();
    return state;
}

template <typename Restore>
void DrummerEngine::rewriteHeard(Restore&& restore) noexcept
{
    // Announce, then look whether the audio thread is at it. It does the same the other way round and
    // gives way, so this waits for the rest of one block at most.
    std::lock_guard<std::mutex> lock(heardMutex_);
    rewritingHeard_.store(true);
    while (listening_.load())
        std::this_thread::yield();
    heard_.forget();
    restore();
    dropListened_.store(true); // what the listener has not filed yet belongs to what is gone
    rewritingHeard_.store(false);
    barDirty_ = true;
}

void DrummerEngine::forgetTrack() noexcept
{
    rewriteHeard([] {});
}

ComposedBar DrummerEngine::getDisplayBarSnapshot() const noexcept
{
    return publishedBar_.snapshot();
}

SongArranger DrummerEngine::getArrangerSnapshot() const noexcept
{
    return readRtState().arranger;
}

UserBarEditSet DrummerEngine::getUserEditsSnapshot() const noexcept
{
    return readRtState().userEdits;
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

    // Hosts restore the parameters right after the state, before they play. LV2 hosts leave out those that
    // did not move, and then the next value is a choice again.
    styleValueDue_.store(false, std::memory_order_relaxed);
    drummerValueDue_.store(false, std::memory_order_relaxed);

    const double bpm = std::clamp(hostBpm > 10.0 ? hostBpm : lastKnownBpm_, 30.0, 300.0);
    lastKnownBpm_ = bpm;

    // 1. The track to follow, on the side chain. What it plays belongs to a bar of the song, so
    //    only the host's transport counts.
    listening_.store(true);
    if (!rewritingHeard_.load()) // see rewriteHeard()
    {
        if (dropListened_.exchange(false))
            listener_.reset();
        if (hostPlaying && audioInL != nullptr && getParameter(PARAM_FOLLOW_ENABLED) >= 0.5f)
            listener_.listen(audioInL, audioInR != nullptr ? audioInR : audioInL, numSamples, hostPpqPosition,
                             bpm / (60.0 * sampleRate_), heard_);
        else
            listener_.rest(heard_);
    }
    listening_.store(false);

    // 2. Transport selection: host transport wins when playing; otherwise Preview Play toggle.
    const bool internalPlay = getParameter(PARAM_INTERNAL_PLAY) >= 0.5f;
    const bool isPlaying    = hostPlaying || internalPlay;

    const double beatsPerSample = bpm / (60.0 * sampleRate_);
    const double blockBeats     = static_cast<double>(numSamples) * beatsPerSample;

    // The hands are on the drums before the part they play is composed: a kit that has just
    // finished loading may have changed what is in them.
    {
        const bool brushes = brushesInHand(styleInUse(), drummerInUse());
        if (brushes != brushes_)
        {
            brushes_  = brushes;
            barDirty_ = true;
        }
        sampler_.setBrushes(brushes);
        askForKit();
    }

    // Where a hand stirs during this block, on the clock its circles follow: the song's, or one
    // that just runs on while nothing plays.
    std::array<SwirlSpan, 64> swirls{};
    int    swirlCount = 0;
    double swirlBeat  = idleBeat_;

    if (isPlaying)
    {
        double startPpq = 0.0;   // where the block's first sample is
        bool   jumped   = false; // this block does not carry on from the last one
        if (hostPlaying)
        {
            // Before bar 1 (count-in, or plug-ins running up to a bounce) the position is negative.
            // Nothing plays there: taking it for 0 would strike the first beat in every block and
            // leave the real one without its attack.
            startPpq = hostPpqPosition;
            // Detect host seek/jump so bar re-syncs immediately.
            jumped = !wasPlaying_ || std::abs(startPpq - lastBlockEndPpq_) > 0.25;
            if (jumped)
            {
                composedBarIndex_   = -1;
                hasPrevBarBoundary_ = false;
                prevBarBoundary_.clear();
                hasCurrentIncomingBoundary_ = false;
                currentIncomingBoundary_.clear();
                barDirty_ = true;
            }
            internalPpq_ = std::max(0.0, startPpq + blockBeats);
            idleHostPpq_ = internalPpq_;
        }
        else
        {
            jumped = !wasPlaying_;
            if (jumped)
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

        // The hits from `playFrom` up to `playTo` belong to this block: those whose nearest sample is
        // in it. A start that the host rounded to just behind the beat keeps its downbeat that way,
        // and a loop that ends between two samples does not strike it twice. Otherwise go on from the
        // end of the last block, not from the host's position: rounding, a tempo change or a block
        // the host split makes the two differ, and a hit in between would play twice or never.
        const double endPpq   = startPpq + blockBeats;
        const double playFrom = jumped ? startPpq - 0.5 * beatsPerSample : lastBlockEndPpq_;
        const double playTo   = endPpq - 0.5 * beatsPerSample;
        lastBlockEndPpq_ = std::max(playFrom, playTo);
        browsing_        = false;
        swirlBeat        = startPpq;
        auto sampleAt = [&](double beat) noexcept {
            return static_cast<int>(std::llround(std::clamp((beat - startPpq) / beatsPerSample,
                                                            0.0, static_cast<double>(numSamples - 1))));
        };
        for (auto& off : pendingNoteOffs_)
        {
            if (off.active && off.onBeat && jumped)
            {
                midiOut.addNoteOff(10, off.note, 0);
                off.active = false;
            }
        }
        // Where a note ends in this block, or `latest` if it goes on beyond that.
        auto endOf = [&](const PendingNoteOff& off, int latest) noexcept {
            const int end = !off.onBeat ? off.samplesRemaining : off.beat < endPpq ? sampleAt(off.beat) : numSamples;
            return std::clamp(end, 0, latest);
        };

        const double barLen  = 4.0;
        const double songPos = std::max(0.0, jumped ? playFrom + beatsPerSample : playFrom);
        const int firstBar = static_cast<int>(std::floor(songPos / barLen));
        const int lastBar  = std::max(firstBar, static_cast<int>(std::ceil(playTo / barLen)) - 1); // begins before playTo
        const int noteDurSamples = std::max(32, static_cast<int>(0.05 * sampleRate_));
        const KitKeymap keymap = sampler_.keymap();

        for (int barIdx = firstBar; barIdx <= lastBar; ++barIdx)
        {
            ensureBarComposed(barIdx, bpm);
            const double barStartPpq = static_cast<double>(barIdx) * barLen;
            const Limb   leadHand    = drummers_.get(currentBar_.drummerIndex).leftHanded ? Limb::LeftHand : Limb::RightHand;

            for (int i = 0; i < currentBar_.count; ++i)
            {
                const auto& ev = currentBar_.events[static_cast<size_t>(i)];
                if (ev.muted)
                    continue;
                const double absBeat = barStartPpq + ev.playedBeat;
                const double absEnd  = absBeat + static_cast<double>(ev.lengthBeats);
                const bool   stirs   = isSustained(ev.piece);
                if (stirs && absBeat < endPpq && absEnd > playFrom && swirlCount < static_cast<int>(swirls.size()))
                {
                    swirls[static_cast<size_t>(swirlCount++)] = { absBeat, absEnd, ev.velocity };
                    raise(limbEnergy_[static_cast<size_t>(ev.limb)], ev.velocity);
                }

                // Whoever records the MIDI wants to hear of a swirl that playback started in the middle of.
                const bool begins   = absBeat >= playFrom && absBeat < playTo;
                const bool underWay = stirs && jumped && absBeat < playFrom && absEnd > playFrom;
                if (begins || underWay)
                {
                    const int sampleOffset = sampleAt(absBeat);

                    // Emit MIDI note-on (channel 10). Its note-off follows below, or here if the same
                    // drum sounds again first: whoever plays the MIDI knows the two only by their
                    // pitch, and the end of the first would cut off the second.
                    const uint8_t midiNote = pieceToMidiNote(ev.piece, keymap);
                    const uint8_t midiVel = static_cast<uint8_t>(std::clamp(
                        static_cast<int>(std::lround(ev.velocity * 127.0f)), 1, 127));
                    PendingNoteOff* free = nullptr;
                    for (auto& slot : pendingNoteOffs_)
                    {
                        if (slot.active && slot.note == midiNote)
                        {
                            midiOut.addNoteOff(10, midiNote, endOf(slot, sampleOffset));
                            slot.active = false;
                        }
                        if (!slot.active && free == nullptr)
                            free = &slot;
                    }
                    midiOut.addNoteOn(10, midiNote, midiVel, sampleOffset);

                    if (free != nullptr) // there are more slots than drums
                    {
                        free->active           = true;
                        free->note             = midiNote;
                        free->onBeat           = ev.lengthBeats > 0.0f;
                        free->beat             = std::max(absEnd - kNoteGapBeats, absBeat + 0.5 * ev.lengthBeats);
                        free->samplesRemaining = sampleOffset + noteDurSamples;
                    }

                    // Trigger built-in SFZ / 4x-RR Drum Sampler directly with limb info! A swirl
                    // is no hit: the spans above carry it.
                    if (!stirs)
                        sampler_.triggerHit(ev.piece, ev.velocity, ev.limb, sampleOffset,
                                            static_cast<float>(ev.lengthBeats * 60.0 / bpm), ev.limb != leadHand);

                    // Push 3D Kit strike impulse & limb activity telemetry.
                    raise(pieceEnergy_[static_cast<size_t>(ev.piece)], ev.velocity);
                    if (!ev.overdub)
                        raise(limbEnergy_[static_cast<size_t>(ev.limb)], ev.velocity);
                }
            }
        }

        // Notes that end in this block (keeps DAW MIDI monitor/samplers cleanly closed).
        for (auto& off : pendingNoteOffs_)
        {
            if (!off.active)
                continue;
            if (const int end = endOf(off, numSamples); end < numSamples)
            {
                midiOut.addNoteOff(10, off.note, end);
                off.active = false;
            }
            off.samplesRemaining -= numSamples;
        }

        telBar_.store(firstBar, std::memory_order_relaxed);
        telBeatInBar_.store(std::fmod(songPos, barLen), std::memory_order_relaxed);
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
        // Keep the bar on display fresh when parameters change while stopped, and show the one under
        // the host's playhead once that has moved.
        int bar = std::max(0, composedBarIndex_);
        const double playhead = std::max(0.0, hostPpqPosition);
        if (std::abs(playhead - idleHostPpq_) > 1e-6)
        {
            idleHostPpq_ = playhead;
            browsing_    = true;
            bar = static_cast<int>(std::floor(playhead / 4.0));
            telBar_.store(bar, std::memory_order_relaxed);
            telBeatInBar_.store(std::fmod(playhead, 4.0), std::memory_order_relaxed);
        }
        if (heard_.generation() != heardGeneration_)
            barDirty_ = true; // show what the kick makes of it
        ensureBarComposed(bar, bpm, !browsing_); // LiveLoop holds what was played, not what was looked at
        idleBeat_ += blockBeats;
    }
    wasPlaying_ = isPlaying;

    const auto addSwirl = [&](const HeldSwirl& swirl) noexcept {
        SwirlSpan span{ swirlBeat - 1.0, swirlBeat + blockBeats + 1.0, swirl.level };
        if (swirl.from >= 0)
            span.from = swirlBeat + swirl.from * beatsPerSample;
        if (swirl.to >= 0)
            span.to = swirlBeat + swirl.to * beatsPerSample;
        if (swirlCount < static_cast<int>(swirls.size()))
            swirls[static_cast<size_t>(swirlCount++)] = span;
    };
    for (int i = 0; i < endedSwirlCount_; ++i)
        addSwirl(endedSwirls_[static_cast<size_t>(i)]);
    endedSwirlCount_ = 0;
    if (heldSwirl_.held)
        addSwirl(heldSwirl_);
    heldSwirl_.from = -1;

    // 3. Decay 3D kit piece & limb visual strike telemetry smoothly.
    const float visDecay = std::exp(-static_cast<float>(numSamples) / (0.14f * static_cast<float>(sampleRate_)));
    for (auto& e : pieceEnergy_)
        e.store(e.load(std::memory_order_relaxed) * visDecay, std::memory_order_relaxed);
    for (auto& l : limbEnergy_)
        l.store(l.load(std::memory_order_relaxed) * visDecay, std::memory_order_relaxed);
    float stirring = 0.0f;
    for (int i = 0; i < swirlCount; ++i)
    {
        const auto& span = swirls[static_cast<size_t>(i)];
        if (span.from < swirlBeat + blockBeats && span.to > swirlBeat)
            stirring = std::max(stirring, span.level);
    }
    pieceEnergy_[static_cast<size_t>(DrumPiece::BrushSwirl)].store(stirring, std::memory_order_relaxed);
    const double turns = swirlBeat / swirlTurnBeats(bpm);
    telSwirlTurn_.store(static_cast<float>(turns - std::floor(turns)), std::memory_order_relaxed);

    // 4. Render SFZ / Fallback Sampler into 8 stereo scratch buses -> 8-Bus DrumMixer -> 16 plugin outputs!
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
        const double chunkBeat = swirlBeat + rendered * beatsPerSample;
        const double chunkEnd  = chunkBeat + chunk * beatsPerSample;
        std::array<SwirlSpan, BrushKit::kMaxSpans> heard{};
        int heardCount = 0;
        for (int i = 0; i < swirlCount && heardCount < BrushKit::kMaxSpans; ++i)
            if (swirls[static_cast<size_t>(i)].from < chunkEnd && swirls[static_cast<size_t>(i)].to > chunkBeat)
                heard[static_cast<size_t>(heardCount++)] = swirls[static_cast<size_t>(i)];
        sampler_.setSwirl(heard.data(), heardCount, chunkBeat, beatsPerSample);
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
    telHearsTrack_.store(listener_.hears(), std::memory_order_relaxed);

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
    s.hearsTrack       = telHearsTrack_.load(std::memory_order_relaxed);
    s.swirlTurn        = telSwirlTurn_.load(std::memory_order_relaxed);
    s.styleIndex       = styleInUse();
    s.drummerIndex     = drummerInUse();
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
    const auto state  = readRtState();
    const auto& ll    = state.liveLoop;
    const auto& edits = state.userEdits;
    if (!ll.isActive() || ll.capturedBars() <= 0)
        return {}; // No captured/active LiveLoop: decline rather than export a different performance.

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
    return MidiFileWriter::exportArrangement(arrCopy, composer_, styles_, drummers_,
                                             feelEngine_, buildBaseContext(bpm), sampler_.keymap());
}

std::vector<ComposedBar> DrummerEngine::composeBars(int firstBar, int bars, const CompositionContext& globals,
                                                    const UserBarEditSet* edits) const
{
    const auto arranger   = getArrangerSnapshot();
    const bool arrangerOn = getParameter(PARAM_ARRANGER_ENABLED) >= 0.5f && arranger.partCount() > 0;
    return MidiFileWriter::composeBars(arrangerOn ? &arranger : nullptr, firstBar, bars, composer_, styles_,
                                       drummers_, feelEngine_, globals, edits);
}

std::vector<ComposedBar> DrummerEngine::composeRegion(const SessionRegionPlan& plan) const
{
    const auto edits = getUserEditsSnapshot();
    return composeBars(plan.firstBar, plan.bars, buildBaseContext(telBpm_.load(std::memory_order_relaxed)),
                       edits.count > 0 ? &edits : nullptr);
}

std::vector<uint8_t> DrummerEngine::exportRegionMidi(int barIndex) const
{
    return MidiFileWriter::buildSmfFromBars(composeRegion(getSessionRegionPlan(barIndex)),
                                            std::clamp(telBpm_.load(std::memory_order_relaxed), 30.0, 300.0),
                                            sampler_.keymap(), "GrooveMind Region");
}

ComposedBar DrummerEngine::previewPattern(int barIndex, uint32_t paramIndex, int choice) const
{
    CompositionContext globals = buildBaseContext(telBpm_.load(std::memory_order_relaxed));
    globals.session.enabled   = true;
    globals.session.autoFills = false;
    switch (paramIndex)
    {
        case PARAM_KICK_SNARE_PATTERN:
            globals.session.kickSnarePattern = choice;
            globals.session.manualPattern    = false;
            break;
        case PARAM_TIMEKEEPER_PATTERN: globals.session.timekeeperPattern = choice; break;
        case PARAM_PERCUSSION:         globals.session.percussion = static_cast<PercussionPattern>(choice); break;
        default: break;
    }
    return composeBars(std::max(0, barIndex), 1, globals, nullptr).front();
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

std::string stepMaskToHex(uint64_t mask)
{
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(mask));
    return buf;
}

bool readStepMask(const JsonValue& obj, std::string_view key, uint64_t& out)
{
    if (!obj.has(key) || !obj.get(key).isString())
        return false;
    const std::string hex = obj.get(key).asString();
    if (hex.size() != 16)
        return false;
    uint64_t mask = 0;
    for (const char c : hex)
    {
        const int digit = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
        if (digit < 0)
            return false;
        mask = (mask << 4) | static_cast<uint64_t>(digit);
    }
    out = mask;
    return true;
}

// The onsets of a bar in playing order, tick and level with two hex digits each.
std::string heardBarToHex(const HeardBar& bar)
{
    std::string hex;
    char buf[5];
    for (size_t t = 0; t < bar.level.size(); ++t)
    {
        if (bar.level[t] == 0)
            continue;
        std::snprintf(buf, sizeof(buf), "%02x%02x", static_cast<unsigned>(t), static_cast<unsigned>(bar.level[t]));
        hex += buf;
    }
    return hex;
}

bool readHeardBar(const std::string& hex, HeardBar& out)
{
    if (hex.size() % 4 != 0 || hex.size() > 4 * out.level.size())
        return false;
    auto byteAt = [&hex](size_t at) noexcept {
        int value = 0;
        for (size_t i = at; i < at + 2; ++i)
        {
            const char c     = hex[i];
            const int  digit = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
            if (digit < 0)
                return -1;
            value = value * 16 + digit;
        }
        return value;
    };
    int before = -1;
    for (size_t at = 0; at < hex.size(); at += 4)
    {
        const int tick = byteAt(at), level = byteAt(at + 2);
        if (tick <= before || tick >= HeardBar::kTicks || level < 1)
            return false;
        out.level[static_cast<size_t>(tick)] = static_cast<uint8_t>(level);
        before = tick;
    }
    return true;
}
} // namespace

std::string DrummerEngine::serializeWorkstationStateJson() const
{
    // Includes a restore not yet consumed by processBlock(), so immediate getState() after
    // setState() is byte-for-byte deterministic without waiting for an audio block.
    const auto state  = readRtState();
    const auto& arr   = state.arranger;
    const auto& edits = state.userEdits;
    const auto& ll    = state.liveLoop;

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
    // What lies under them, to tell a host that restores the parameters from someone who chooses.
    if (!styleOvId.empty())
        oss << ",\"style_param\":" << static_cast<int>(getParameter(PARAM_STYLE) + 0.5f);
    if (!drumOvId.empty())
        oss << ",\"drummer_param\":" << static_cast<int>(getParameter(PARAM_DRUMMER) + 0.5f);
    oss << ",\"layers\":{\"groove\":" << (enableGrooveLayer_.load(std::memory_order_relaxed) ? "true" : "false")
        << ",\"accent\":" << (enableAccentLayer_.load(std::memory_order_relaxed) ? "true" : "false")
        << ",\"fill\":"   << (enableFillLayer_.load(std::memory_order_relaxed)   ? "true" : "false") << "}";

    // Humanize was not a parameter once. It stays in here, so that projects from before it was one keep
    // theirs, and earlier builds read new ones.
    oss << ",\"feel\":{\"timing_var\":" << getParameter(PARAM_HUMANIZE)
        << ",\"power_var\":" << powerVariation_.load(std::memory_order_relaxed)
        << ",\"pocket_ms\":[";
    for (int f = 0; f < kNumDrumFamilies; ++f)
    {
        if (f > 0) oss << ',';
        oss << pocketTrimMs_[static_cast<size_t>(f)].load(std::memory_order_relaxed);
    }
    oss << "]}";

    // Session player: the seeds make a take repeatable; step masks do not fit a JSON number.
    const ManualPattern manual = manualPattern();
    oss << ",\"session\":{\"groove_seed\":" << (variationSeed_.load(std::memory_order_relaxed) & 0x7FFFFFFFu)
        << ",\"fill_seed\":" << (fillSeed_.load(std::memory_order_relaxed) & 0x7FFFFFFFu)
        << ",\"manual_bars\":" << manual.bars
        << ",\"manual_kick\":\"" << stepMaskToHex(manual.kick)
        << "\",\"manual_snare\":\"" << stepMaskToHex(manual.snare) << "\"}";

    // The followed track, so that nobody has to play the song again to get the same part.
    bool firstHeard = true;
    for (int b = 0; b < HeardTrack::kMaxBars; ++b)
    {
        if (!heard_.heard(b))
            continue;
        oss << (firstHeard ? ",\"heard\":[" : ",") << "{\"bar\":" << b << ",\"on\":\"" << heardBarToHex(heard_.bar(b)) << "\"}";
        firstHeard = false;
    }
    if (!firstHeard)
        oss << ']';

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
            << ",\"tfb\":" << std::max(1, p.transitionFillBeats) // 0.2.0 knows no automatic length
            << (p.transitionFillBeats == 0 ? ",\"tfa\":true" : "")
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
                << ",\"ln\":" << ev.lengthBeats
                << ",\"m\":"  << (ev.muted ? "true" : "false")
                << (ev.overdub  ? ",\"od\":true" : "")
                << (ev.anchor   ? ",\"an\":true" : "") // what the hands and feet may do with it when it is
                << (ev.keepHand ? ",\"kh\":true" : "") // played again
                << (ev.asPlayed ? ",\"ap\":true" : "") << '}';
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
    // Targets that 0.2.0 does not know go into a list of their own, which it passes over: it can still
    // open the project then.
    auto writeCcs = [&](int from, int to) {
        bool first = true;
        for (int cc = 0; cc < 128; ++cc)
        {
            const int tgt = static_cast<int>(midiMap_.targetForCc(static_cast<uint8_t>(cc)));
            if (tgt < from || tgt >= to)
                continue;
            oss << (first ? "" : ",") << "{\"cc\":" << cc << ",\"t\":" << tgt << "}";
            first = false;
        }
    };
    oss << ",\"midi_map\":[";
    writeCcs(0, kNumFirstMidiTargets);
    oss << "],\"midi_map_more\":[";
    writeCcs(kNumFirstMidiTargets, kNumMidiTargets);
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
    int tmpStyleParam = -1, tmpDrumParam = -1; // not noted in older projects
    if (root.has("style_param") && !readStrictInt(root, "style_param", 0, kNumStyles - 1, tmpStyleParam))
        return false;
    if (root.has("drummer_param") && !readStrictInt(root, "drummer_param", 0, kNumDrummers - 1, tmpDrumParam))
        return false;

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

    // Session player. 0.2.0 had none: its projects begin with the first take.
    int tmpGrooveSeed = 1, tmpFillSeed = 1;
    ManualPattern tmpManual{};
    if (root.has("session"))
    {
        if (!root.get("session").isObject()) return false;
        const auto& so = root.get("session");
        if (!readStrictInt(so, "groove_seed", 0, 0x7FFFFFFF, tmpGrooveSeed)
            || !readStrictInt(so, "fill_seed",   0, 0x7FFFFFFF, tmpFillSeed)
            || !readStrictInt(so, "manual_bars", 1, ManualPattern::kMaxBars, tmpManual.bars)
            || !readStepMask(so, "manual_kick",  tmpManual.kick)
            || !readStepMask(so, "manual_snare", tmpManual.snare))
            return false;
    }

    // Followed track
    std::vector<std::pair<int, HeardBar>> tmpHeard;
    if (root.has("heard"))
    {
        if (!root.get("heard").isArray()) return false;
        for (const auto& item : root.get("heard").asArray())
        {
            int      bar = 0;
            HeardBar heard{};
            if (!item.isObject()
                || !readStrictInt(item, "bar", tmpHeard.empty() ? 0 : tmpHeard.back().first + 1, HeardTrack::kMaxBars - 1, bar)
                || !item.has("on") || !item.get("on").isString()
                || !readHeardBar(item.get("on").asString(), heard))
                return false;
            tmpHeard.emplace_back(bar, heard);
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
            bool autoLength = false;
            if (pa[i].has("tfa") && !readStrictBool(pa[i], "tfa", autoLength)) return false;
            if (autoLength)
                p.transitionFillBeats = 0;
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
                    || !readStrictBool(ej, "m", ev.muted)
                    || (ej.has("ln") && !readStrictFloat(ej, "ln", 0.0f, 16.0f, ev.lengthBeats))
                    || (ej.has("od") && !readStrictBool(ej, "od", ev.overdub))
                    || (ej.has("an") && !readStrictBool(ej, "an", ev.anchor))
                    || (ej.has("kh") && !readStrictBool(ej, "kh", ev.keepHand))
                    || (ej.has("ap") && !readStrictBool(ej, "ap", ev.asPlayed)))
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
    if (!root.has("midi_map")) return false;
    for (const char* list : { "midi_map", "midi_map_more" })
    {
        if (!root.has(list)) continue;
        if (!root.get(list).isArray()) return false;
        const auto& ma = root.get(list).asArray();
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
    if (tmpStyleParam >= 0)
        params_[PARAM_STYLE].store(static_cast<float>(tmpStyleParam), std::memory_order_relaxed);
    if (tmpDrumParam >= 0)
        params_[PARAM_DRUMMER].store(static_cast<float>(tmpDrumParam), std::memory_order_relaxed);
    styleValueDue_.store(tmpStyleOv >= 0 && tmpStyleParam < 0, std::memory_order_relaxed);
    drummerValueDue_.store(tmpDrumOv >= 0 && tmpDrumParam < 0, std::memory_order_relaxed);
    enableGrooveLayer_.store(tmpGroove, std::memory_order_relaxed);
    enableAccentLayer_.store(tmpAccent, std::memory_order_relaxed);
    enableFillLayer_.store(tmpFill, std::memory_order_relaxed);
    params_[PARAM_HUMANIZE].store(normalizeParamValue(PARAM_HUMANIZE, tmpTimingVar), std::memory_order_relaxed);
    powerVariation_.store(tmpPowerVar, std::memory_order_relaxed);
    for (int f = 0; f < kNumDrumFamilies; ++f)
        pocketTrimMs_[static_cast<size_t>(f)].store(tmpPocket[static_cast<size_t>(f)], std::memory_order_relaxed);
    variationSeed_.store(static_cast<uint32_t>(tmpGrooveSeed), std::memory_order_relaxed);
    fillSeed_.store(static_cast<uint32_t>(tmpFillSeed), std::memory_order_relaxed);
    manualKick_.store(tmpManual.kick, std::memory_order_relaxed);
    manualSnare_.store(tmpManual.snare, std::memory_order_relaxed);
    setManualBars(tmpManual.bars);
    rewriteHeard([&] {
        for (const auto& [bar, heard] : tmpHeard)
            heard_.store(bar, heard);
    });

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
