// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// SfzDrumSampler.hpp — Multi-output SFZ drum sample player powered by Dusk
// Studio's dusk-fizz (sfizz::static) engine, with:
//   • Full SFZ v1/v2 multi-velocity layers, round robins (seq_length/lorand),
//     choke groups (group/off_by), curves, and WAV/FLAC/OGG/AIFF decoding.
//   • Automatic multi-output bus routing preprocessor for single-output drum
//     SFZ kits (including SM Drums) alongside native output=0..7 SFZ kits.
//   • Dynamic layer selection & compensating scaling (anti-machine-gun).
//   • Drum-type-aware sound accumulation (cymbal wash, shell re-strike damping,
//     kick sub ducking, hi-hat choke smoothing, studio room ambience).
//   • Glitch-free background kit loading + atomic pointer swap.
//   • Built-in multi-velocity 4x round-robin acoustic synth fallback kit.
//   • Sweeps and swirls from the built-in brushes under every kit: no sampled kit can have a
//     swirl that fits the song's tempo.

#pragma once

#include "BrushKit.hpp"
#include "DrumTypes.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
struct sfizz_synth_t;
#endif

namespace groovemind
{

struct SfzSamplerTelemetry
{
    bool        sfzLoaded          = false;
    bool        loadingInProgress  = false;
    bool        duskFizzAvailable  = false;
    int         regionCount        = 0;
    int         activeVoices       = 0;
    int         lastRoundRobin     = 0;
    float       lastDynamicScale   = 1.0f;
    float       cymbalWashLevel    = 0.0f;
    KitKeymap   activeKeymap       = KitKeymap::GM;
    bool        autoRoutedMultiOut = false;
    bool        brushKit           = false; // the loaded kit was recorded with brushes
    int         stockKit           = -1;    // which of GrooveMind's own kits plays, if it is one
    std::string kitName;
    std::string kitPath;
    std::string lastError;
    uint32_t    failedLoads        = 0;     // so far: the same error may come twice
};

struct SfzPreprocessResult
{
    bool        alreadyMultiOut = false;
    bool        hasRoomBus      = false;
    bool        hasRoundRobins  = false;
    bool        limitExceeded   = false;
    KitKeymap   detectedKeymap  = KitKeymap::GM;
    std::string routedSfzText;
    std::string errorMessage;
};

class SfzDrumSampler
{
public:
    static constexpr int kMaxSynthVoices = 48;

    SfzDrumSampler();
    ~SfzDrumSampler();

    SfzDrumSampler(const SfzDrumSampler&) = delete;
    SfzDrumSampler& operator=(const SfzDrumSampler&) = delete;

    // Non-RT setup: size all buffers and configure dusk-fizz sample rate / block size.
    void prepare(double sampleRate, int maxBlockSize);
    // RT-safe: clear all voice states, accumulation filters, and delay lines.
    void reset() noexcept;

    // Load an SFZ kit synchronously (useful for tests/CLI) or asynchronously on a
    // background worker thread (glitch-free live swapping from UI). Either replaces an
    // async load that is still under way. The playing kit and its keymap stay as they are
    // until the new kit is ready to take over, and for good if it fails to load.
    bool loadSfzFileSync(const std::filesystem::path& sfzPath,
                         KitKeymap keymapOverride = KitKeymap::Count,
                         std::string* errorOut = nullptr);
    void loadSfzFileAsync(const std::filesystem::path& sfzPath,
                          KitKeymap keymapOverride = KitKeymap::Count);
    void unloadSfzKit();

    // GrooveMind's own kits, by StockKit: where their SFZ files are, empty where one is not
    // installed. One of them plays whenever no other SFZ kit is loaded. They load without anybody
    // choosing the file, so they may only include others from `packDir`. Non-RT.
    void setStockKits(std::vector<std::filesystem::path> sfzPaths, const std::filesystem::path& packDir);
    // RT-safe: which one. The loader thread gets it; the kit before it plays on until it is there.
    void selectStockKit(int kit) noexcept                { wantedStock_.store(kit, std::memory_order_relaxed); }
    // Whether the kit that was asked for plays, or cannot. Waits for it that long. Non-RT.
    bool waitForKit(std::chrono::milliseconds patience);
    // Whether an SFZ kit other than GrooveMind's own is in use.
    bool hasOwnKit() const noexcept                      { return ownKit_.load(std::memory_order_relaxed); }

    // Restore a project's kit path (empty = built-in kit) and keymap override (Count =
    // auto-detect), in any order. The kit is loaded like above, except that a project goes
    // on naming its own kit when that cannot be loaded (its drive may be offline), where a
    // switch that failed leaves the kit named before it. The built-in kit adopts an
    // override at once.
    void restoreKitPath(const std::filesystem::path& sfzPath);
    void restoreKeymapOverride(KitKeymap keymapOverride);

