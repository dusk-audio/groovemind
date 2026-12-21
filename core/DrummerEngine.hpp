// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// DrummerEngine.hpp — Unified, framework-free, RT-safe GrooveMind core engine
// coordinating procedural Style/Drummer composition, 4-limb simulation,
// FeelEngine, SongArranger + LiveLoop, Limb Bar Editor, Follow Mode,
// MIDI Controller Mapping, dusk-fizz SFZ Drum Sampler, and 8-Bus DrumMixer.

#pragma once

#include "AudioAnalyzer.hpp"
#include "DrumMixer.hpp"
#include "DrummerModel.hpp"
#include "DrumTypes.hpp"
#include "ExpansionManager.hpp"
#include "FeelEngine.hpp"
#include "GrooveComposer.hpp"
#include "GrooveExtractor.hpp"
#include "GrooveMindParams.hpp"
#include "MidiControllerMap.hpp"
#include "MidiEventBuffer.hpp"
#include "MidiFileWriter.hpp"
#include "SfzDrumSampler.hpp"
#include "SongArranger.hpp"
#include "StyleModel.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace groovemind
{

// Lock-free Single-Producer Single-Consumer ring queue for UI -> RT commands.
template <typename T, size_t Capacity>
class SpscRingQueue
{
public:
    bool push(const T& item) noexcept
    {
        const size_t w = write_.load(std::memory_order_relaxed);
        const size_t next = (w + 1) % Capacity;
        if (next == read_.load(std::memory_order_acquire))
            return false;
        buf_[w] = item;
        write_.store(next, std::memory_order_release);
        return true;
    }

    bool pop(T& out) noexcept
    {
        const size_t r = read_.load(std::memory_order_relaxed);
        if (r == write_.load(std::memory_order_acquire))
            return false;
        out = buf_[r];
        read_.store((r + 1) % Capacity, std::memory_order_release);
        return true;
    }

    void clear() noexcept
    {
        read_.store(write_.load(std::memory_order_acquire), std::memory_order_release);
    }

private:
    std::array<T, Capacity> buf_{};
    std::atomic<size_t>     read_{ 0 };
    std::atomic<size_t>     write_{ 0 };
};

// Wait-free RT-writer / lock-free-handoff TripleBuffer for C++17 data-race-free
// RT -> UI snapshots. The RT writer exclusively owns writeIdx_, swaps with
// middle_ in a single atomic exchange (never blocks, zero allocations), and
// non-RT readers swap readIdx_ with middle_ so writer and reader never touch
// the same slot concurrently.
template <typename T>
class TripleBuffer
{
public:
    void publish(const T& value) noexcept
    {
        slots_[static_cast<size_t>(writeIdx_)] = value;
        const uint8_t prev = middle_.exchange(
            static_cast<uint8_t>(static_cast<uint8_t>(writeIdx_) | kDirtyBit),
            std::memory_order_acq_rel);
        writeIdx_ = static_cast<int>(prev & kIndexMask);
    }

    T snapshot() const noexcept
    {
        while (readerLock_.test_and_set(std::memory_order_acquire)) {}
        if ((middle_.load(std::memory_order_relaxed) & kDirtyBit) != 0u)
        {
            const uint8_t prev = middle_.exchange(
                static_cast<uint8_t>(readIdx_),
                std::memory_order_acq_rel);
            readIdx_ = static_cast<int>(prev & kIndexMask);
        }
        T copy = slots_[static_cast<size_t>(readIdx_)];
        readerLock_.clear(std::memory_order_release);
        return copy;
    }

private:
    static constexpr uint8_t kIndexMask = 0x03u;
    static constexpr uint8_t kDirtyBit  = 0x04u;

    std::array<T, 3>             slots_{};
    int                          writeIdx_ = 0;
    mutable std::atomic<uint8_t> middle_{ 1u };
    mutable int                  readIdx_  = 2;
    mutable std::atomic_flag     readerLock_ = ATOMIC_FLAG_INIT;
};

enum class EngineCommandKind : uint8_t
{
    AuditionPiece = 0,
    UpsertLimbEdit,
    RemoveLimbEdit,
    ClearLimbEdits,
    CaptureLiveLoop,
    RerollLiveLoop,
    SetLiveLoopLength,
    AddArrangerPart,
    UpdateArrangerPart,
    RemoveArrangerPart,
    MoveArrangerPart,
    ResetArranger,
    SetPocketTrim,
    SetLayerFlags,
    SetFeelVariations,
    SetExpansionStyleIndex,
    SetExpansionDrummerIndex
};

struct EngineCommand
{
    EngineCommandKind kind = EngineCommandKind::AuditionPiece;
    int               a    = 0;
    int               b    = 0;
    float             f0   = 0.0f;
    float             f1   = 0.0f;
    float             f2   = 0.0f;
    UserLimbEdit      limbEdit{};
    SongPart          songPart{};
    // Workstation-state generation at submission time so commands queued before
    // a project restore are discarded instead of being applied on top of it.
    uint64_t          workstationGen = 0;
};

struct EngineTelemetrySnapshot
{
    bool   playing          = false;
    double bpm              = 120.0;
    int    currentBar       = 0;
    double beatInBar        = 0.0;
    bool   inFill           = false;
    bool   arrangerEnabled  = false;
    int    activePartIndex  = 0;
    int    barInPart        = 0;
    int    partTotalBars    = 4;
    bool   liveLoopActive   = false;
    int    liveLoopBars     = 2;
    bool   followActive     = false;
    float  followEnergy     = 0.0f;
    int    styleIndex       = 0;
    int    drummerIndex     = 0;
    int    sectionIndex     = 1;
    int    droppedConflicts = 0;
    int    reassignedLimbs  = 0;
    bool   gmdStatsLoaded   = false;

    std::array<float, kNumDrumPieces> pieceEnergy{};
    std::array<float, kNumLimbs>      limbEnergy{};
    std::array<MixerBusMeters, kNumMixerBuses> mixerMeters{};
};

class DrummerEngine
{
public:
    DrummerEngine();
    ~DrummerEngine() = default;

    DrummerEngine(const DrummerEngine&) = delete;
    DrummerEngine& operator=(const DrummerEngine&) = delete;

    // Non-RT lifecycle.
    void prepare(double sampleRate, int maxBlockSize);
    void reset() noexcept;

    // Non-RT optional resources & expansions.
    bool loadFeelStats(const std::filesystem::path& timingStatsPath);
    int  scanExpansions(const std::filesystem::path& expansionsDir);
    void refreshSfzKits();

    // Parameters (lock-free, RT-safe).
    void  setParameter(uint32_t index, float value) noexcept;
    float getParameter(uint32_t index) const noexcept;
    void  triggerManualFill() noexcept;

    // Lock-free UI -> RT command submission.
    bool postCommand(const EngineCommand& cmd) noexcept
    {
        EngineCommand stamped = cmd;
        stamped.workstationGen = pendingRtStateGen_.load(std::memory_order_acquire);
        return cmdQueue_.push(stamped);
    }

    // Direct RT-safe MIDI input handlers (called from DAF run()).
    void handleIncomingMidiNote(uint8_t note, uint8_t velocity, int delaySamples) noexcept;
    void handleIncomingMidiCc(uint8_t cc, uint8_t value) noexcept;

    // Main RT audio + MIDI processing entry point (ZERO allocations, ZERO locks, ZERO I/O).
    // `audioInL/R` may be nullptr; `outL/outR[0..7]` are the 8 stereo output buses.
    void processBlock(const float* audioInL,
                      const float* audioInR,
                      float* const outL[kNumMixerBuses],
                      float* const outR[kNumMixerBuses],
                      int numSamples,
                      MidiEventBuffer& midiOut,
                      bool hostPlaying,
                      double hostBpm,
                      double hostPpqPosition) noexcept;

    // Snapshots & subsystem accessors for UI and tests (never called on the audio thread).
    // Arranger and edits follow a restored project at once, even before audio adopts it.
    EngineTelemetrySnapshot getTelemetry() const noexcept;
    ComposedBar             getDisplayBarSnapshot() const noexcept;
    SongArranger            getArrangerSnapshot() const noexcept;
    UserBarEditSet          getUserEditsSnapshot() const noexcept;

    // Non-RT MIDI export helpers (Current Bar, LiveLoop, or Full Arrangement).
    std::vector<uint8_t> exportCurrentBarMidi() const;
    std::vector<uint8_t> exportLiveLoopMidi() const;
    std::vector<uint8_t> exportArrangementMidi() const;

    // Versioned non-RT workstation state persistence (Arranger parts, Limb Edits,
    // captured LiveLoop, Mixer channels & delay, MIDI CC map, Feel & Layer flags,
    // and expansion Style/Drummer selections). Validates completely into temporaries
    // before committing atomically (lifecycle- & RT-safe).
    std::string serializeWorkstationStateJson() const;
    bool        applyWorkstationStateJson(const std::string& jsonText);

    // Direct access to thread-safe / non-RT subsystems.
    StyleLibrary&       styles() noexcept       { return styles_; }
    const StyleLibrary& styles() const noexcept { return styles_; }
    DrummerLibrary&       drummers() noexcept       { return drummers_; }
    const DrummerLibrary& drummers() const noexcept { return drummers_; }
    SfzDrumSampler&       sampler() noexcept        { return sampler_; }
    const SfzDrumSampler& sampler() const noexcept  { return sampler_; }
    DrumMixer&            mixer() noexcept          { return mixer_; }
    const DrumMixer&      mixer() const noexcept    { return mixer_; }
    MidiControllerMap&       midiMap() noexcept       { return midiMap_; }
    const MidiControllerMap& midiMap() const noexcept { return midiMap_; }
    ExpansionManager&        expansions() noexcept       { return expansions_; }
    const ExpansionManager&  expansions() const noexcept { return expansions_; }

    // Layer & feel accessors for UI sync.
    bool  grooveLayerEnabled() const noexcept { return enableGrooveLayer_.load(std::memory_order_relaxed); }
    bool  accentLayerEnabled() const noexcept { return enableAccentLayer_.load(std::memory_order_relaxed); }
    bool  fillLayerEnabled() const noexcept   { return enableFillLayer_.load(std::memory_order_relaxed); }
    float timingVariation() const noexcept    { return timingVariation_.load(std::memory_order_relaxed); }
    float powerVariation() const noexcept     { return powerVariation_.load(std::memory_order_relaxed); }
    float pocketTrimMs(DrumFamily fam) const noexcept
    {
        return pocketTrimMs_[static_cast<size_t>(fam)].load(std::memory_order_relaxed);
    }

private:
    void drainCommands() noexcept;
    void applyMidiCcAction(const MidiCcAction& action) noexcept;
    CompositionContext buildContextForBar(int barIndex, double bpm, ArrangerBarDecision& outArrDec) const noexcept;
    CompositionContext buildExportBaseContext(double bpm) const noexcept;
    ComposedBar applyUserEditsToLiveLoopBar(const ComposedBar& baseBar,
                                            const UserBarEditSet& edits,
                                            double bpm,
                                            const LimbBoundaryState* prevBoundary = nullptr) const noexcept;
    void ensureBarComposed(int barIndex, double bpm) noexcept;
    void publishDisplayBar(const ComposedBar& bar) noexcept;
    void publishArrangerSnapshot() noexcept;
    void publishUserEditsSnapshot() noexcept;
    void publishLiveLoopSnapshot() noexcept;

    double sampleRate_   = 48000.0;
    int    maxBlockSize_ = 1024;

    std::array<std::atomic<float>, PARAM_COUNT> params_{};
    std::atomic<int>   activeStyleOverride_{ -1 };   // >=0 selects expansion style beyond 0..11
    std::atomic<int>   activeDrummerOverride_{ -1 }; // >=0 selects expansion drummer beyond 0..5

    std::atomic<bool>  enableGrooveLayer_{ true };
    std::atomic<bool>  enableAccentLayer_{ true };
    std::atomic<bool>  enableFillLayer_{ true };
    std::atomic<float> timingVariation_{ 0.50f };
    std::atomic<float> powerVariation_{ 0.50f };
    std::array<std::atomic<float>, kNumDrumFamilies> pocketTrimMs_{};

    // Core procedural & audio subsystems.
    StyleLibrary         styles_;
    DrummerLibrary       drummers_;
    FeelEngine           feelEngine_;
    GrooveComposer       composer_;
    SongArranger         arranger_;
    LiveLoopBuffer       liveLoop_;
    UserBarEditSet       userEdits_;
    SfzDrumSampler       sampler_;
    DrumMixer            mixer_;
    MidiControllerMap    midiMap_;
    ExpansionManager     expansions_;
    AudioAnalyzer        audioAnalyzer_;
    FollowModeController followController_;

    // Pre-allocated audio scratch buffers for sampler -> mixer routing (zero alloc in processBlock).
    std::array<std::vector<float>, kNumMixerBuses> scratchBusL_;
    std::array<std::vector<float>, kNumMixerBuses> scratchBusR_;

    // RT playback & bar composition state.
    bool     wasPlaying_           = false;
    double   internalPpq_          = 0.0;
    double   lastBlockEndPpq_      = -1.0;
    double   lastKnownBpm_         = 120.0;
    int      composedBarIndex_     = -1;
    std::atomic<bool> barDirty_{ true };
    std::atomic<uint32_t> variationSeed_{ 1u };
    std::atomic<bool> manualFillPending_{ false };
    int      lastBarTriggeredFill_ = -100;
    bool     prevBarWasFill_       = false;
    int      barsSinceAutoFill_    = 0;
    ComposedBar currentBar_{};
    ArrangerBarDecision currentArrDec_{};
    LimbSimulationStats lastLimbStats_{};
    LimbBoundaryState   prevBarBoundary_{};
    bool                hasPrevBarBoundary_ = false;
    LimbBoundaryState   currentIncomingBoundary_{};
    bool                hasCurrentIncomingBoundary_ = false;
    LimbSimulator       liveLoopLimbSim_{};

    // Pending MIDI note-offs (fixed capacity, RT-safe).
    struct PendingNoteOff
    {
        bool    active = false;
        uint8_t note   = 36;
        int     samplesRemaining = 0;
    };
    static constexpr int kMaxPendingNoteOffs = 64;
    std::array<PendingNoteOff, kMaxPendingNoteOffs> pendingNoteOffs_{};

    // UI -> RT lock-free command queue.
    SpscRingQueue<EngineCommand, 128> cmdQueue_;

    // Wait-free RT-writer TripleBuffers for C++17 data-race-free UI snapshots.
    TripleBuffer<ComposedBar>    publishedBar_{};
    TripleBuffer<SongArranger>   publishedArranger_{};
    TripleBuffer<UserBarEditSet> publishedEdits_{};
    TripleBuffer<LiveLoopBuffer> publishedLiveLoop_{};

    // Non-RT -> RT atomic state handoff for project reload (validate-then-commit,
    // wait-free pickup on audio thread, immediate deterministic readback via getState).
    struct RestoredRtState
    {
        uint64_t       gen = 0; // generation carried with this snapshot
        SongArranger   arranger{};
        UserBarEditSet userEdits{};
        LiveLoopBuffer liveLoop{};
    };
    TripleBuffer<RestoredRtState> inboundRtState_{};
    std::atomic<uint64_t>         pendingRtStateGen_{ 0 };
    std::atomic<uint64_t>         appliedRtStateGen_{ 0 };
    mutable std::mutex            stateRestoreMutex_;
    RestoredRtState               cachedRestoredRtState_{};

    // Non-RT: the arranger, edits and LiveLoop of the current project, read together.
    // While a restore waits for processBlock() the published snapshots still belong to the
    // previous project, so the cached restore is returned instead.
    RestoredRtState readRtState() const noexcept;

    // Relaxed atomic telemetry for 3D Kit & UI status bar.
    std::atomic<bool>   telPlaying_{ false };
    std::atomic<double> telBpm_{ 120.0 };
    std::atomic<int>    telBar_{ 0 };
    std::atomic<double> telBeatInBar_{ 0.0 };
    std::atomic<bool>   telInFill_{ false };
    std::atomic<int>    telPartIndex_{ 0 };
    std::atomic<int>    telBarInPart_{ 0 };
    std::atomic<int>    telPartTotalBars_{ 4 };
    std::atomic<bool>   telLiveLoopActive_{ false };
    std::atomic<int>    telLiveLoopBars_{ 2 };
    std::atomic<bool>   telFollowActive_{ false };
    std::atomic<float>  telFollowEnergy_{ 0.0f };
    std::atomic<int>    telDroppedConflicts_{ 0 };
    std::atomic<int>    telReassignedLimbs_{ 0 };

    std::array<std::atomic<float>, kNumDrumPieces> pieceEnergy_{};
    std::array<std::atomic<float>, kNumLimbs>      limbEnergy_{};
};

} // namespace groovemind
