// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// DrumMixer.hpp — Built-in 8-stereo-output drum mixer with per-bus drum-specific
// 3-band EQ, VCA drum compressor (with GR metering), pan/gain/mute/solo/main
// routing, peak meters, and shared tempo-synced stereo feedback delay.

#pragma once

#include "DrumTypes.hpp"

#include <array>
#include <atomic>
#include <vector>

namespace groovemind
{

struct MixerChannelSettings
{
    float gainDb          = 0.0f;   // [-48 .. +12 dB]
    float pan             = 0.0f;   // [-1 .. +1]
    bool  mute            = false;
    bool  solo            = false;
    bool  routeToMain     = true;   // Buses 1..7 sum into Bus 0 (Main Mix)

    // Drum-specific 3-band EQ (voiced per bus type: Kick/Snare/Hat/Tom/OH/Room/Perc/Main).
    bool  eqEnabled       = true;
    float eqLowDb         = 0.0f;   // [-12 .. +12 dB]
    float eqMidDb         = 0.0f;   // [-12 .. +12 dB]
    float eqHighDb        = 0.0f;   // [-12 .. +12 dB]

    // Drum Compressor.
    bool  compEnabled     = false;
    float compThresholdDb = -14.0f; // [-36 .. 0 dB]
    float compRatio       = 4.0f;   // [1.0 .. 12.0]
    float compMakeupDb    = 0.0f;   // [0 .. +18 dB]

    // Send into shared tempo-synced stereo delay.
    float delaySend       = 0.0f;   // [0 .. 1]
};

struct MixerDelaySettings
{
    bool  enabled     = true;
    int   syncIndex   = 1;       // 0=1/16, 1=1/8, 2=1/8D, 3=1/4
    float feedback    = 0.34f;   // [0 .. 0.85]
    float mix         = 0.25f;   // [0 .. 1]
    float toneHz      = 4200.0f; // [800 .. 12000 Hz]
    float pingPong    = 0.55f;   // [0 .. 1]
};

struct MixerBusMeters
{
    float peakL = 0.0f;
    float peakR = 0.0f;
    float grDb  = 0.0f; // Compressor gain reduction in dB (0 .. +24)
};

class DrumMixer
{
public:
    DrumMixer();

    // Non-RT setup: size delay lines and compute initial filter coefficients.
    void prepare(double sampleRate, int maxBlockSize);

    // RT-safe: clear ALL filter states, compressor envelopes, meters, and delay lines.
    void reset() noexcept;

    // Lock-free parameter setters (safe from UI or audio thread).
    void setChannelGainDb(int bus, float db) noexcept;
    void setChannelPan(int bus, float pan) noexcept;
    void setChannelMute(int bus, bool mute) noexcept;
    void setChannelSolo(int bus, bool solo) noexcept;
    void setChannelRouteToMain(int bus, bool route) noexcept;
    void setChannelEqEnabled(int bus, bool enabled) noexcept;
    void setChannelEq(int bus, float lowDb, float midDb, float highDb) noexcept;
    void setChannelCompEnabled(int bus, bool enabled) noexcept;
    void setChannelComp(int bus, float threshDb, float ratio, float makeupDb) noexcept;
    void setChannelDelaySend(int bus, float send) noexcept;

    void setDelaySettings(const MixerDelaySettings& s) noexcept;
    MixerChannelSettings getChannelSettings(int bus) const noexcept;
    MixerDelaySettings   getDelaySettings() const noexcept;

    // RT-safe audio processing: reads sampler buses `inL/inR[0..7]` and writes
    // processed 8 stereo outputs directly to `outL/outR[0..7]` (16 audio channels).
    void process(float* const inL[kNumMixerBuses],
                 float* const inR[kNumMixerBuses],
                 float* const outL[kNumMixerBuses],
                 float* const outR[kNumMixerBuses],
                 int numFrames,
                 double bpm) noexcept;