    // Parameters (lock-free, RT-safe).
    void  setDynamicScalingAmount(float amount) noexcept { dynamicScalingAmt_.store(std::clamp(amount, 0.0f, 1.0f), std::memory_order_relaxed); }
    float dynamicScalingAmount() const noexcept          { return dynamicScalingAmt_.load(std::memory_order_relaxed); }
    void  setAccumulationAmount(float amount) noexcept   { accumulationAmt_.store(std::clamp(amount, 0.0f, 1.0f), std::memory_order_relaxed); }
    float accumulationAmount() const noexcept            { return accumulationAmt_.load(std::memory_order_relaxed); }
    KitKeymap keymap() const noexcept                    { return static_cast<KitKeymap>(activeKeymap_.load(std::memory_order_relaxed)); }
    void  setSynthKitTone(int kitStyleIndex) noexcept    { synthKitStyle_.store(std::clamp(kitStyleIndex, 0, 3), std::memory_order_relaxed); }

    // Whether the drummer holds brushes: the built-in acoustic kit is then played with them.
    // Audio thread.
    void setBrushes(bool brushes) noexcept               { brushes_ = brushes; }
    // Whether the kit in use, built-in or loaded, is a brush kit.
    bool isBrushKit() const noexcept;

    // RT-safe: trigger a drum hit at sample offset `delaySamples` within the upcoming block.
    // A sweep takes `lengthSec`. `offHand` is the hand that does not lead.
    void triggerHit(DrumPiece piece,
                    float velocity,
                    Limb limb,
                    int delaySamples,
                    float lengthSec = 0.0f,
                    bool offHand = false) noexcept;

    // RT-safe: where a hand stirs, for the renderBlock() that follows. It starts at `beat` on the
    // song's clock and moves on by `beatsPerSample`.
    void setSwirl(const SwirlSpan* spans, int count, double beat, double beatsPerSample) noexcept;

    // RT-safe: trigger from an external MIDI note number.
    void triggerMidiNote(int midiNote, float velocity, int delaySamples) noexcept;

    // RT-safe: render `numFrames` into 8 stereo bus buffers (`busOut[bus][0/1][frame]`).
    // `busL[0..7]` and `busR[0..7]` must each point to at least `numFrames` floats.
    void renderBlock(float* const busL[kNumMixerBuses],
                     float* const busR[kNumMixerBuses],
                     int numFrames) noexcept;

    // Non-RT telemetry snapshot for UI and tests.
    SfzSamplerTelemetry getTelemetry() const;
    // What project state stores: the kit being loaded, so that a save during a load names
    // the intended kit, else the kit that the last load settled on (see restoreKitPath).
    // The path is UTF-8 and empty for the built-in kit.
    std::string getPersistedKitPath() const;
    KitKeymap   getPersistedKeymapOverride() const;

    // Exposed static helper for unit testing SFZ multi-out preprocessing.
    // With `packDir`, an #include that leads out of that folder is refused.
    static SfzPreprocessResult preprocessDrumSfz(const std::filesystem::path& sfzPath,
                                                 KitKeymap keymapOverride = KitKeymap::Count,
                                                 const std::filesystem::path& packDir = {});

private:
    struct PieceHitHistory
    {
        int64_t lastSamplePos      = -100000;
        float   lastVelocity       = 0.0f;
        int     lastVelBin         = -1;
        int     consecutiveSameBin = 0;
        int     rrCounter          = 0;
    };

    struct DynamicDecision
    {
        float triggeredVel     = 0.75f;
        float compensatingGain = 1.0f;
        float pitchCents       = 0.0f;
        int   roundRobin       = 0;
    };

    struct SynthVoice
    {
        bool      active       = false;
        DrumPiece piece        = DrumPiece::Kick;
        MixerBus  bus          = BUS_KICK;
        int       delayLeft    = 0;
        int       ageSamples   = 0;
        int       totalSamples = 0;
        float     velocity     = 0.0f;
        float     gainL        = 0.0f;
        float     gainR        = 0.0f;
        float     pitchRatio   = 1.0f;
        float     phase1       = 0.0f;
        float     phase2       = 0.0f;
        float     phase3       = 0.0f;
        float     lpState      = 0.0f;
        float     hpState      = 0.0f;
        float     bpState1     = 0.0f;
        float     bpState2     = 0.0f;
        float     chokeEnv       = 1.0f;
        bool      choking        = false;
        int       chokeDelayLeft = -1;
        int       rrIndex        = 0;
        uint32_t  noiseState   = 0x12345678u;
    };

