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

#pragma once

#include "DrumTypes.hpp"

#include <array>
#include <atomic>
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
    std::string kitName;
    std::string kitPath;
    std::string lastError;
};

struct SfzPreprocessResult
{
    bool        alreadyMultiOut = false;
    bool        hasRoomBus      = false;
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
    // background worker thread (glitch-free live swapping from UI).
    bool loadSfzFileSync(const std::filesystem::path& sfzPath,
                         KitKeymap keymapOverride = KitKeymap::Count,
                         std::string* errorOut = nullptr);
    void loadSfzFileAsync(const std::filesystem::path& sfzPath,
                          KitKeymap keymapOverride = KitKeymap::Count);
    void unloadSfzKit();

    // Parameters (lock-free, RT-safe).
    void  setDynamicScalingAmount(float amount) noexcept { dynamicScalingAmt_.store(std::clamp(amount, 0.0f, 1.0f), std::memory_order_relaxed); }
    float dynamicScalingAmount() const noexcept          { return dynamicScalingAmt_.load(std::memory_order_relaxed); }
    void  setAccumulationAmount(float amount) noexcept   { accumulationAmt_.store(std::clamp(amount, 0.0f, 1.0f), std::memory_order_relaxed); }
    float accumulationAmount() const noexcept            { return accumulationAmt_.load(std::memory_order_relaxed); }
    void  setKeymap(KitKeymap km) noexcept               { activeKeymap_.store(static_cast<int>(km), std::memory_order_relaxed); }
    KitKeymap keymap() const noexcept                    { return static_cast<KitKeymap>(activeKeymap_.load(std::memory_order_relaxed)); }
    void  setSynthKitTone(int kitStyleIndex) noexcept    { synthKitStyle_.store(std::clamp(kitStyleIndex, 0, 3), std::memory_order_relaxed); }

    // RT-safe: trigger a drum hit at sample offset `delaySamples` within the upcoming block.
    void triggerHit(DrumPiece piece,
                    float velocity,
                    Limb limb,
                    int delaySamples) noexcept;

    // RT-safe: trigger from an external MIDI note number.
    void triggerMidiNote(int midiNote, float velocity, int delaySamples) noexcept;

    // RT-safe: render `numFrames` into 8 stereo bus buffers (`busOut[bus][0/1][frame]`).
    // `busL[0..7]` and `busR[0..7]` must each point to at least `numFrames` floats.
    void renderBlock(float* const busL[kNumMixerBuses],
                     float* const busR[kNumMixerBuses],
                     int numFrames) noexcept;

    // Non-RT telemetry snapshot for UI and tests.
    SfzSamplerTelemetry getTelemetry() const;
    // Persisted kit path (reflects an accepted async load immediately so project
    // state saves mid-load serialize the intended kit).
    std::string getPersistedKitPath() const;

    // Exposed static helper for unit testing SFZ multi-out preprocessing.
    static SfzPreprocessResult preprocessDrumSfz(const std::filesystem::path& sfzPath,
                                                 KitKeymap keymapOverride = KitKeymap::Count);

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

    struct QueuedSfizzEvent
    {
        int   delay    = 0;
        int   midiNote = 36;
        float hdVel    = 0.75f;
        bool  isOff    = false;
    };

    struct ScheduledAccumEvent
    {
        int       delay    = 0;
        DrumPiece piece    = DrumPiece::Kick;
        float     velocity = 0.75f;
        float     compGain = 1.0f;
    };

    bool loadSfzFileInternal(const std::filesystem::path& sfzPath,
                             KitKeymap keymapOverride,
                             uint64_t expectedGen,
                             bool enforceGen,
                             std::string* errorOut);
    void workerLoop();
    DynamicDecision computeDynamicLayer(DrumPiece piece, float velocity, Limb limb, int delaySamples) noexcept;
    void triggerSynthVoice(DrumPiece piece, const DynamicDecision& dyn, float intendedVel, int delaySamples) noexcept;
    void renderSynthVoices(float* const busL[kNumMixerBuses],
                           float* const busR[kNumMixerBuses],
                           int numFrames) noexcept;
    void applyDrumAccumulation(float* const busL[kNumMixerBuses],
                               float* const busR[kNumMixerBuses],
                               int numFrames,
                               bool sfzProvidesRoom) noexcept;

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
    std::array<float, 4> roomLpState_{};

    // Built-in 4x-RR multi-velocity acoustic drum synth fallback kit.
    std::array<SynthVoice, kMaxSynthVoices> synthVoices_{};

    // RT telemetry atomics.
    std::atomic<int>   telemetryActiveVoices_{ 0 };
    std::atomic<int>   telemetryLastRR_{ 0 };
    std::atomic<float> telemetryLastScale_{ 1.0f };
    std::atomic<float> telemetryCymbalWash_{ 0.0f };

    // dusk-fizz runtime & glitch-free atomic swap state.
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    sfizz_synth_t*    activeSfizz_        = nullptr;
    std::atomic_flag  sfizzSwapLock_      = ATOMIC_FLAG_INIT;
    std::atomic<bool> sfizzLoaded_{ false };
    std::atomic<bool> sfizzHasRoomBus_{ false };
    std::atomic<bool> sfizzAutoMultiOut_{ false };
    std::atomic<int>  sfizzRegionCount_{ 0 };

    static constexpr int kMaxQueuedEvents = 256;
    std::array<QueuedSfizzEvent, kMaxQueuedEvents> queuedEvents_{};
    int queuedEventCount_ = 0;
    std::atomic<uint64_t> activeSynthGen_{ 0 };
    std::atomic<bool>     pendingSynthSilence_{ false };
    uint64_t              audioSeenSynthGen_ = 0;
#endif

    // Persistent background loader lifecycle (non-RT, non-blocking handoff).
    mutable std::mutex      metadataMutex_;
    std::string             loadedKitName_{ "Built-In Acoustic 4xRR" };
    std::string             loadedKitPath_;
    std::string             requestedKitPath_;
    std::string             lastError_;
    std::atomic<bool>       loadingInProgress_{ false };
    std::atomic<uint64_t>   loadGeneration_{ 0 };
    std::mutex              workerMutex_;
    std::condition_variable workerCv_;
    bool                    workerStop_     = false;
    bool                    hasPendingLoad_ = false;
    std::filesystem::path   pendingPath_;
    KitKeymap               pendingKeymap_  = KitKeymap::Count;
    uint64_t                pendingGen_     = 0;
    std::thread             loaderThread_;
};

} // namespace groovemind