    // Relaxed atomic telemetry for UI meters.
    MixerBusMeters getMeters(int bus) const noexcept;

private:
    struct Biquad
    {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float z1L = 0.0f, z2L = 0.0f;
        float z1R = 0.0f, z2R = 0.0f;

        void reset() noexcept { z1L = z2L = z1R = z2R = 0.0f; }

        void setLowShelf(float sr, float freq, float gainDb) noexcept;
        void setPeaking(float sr, float freq, float q, float gainDb) noexcept;
        void setHighShelf(float sr, float freq, float gainDb) noexcept;

        inline void processStereo(float& l, float& r) noexcept
        {
            const float outL = b0 * l + z1L;
            z1L = b1 * l - a1 * outL + z2L;
            z2L = b2 * l - a2 * outL;
            l = outL;

            const float outR = b0 * r + z1R;
            z1R = b1 * r - a1 * outR + z2R;
            z2R = b2 * r - a2 * outR;
            r = outR;
        }
    };

    struct AtomicChannelParams
    {
        std::atomic<float> gainDb          { 0.0f };
        std::atomic<float> pan             { 0.0f };
        std::atomic<bool>  mute            { false };
        std::atomic<bool>  solo            { false };
        std::atomic<bool>  routeToMain     { true };
        std::atomic<bool>  eqEnabled       { true };
        std::atomic<float> eqLowDb         { 0.0f };
        std::atomic<float> eqMidDb         { 0.0f };
        std::atomic<float> eqHighDb        { 0.0f };
        std::atomic<bool>  compEnabled     { false };
        std::atomic<float> compThresholdDb { -14.0f };
        std::atomic<float> compRatio       { 4.0f };
        std::atomic<float> compMakeupDb    { 0.0f };
        std::atomic<float> delaySend       { 0.0f };
    };

    struct ChannelDspState
    {
        Biquad eqLow;
        Biquad eqMid;
        Biquad eqHigh;
        float  cachedLowDb  = 999.0f;
        float  cachedMidDb  = 999.0f;
        float  cachedHighDb = 999.0f;
        float  compEnv      = 0.0f;
        float  compGrDb     = 0.0f;
        float  peakL        = 0.0f;
        float  peakR        = 0.0f;
    };

    struct BusVoicing
    {
        float lowFreqHz;
        float midFreqHz;
        float midQ;
        float highFreqHz;
        float compAttackMs;
        float compReleaseMs;
    };

    static BusVoicing voicingForBus(int bus) noexcept;
    void processSingleBus(int bus, float* lBuf, float* rBuf, int numFrames,
                          float* delayInL, float* delayInR, bool feedDelay) noexcept;

    double sampleRate_   = 48000.0;
    int    maxBlockSize_ = 1024;

    std::array<AtomicChannelParams, kNumMixerBuses> params_{};
    std::array<ChannelDspState, kNumMixerBuses>     dsp_{};

    std::array<std::atomic<float>, kNumMixerBuses> meterPeakL_{};
    std::array<std::atomic<float>, kNumMixerBuses> meterPeakR_{};
    std::array<std::atomic<float>, kNumMixerBuses> meterGrDb_{};

    // Shared tempo-synced stereo feedback delay.
    std::atomic<bool>  delayEnabled_  { true };
    std::atomic<int>   delaySyncIdx_  { 1 };
    std::atomic<float> delayFeedback_ { 0.34f };
    std::atomic<float> delayMix_      { 0.25f };
    std::atomic<float> delayToneHz_   { 4200.0f };
    std::atomic<float> delayPingPong_ { 0.55f };

    std::vector<float> delayBufL_;
    std::vector<float> delayBufR_;
    std::vector<float> delaySendScratchL_;
    std::vector<float> delaySendScratchR_;
    int   delayWriteIdx_ = 0;
    float delayLpL_      = 0.0f;
    float delayLpR_      = 0.0f;
};

} // namespace groovemind