    // A hit waiting for the next renderBlock(). It names the piece rather than a MIDI note,
    // so whichever kit renders that block plays it with its own keymap.
    struct QueuedHit
    {
        int             delay    = 0;
        DrumPiece       piece    = DrumPiece::Kick;
        float           velocity = 0.75f;
        bool            offHand  = false;
        DynamicDecision dyn{};
    };

    struct ScheduledAccumEvent
    {
        int       delay    = 0;
        DrumPiece piece    = DrumPiece::Kick;
        float     velocity = 0.75f;
        float     compGain = 1.0f;
    };

    // An SFZ kit as project state names it.
    struct KitReference
    {
        std::string path;                              // UTF-8, empty = built-in kit
        KitKeymap   keymapOverride = KitKeymap::Count; // Count = auto-detect
    };

    bool loadSfzFileInternal(const std::filesystem::path& sfzPath,
                             KitKeymap keymapOverride,
                             uint64_t expectedGen,
                             bool enforceGen,
                             std::string* errorOut,
                             int stockKit = -1,
                             const std::filesystem::path& packDir = {});
    bool stockChangeDueLocked() const noexcept;
    void changeStockKit(std::unique_lock<std::mutex>& lock);
    void workerLoop();
    // The *Locked functions need kitStateMutex_ held.
    const KitReference& persistedKitLocked() const noexcept { return loadingInProgress_ ? requestedKit_ : settledKit_; }
    void dropRequestLocked() noexcept;
    uint64_t supersedeLoadsLocked() noexcept;
    void requestKitLocked(KitReference kit, bool isProjectRestore);
    DynamicDecision computeDynamicLayer(DrumPiece piece, float velocity, Limb limb, int delaySamples) noexcept;
    void playBuiltIn(const QueuedHit& hit) noexcept;
    void triggerSynthVoice(DrumPiece piece, const DynamicDecision& dyn, float intendedVel, int delaySamples) noexcept;
    void renderSynthVoices(float* const busL[kNumMixerBuses],
                           float* const busR[kNumMixerBuses],
                           int numFrames) noexcept;
    void applyDrumAccumulation(float* const busL[kNumMixerBuses],
                               float* const busR[kNumMixerBuses],
                               int numFrames) noexcept;
    void addSweeps(float* const busL[kNumMixerBuses],
                   float* const busR[kNumMixerBuses],
                   int numFrames) noexcept;
    void roomTaps(float inL, float inR, float (&taps)[4]) noexcept;
    bool runsAheadOfClock(int numFrames) noexcept;

    std::atomic<double> sampleRate_    { 48000.0 };
    std::atomic<int>    maxBlockSize_  { 1024 };
    int64_t             sampleClock_   = 0;

    std::atomic<float> dynamicScalingAmt_{ 0.75f };
    std::atomic<float> accumulationAmt_{ 0.70f };
    std::atomic<int>   activeKeymap_{ static_cast<int>(KitKeymap::GM) };
    std::atomic<int>   synthKitStyle_{ 0 };

    // Dynamic layer history & per-bus smoothed compensating scale.
    std::array<PieceHitHistory, kNumDrumPieces> pieceHistory_{};
    std::array<float, kNumMixerBuses>           busCompGain_{};

    // Sample-accurate scheduled drum accumulation triggers (audio thread only).
    static constexpr int kMaxAccumEvents = 128;
    std::array<ScheduledAccumEvent, kMaxAccumEvents> accumEvents_{};
    int accumEventCount_ = 0;

    // Drum-type sound accumulation state (all fixed-size, zero heap alloc).
    float kickSubLpL_         = 0.0f;
    float kickSubLpR_         = 0.0f;
    float kickDuckEnv_        = 1.0f;
    float snareRestrikeEnv_   = 1.0f;
    float tomRestrikeEnv_     = 1.0f;
    float hiHatChokeGain_     = 1.0f;
    float cymbalWashEnergy_   = 0.0f;
    float snareWireSympathy_  = 0.0f;

    // Pre-allocated metallic cymbal wash diffuser (Overheads bus) + 4-line stereo room FDN (Room bus).
    static constexpr int kWashBufSize = 2048;
    static constexpr int kRoomBufSize = 4096;
    std::array<float, kWashBufSize> washBufL_{};
    std::array<float, kWashBufSize> washBufR_{};
    int washWriteIdx_ = 0;

    std::array<std::array<float, kRoomBufSize>, 4> roomDelay_{};
    std::array<int, 4>   roomWriteIdx_{};
    std::array<int, 4>   roomLen_{ 521, 769, 1093, 1481 };

    // How far rendering has got ahead of real time, on the audio thread. Others only read when
    // that was last at work.
    std::atomic<int64_t> lastRender_{ 0 }; // ns on the steady clock
    double secondsAhead_ = 0.0;  // once the block under way has been rendered
    double lead_         = 0.0;  // when it was asked for
    bool   bouncing_     = false;
    double kitPatience_  = 0.0; // seconds a bounce may still wait for kits
    std::array<float, 4> roomLpState_{};

    // Built-in 4x-RR multi-velocity acoustic drum synth fallback kit.
    std::array<SynthVoice, kMaxSynthVoices> synthVoices_{};

    // Brushes: strokes for the built-in kit, sweeps and swirls for any. The latter are rendered
    // apart, as the snare bus is scaled hit by hit and a steady sound would show that.
    BrushKit           brush_;
    bool               brushes_ = false;
    std::vector<float> sweepL_, sweepR_;

    // RT telemetry atomics.
    std::atomic<int>   telemetryActiveVoices_{ 0 };
    std::atomic<int>   telemetryLastRR_{ 0 };
    std::atomic<float> telemetryLastScale_{ 1.0f };
    std::atomic<float> telemetryCymbalWash_{ 0.0f };

    // dusk-fizz runtime & glitch-free atomic swap state. The audio thread announces the kit
    // it renders with in renderingKit_, and a replaced kit is freed only once it is no
    // longer announced. Rendering therefore takes no lock and never skips a block or its
    // hits while kits are being swapped.
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    struct LoadedKit;
    LoadedKit* beginKitRender() noexcept;
    // The new kit in, the old one out: hand it to retireKit() once the lock is free.
    LoadedKit* swapKitLocked(LoadedKit* fresh) noexcept;
    void       retireKit(LoadedKit* kit) noexcept;
    // Audio thread: the departing kit, kept alive until fadingKit_ is cleared again.
    LoadedKit* holdDepartingKit() noexcept;
    void       renderDepartingKit(const LoadedKit* justRendered,
                                  float* const busL[kNumMixerBuses],
                                  float* const busR[kNumMixerBuses],
                                  int numFrames) noexcept;

    std::atomic<LoadedKit*> activeKit_{ nullptr };    // changed only under kitStateMutex_
    std::atomic<bool>       sfzBrushKit_{ false };    // ... and so is this, for the kit in it
    std::atomic<LoadedKit*> renderingKit_{ nullptr }; // changed only by the audio thread
    // The replaced kit while its last notes fade. swapKitLocked() puts it in and retireKit() takes it
    // out; the audio thread announces that it uses it in fadingKit_, as it does with renderingKit_.
    std::atomic<LoadedKit*> departingKit_{ nullptr };
    std::atomic<LoadedKit*> fadingKit_{ nullptr };
    std::vector<float>      departingBuf_;            // audio thread
    std::atomic<bool>       pendingSynthSilence_{ false };
    std::atomic<bool>       pendingDepartSilence_{ false };

    static constexpr int kMaxQueuedHits = 256;
    std::array<QueuedHit, kMaxQueuedHits> queuedHits_{};
    int queuedHitCount_ = 0;
#endif

    // Persistent background loader lifecycle (non-RT, non-blocking handoff).
    // kitStateMutex_ guards all of this and every change of activeKit_, so that a request,
    // a completed load, the swap and what is reported about them are single steps to
    // everyone else. The audio thread never takes it.
    mutable std::mutex      kitStateMutex_;
    std::string             loadedKitName_{ "Built-In Acoustic 4xRR" };
    std::string             loadedKitPath_;
    std::string             lastError_;
    uint32_t                failedLoads_             = 0;
    KitReference            settledKit_;                  // named by project state while no load runs
    KitReference            requestedKit_;                // named by it during a load
    bool                    requestIsProjectRestore_ = false;
    bool                    loadingInProgress_       = false;
    bool                    hasPendingLoad_          = false;
    bool                    workerStop_              = false;
    std::vector<std::filesystem::path> stockPaths_;       // empty until any stock kit is installed
    std::filesystem::path              stockPack_;        // the folder of their pack
    int                     settledStock_            = -1; // the stock kit in use, or that failed to load
    bool                    loadingStock_            = false;
    std::atomic<int>        wantedStock_{ -1 };           // the audio thread's wish, if it has one yet
    std::atomic<bool>       ownKit_{ false };             // an SFZ kit of the user's is loaded or on its way
    std::atomic<uint64_t>   loadGeneration_{ 0 };         // also read unlocked to abandon stale loads
    std::condition_variable workerCv_;
    std::condition_variable settledCv_;                   // a load has ended
    std::thread             loaderThread_;
};

} // namespace groovemind
