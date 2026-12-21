// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "DrumMixer.hpp"

#include <algorithm>
#include <cmath>

namespace groovemind
{

namespace
{
constexpr float kPi = 3.14159265358979323846f;

inline float dbToLin(float db) noexcept
{
    if (db <= -47.9f)
        return 0.0f;
    return std::pow(10.0f, db * 0.05f);
}

inline float linToDb(float lin) noexcept
{
    return 20.0f * std::log10(std::max(1e-7f, lin));
}
} // namespace

void DrumMixer::Biquad::setLowShelf(float sr, float freq, float gainDb) noexcept
{
    const float A = std::pow(10.0f, gainDb / 40.0f);
    const float w0 = 2.0f * kPi * std::clamp(freq, 20.0f, sr * 0.45f) / sr;
    const float cosW0 = std::cos(w0);
    const float sinW0 = std::sin(w0);
    const float alpha = sinW0 * 0.5f * std::sqrt(2.0f);
    const float twoSqrtAAlpha = 2.0f * std::sqrt(A) * alpha;

    const float a0 = (A + 1.0f) + (A - 1.0f) * cosW0 + twoSqrtAAlpha;
    const float invA0 = 1.0f / std::max(1e-9f, a0);
    b0 = (A * ((A + 1.0f) - (A - 1.0f) * cosW0 + twoSqrtAAlpha)) * invA0;
    b1 = (2.0f * A * ((A - 1.0f) - (A + 1.0f) * cosW0)) * invA0;
    b2 = (A * ((A + 1.0f) - (A - 1.0f) * cosW0 - twoSqrtAAlpha)) * invA0;
    a1 = (-2.0f * ((A - 1.0f) + (A + 1.0f) * cosW0)) * invA0;
    a2 = ((A + 1.0f) + (A - 1.0f) * cosW0 - twoSqrtAAlpha) * invA0;
}

void DrumMixer::Biquad::setPeaking(float sr, float freq, float q, float gainDb) noexcept
{
    const float A = std::pow(10.0f, gainDb / 40.0f);
    const float w0 = 2.0f * kPi * std::clamp(freq, 20.0f, sr * 0.45f) / sr;
    const float cosW0 = std::cos(w0);
    const float sinW0 = std::sin(w0);
    const float alpha = sinW0 / (2.0f * std::max(0.25f, q));

    const float a0 = 1.0f + alpha / A;
    const float invA0 = 1.0f / std::max(1e-9f, a0);
    b0 = (1.0f + alpha * A) * invA0;
    b1 = (-2.0f * cosW0) * invA0;
    b2 = (1.0f - alpha * A) * invA0;
    a1 = (-2.0f * cosW0) * invA0;
    a2 = (1.0f - alpha / A) * invA0;
}

void DrumMixer::Biquad::setHighShelf(float sr, float freq, float gainDb) noexcept
{
    const float A = std::pow(10.0f, gainDb / 40.0f);
    const float w0 = 2.0f * kPi * std::clamp(freq, 20.0f, sr * 0.45f) / sr;
    const float cosW0 = std::cos(w0);
    const float sinW0 = std::sin(w0);
    const float alpha = sinW0 * 0.5f * std::sqrt(2.0f);
    const float twoSqrtAAlpha = 2.0f * std::sqrt(A) * alpha;

    const float a0 = (A + 1.0f) - (A - 1.0f) * cosW0 + twoSqrtAAlpha;
    const float invA0 = 1.0f / std::max(1e-9f, a0);
    b0 = (A * ((A + 1.0f) + (A - 1.0f) * cosW0 + twoSqrtAAlpha)) * invA0;
    b1 = (-2.0f * A * ((A - 1.0f) + (A + 1.0f) * cosW0)) * invA0;
    b2 = (A * ((A + 1.0f) + (A - 1.0f) * cosW0 - twoSqrtAAlpha)) * invA0;
    a1 = (2.0f * ((A - 1.0f) - (A + 1.0f) * cosW0)) * invA0;
    a2 = ((A + 1.0f) - (A - 1.0f) * cosW0 - twoSqrtAAlpha) * invA0;
}

DrumMixer::BusVoicing DrumMixer::voicingForBus(int bus) noexcept
{
    // Drum-specific 3-band EQ voicing & VCA compressor ballistics per bus.
    switch (bus)
    {
        case BUS_MAIN:      return {  80.0f,  550.0f, 0.9f,  8500.0f, 10.0f, 100.0f };
        case BUS_KICK:      return {  65.0f,  320.0f, 1.4f,  4200.0f, 12.0f,  85.0f };
        case BUS_SNARE:     return { 190.0f,  880.0f, 1.2f,  6500.0f,  7.0f,  75.0f };
        case BUS_HIHAT:     return { 280.0f, 2600.0f, 1.1f, 10500.0f,  4.0f,  60.0f };
        case BUS_TOMS:      return { 110.0f,  450.0f, 1.4f,  5200.0f, 10.0f, 110.0f };
        case BUS_OVERHEADS: return { 150.0f, 2800.0f, 1.0f, 11000.0f, 15.0f, 150.0f };
        case BUS_ROOM:      return { 120.0f,  700.0f, 0.9f,  6500.0f,  5.0f, 180.0f };
        case BUS_AUX_PERC:  return { 200.0f, 1800.0f, 1.1f,  8000.0f,  6.0f,  80.0f };
        default:            return { 100.0f,  800.0f, 1.0f,  8000.0f, 10.0f, 100.0f };
    }
}

DrumMixer::DrumMixer()
{
    // Musical studio drum console defaults.
    params_[BUS_MAIN].compEnabled.store(true, std::memory_order_relaxed);
    params_[BUS_MAIN].compThresholdDb.store(-10.0f, std::memory_order_relaxed);
    params_[BUS_MAIN].compRatio.store(2.5f, std::memory_order_relaxed);
    params_[BUS_MAIN].compMakeupDb.store(1.0f, std::memory_order_relaxed);

    params_[BUS_KICK].compEnabled.store(true, std::memory_order_relaxed);
    params_[BUS_KICK].compThresholdDb.store(-14.0f, std::memory_order_relaxed);
    params_[BUS_KICK].compRatio.store(4.0f, std::memory_order_relaxed);
    params_[BUS_KICK].compMakeupDb.store(1.5f, std::memory_order_relaxed);

    params_[BUS_SNARE].compEnabled.store(true, std::memory_order_relaxed);
    params_[BUS_SNARE].compThresholdDb.store(-14.0f, std::memory_order_relaxed);
    params_[BUS_SNARE].compRatio.store(3.5f, std::memory_order_relaxed);
    params_[BUS_SNARE].compMakeupDb.store(1.5f, std::memory_order_relaxed);
    params_[BUS_SNARE].delaySend.store(0.10f, std::memory_order_relaxed);

    params_[BUS_HIHAT].gainDb.store(-2.0f, std::memory_order_relaxed);
    params_[BUS_OVERHEADS].gainDb.store(-2.0f, std::memory_order_relaxed);
    params_[BUS_ROOM].gainDb.store(-5.5f, std::memory_order_relaxed);
    params_[BUS_ROOM].compEnabled.store(true, std::memory_order_relaxed);
    params_[BUS_ROOM].compThresholdDb.store(-18.0f, std::memory_order_relaxed);
    params_[BUS_ROOM].compRatio.store(5.0f, std::memory_order_relaxed);
    params_[BUS_ROOM].compMakeupDb.store(2.0f, std::memory_order_relaxed);
    params_[BUS_AUX_PERC].delaySend.store(0.18f, std::memory_order_relaxed);

    prepare(48000.0, 1024);
}

void DrumMixer::prepare(double sampleRate, int maxBlockSize)
{
    sampleRate_   = std::clamp(sampleRate, 8000.0, 192000.0);
    maxBlockSize_ = std::clamp(maxBlockSize, 32, 8192);

    // Pre-allocate stereo delay line for up to 2.5 seconds.
    const size_t delayCap = static_cast<size_t>(std::ceil(sampleRate_ * 2.5)) + 64;
    delayBufL_.assign(delayCap, 0.0f);
    delayBufR_.assign(delayCap, 0.0f);
    delaySendScratchL_.assign(static_cast<size_t>(maxBlockSize_), 0.0f);
    delaySendScratchR_.assign(static_cast<size_t>(maxBlockSize_), 0.0f);

    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        dsp_[static_cast<size_t>(b)].cachedLowDb  = 999.0f;
        dsp_[static_cast<size_t>(b)].cachedMidDb  = 999.0f;
        dsp_[static_cast<size_t>(b)].cachedHighDb = 999.0f;
    }

    reset();
}

void DrumMixer::reset() noexcept
{
    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        auto& st = dsp_[static_cast<size_t>(b)];
        st.eqLow.reset();
        st.eqMid.reset();
        st.eqHigh.reset();
        st.compEnv  = 0.0f;
        st.compGrDb = 0.0f;
        st.peakL    = 0.0f;
        st.peakR    = 0.0f;
        meterPeakL_[static_cast<size_t>(b)].store(0.0f, std::memory_order_relaxed);
        meterPeakR_[static_cast<size_t>(b)].store(0.0f, std::memory_order_relaxed);
        meterGrDb_[static_cast<size_t>(b)].store(0.0f, std::memory_order_relaxed);
    }

    std::fill(delayBufL_.begin(), delayBufL_.end(), 0.0f);
    std::fill(delayBufR_.begin(), delayBufR_.end(), 0.0f);
    std::fill(delaySendScratchL_.begin(), delaySendScratchL_.end(), 0.0f);
    std::fill(delaySendScratchR_.begin(), delaySendScratchR_.end(), 0.0f);
    delayWriteIdx_ = 0;
    delayLpL_      = 0.0f;
    delayLpR_      = 0.0f;
}

void DrumMixer::setChannelGainDb(int bus, float db) noexcept
{
    if (bus < 0 || bus >= kNumMixerBuses) return;
    params_[static_cast<size_t>(bus)].gainDb.store(std::clamp(db, -48.0f, 12.0f), std::memory_order_relaxed);
}

void DrumMixer::setChannelPan(int bus, float pan) noexcept
{
    if (bus < 0 || bus >= kNumMixerBuses) return;
    params_[static_cast<size_t>(bus)].pan.store(std::clamp(pan, -1.0f, 1.0f), std::memory_order_relaxed);
}

void DrumMixer::setChannelMute(int bus, bool mute) noexcept
{
    if (bus < 0 || bus >= kNumMixerBuses) return;
    params_[static_cast<size_t>(bus)].mute.store(mute, std::memory_order_relaxed);
}

void DrumMixer::setChannelSolo(int bus, bool solo) noexcept
{
    if (bus < 0 || bus >= kNumMixerBuses) return;
    params_[static_cast<size_t>(bus)].solo.store(solo, std::memory_order_relaxed);
}

void DrumMixer::setChannelRouteToMain(int bus, bool route) noexcept
{
    if (bus < 0 || bus >= kNumMixerBuses) return;
    params_[static_cast<size_t>(bus)].routeToMain.store(route, std::memory_order_relaxed);
}

void DrumMixer::setChannelEqEnabled(int bus, bool enabled) noexcept
{
    if (bus < 0 || bus >= kNumMixerBuses) return;
    params_[static_cast<size_t>(bus)].eqEnabled.store(enabled, std::memory_order_relaxed);
}

void DrumMixer::setChannelEq(int bus, float lowDb, float midDb, float highDb) noexcept
{
    if (bus < 0 || bus >= kNumMixerBuses) return;
    auto& p = params_[static_cast<size_t>(bus)];
    p.eqLowDb.store(std::clamp(lowDb, -12.0f, 12.0f), std::memory_order_relaxed);
    p.eqMidDb.store(std::clamp(midDb, -12.0f, 12.0f), std::memory_order_relaxed);
    p.eqHighDb.store(std::clamp(highDb, -12.0f, 12.0f), std::memory_order_relaxed);
}

void DrumMixer::setChannelCompEnabled(int bus, bool enabled) noexcept
{
    if (bus < 0 || bus >= kNumMixerBuses) return;
    params_[static_cast<size_t>(bus)].compEnabled.store(enabled, std::memory_order_relaxed);
}

void DrumMixer::setChannelComp(int bus, float threshDb, float ratio, float makeupDb) noexcept
{
    if (bus < 0 || bus >= kNumMixerBuses) return;
    auto& p = params_[static_cast<size_t>(bus)];
    p.compThresholdDb.store(std::clamp(threshDb, -36.0f, 0.0f), std::memory_order_relaxed);
    p.compRatio.store(std::clamp(ratio, 1.0f, 12.0f), std::memory_order_relaxed);
    p.compMakeupDb.store(std::clamp(makeupDb, 0.0f, 18.0f), std::memory_order_relaxed);
}

void DrumMixer::setChannelDelaySend(int bus, float send) noexcept
{
    if (bus < 0 || bus >= kNumMixerBuses) return;
    params_[static_cast<size_t>(bus)].delaySend.store(std::clamp(send, 0.0f, 1.0f), std::memory_order_relaxed);
}

void DrumMixer::setDelaySettings(const MixerDelaySettings& s) noexcept
{
    delayEnabled_.store(s.enabled, std::memory_order_relaxed);
    delaySyncIdx_.store(std::clamp(s.syncIndex, 0, 3), std::memory_order_relaxed);
    delayFeedback_.store(std::clamp(s.feedback, 0.0f, 0.85f), std::memory_order_relaxed);
    delayMix_.store(std::clamp(s.mix, 0.0f, 1.0f), std::memory_order_relaxed);
    delayToneHz_.store(std::clamp(s.toneHz, 800.0f, 12000.0f), std::memory_order_relaxed);
    delayPingPong_.store(std::clamp(s.pingPong, 0.0f, 1.0f), std::memory_order_relaxed);
}

MixerChannelSettings DrumMixer::getChannelSettings(int bus) const noexcept
{
    MixerChannelSettings s{};
    const int b = std::clamp(bus, 0, kNumMixerBuses - 1);
    const auto& p = params_[static_cast<size_t>(b)];
    s.gainDb          = p.gainDb.load(std::memory_order_relaxed);
    s.pan             = p.pan.load(std::memory_order_relaxed);
    s.mute            = p.mute.load(std::memory_order_relaxed);
    s.solo            = p.solo.load(std::memory_order_relaxed);
    s.routeToMain     = p.routeToMain.load(std::memory_order_relaxed);
    s.eqEnabled       = p.eqEnabled.load(std::memory_order_relaxed);
    s.eqLowDb         = p.eqLowDb.load(std::memory_order_relaxed);
    s.eqMidDb         = p.eqMidDb.load(std::memory_order_relaxed);
    s.eqHighDb        = p.eqHighDb.load(std::memory_order_relaxed);
    s.compEnabled     = p.compEnabled.load(std::memory_order_relaxed);
    s.compThresholdDb = p.compThresholdDb.load(std::memory_order_relaxed);
    s.compRatio       = p.compRatio.load(std::memory_order_relaxed);
    s.compMakeupDb    = p.compMakeupDb.load(std::memory_order_relaxed);
    s.delaySend       = p.delaySend.load(std::memory_order_relaxed);
    return s;
}

MixerDelaySettings DrumMixer::getDelaySettings() const noexcept
{
    MixerDelaySettings s{};
    s.enabled   = delayEnabled_.load(std::memory_order_relaxed);
    s.syncIndex = delaySyncIdx_.load(std::memory_order_relaxed);
    s.feedback  = delayFeedback_.load(std::memory_order_relaxed);
    s.mix       = delayMix_.load(std::memory_order_relaxed);
    s.toneHz    = delayToneHz_.load(std::memory_order_relaxed);
    s.pingPong  = delayPingPong_.load(std::memory_order_relaxed);
    return s;
}

MixerBusMeters DrumMixer::getMeters(int bus) const noexcept
{
    MixerBusMeters m{};
    if (bus < 0 || bus >= kNumMixerBuses)
        return m;
    const auto idx = static_cast<size_t>(bus);
    m.peakL = meterPeakL_[idx].load(std::memory_order_relaxed);
    m.peakR = meterPeakR_[idx].load(std::memory_order_relaxed);
    m.grDb  = meterGrDb_[idx].load(std::memory_order_relaxed);
    return m;
}

void DrumMixer::processSingleBus(int bus, float* lBuf, float* rBuf, int numFrames,
                                 float* delayInL, float* delayInR, bool feedDelay) noexcept
{
    const auto idx = static_cast<size_t>(bus);
    const auto& p = params_[idx];
    auto& st = dsp_[idx];
    const auto voice = voicingForBus(bus);
    const float sr = static_cast<float>(sampleRate_);

    // Update biquad coefficients only when EQ gains change.
    const bool eqOn   = p.eqEnabled.load(std::memory_order_relaxed);
    const float lowDb = p.eqLowDb.load(std::memory_order_relaxed);
    const float midDb = p.eqMidDb.load(std::memory_order_relaxed);
    const float hiDb  = p.eqHighDb.load(std::memory_order_relaxed);
    if (eqOn)
    {
        if (std::abs(lowDb - st.cachedLowDb) > 1e-3f)
        {
            st.eqLow.setLowShelf(sr, voice.lowFreqHz, lowDb);
            st.cachedLowDb = lowDb;
        }
        if (std::abs(midDb - st.cachedMidDb) > 1e-3f)
        {
            st.eqMid.setPeaking(sr, voice.midFreqHz, voice.midQ, midDb);
            st.cachedMidDb = midDb;
        }
        if (std::abs(hiDb - st.cachedHighDb) > 1e-3f)
        {
            st.eqHigh.setHighShelf(sr, voice.highFreqHz, hiDb);
            st.cachedHighDb = hiDb;
        }
    }

    const bool  compOn     = p.compEnabled.load(std::memory_order_relaxed);
    const float threshDb   = p.compThresholdDb.load(std::memory_order_relaxed);
    const float ratio      = std::max(1.0f, p.compRatio.load(std::memory_order_relaxed));
    const float makeupLin  = dbToLin(p.compMakeupDb.load(std::memory_order_relaxed));
    const float atkCoeff   = std::exp(-1.0f / (voice.compAttackMs  * 0.001f * sr));
    const float relCoeff   = std::exp(-1.0f / (voice.compReleaseMs * 0.001f * sr));

    const float gainLin    = dbToLin(p.gainDb.load(std::memory_order_relaxed));
    const float pan        = p.pan.load(std::memory_order_relaxed);
    const float panAngle   = (pan + 1.0f) * 0.25f * kPi;
    const float gainL      = gainLin * std::cos(panAngle) * 1.41421356f;
    const float gainR      = gainLin * std::sin(panAngle) * 1.41421356f;
    const float sendAmt    = feedDelay ? p.delaySend.load(std::memory_order_relaxed) : 0.0f;

    float blockPeakL = 0.0f;
    float blockPeakR = 0.0f;
    float maxGrDb    = 0.0f;

    for (int n = 0; n < numFrames; ++n)
    {
        float l = lBuf[n];
        float r = rBuf[n];

        // 1. Drum-specific 3-band EQ
        if (eqOn)
        {
            if (std::abs(lowDb) > 0.05f)  st.eqLow.processStereo(l, r);
            if (std::abs(midDb) > 0.05f)  st.eqMid.processStereo(l, r);
            if (std::abs(hiDb)  > 0.05f)  st.eqHigh.processStereo(l, r);
        }

        // 2. Drum VCA Compressor
        if (compOn)
        {
            const float det = std::max(std::abs(l), std::abs(r));
            const float coeff = (det > st.compEnv) ? atkCoeff : relCoeff;
            st.compEnv = det + coeff * (st.compEnv - det);
            const float envDb = linToDb(st.compEnv);
            float grDb = 0.0f;
            if (envDb > threshDb && ratio > 1.01f)
                grDb = (envDb - threshDb) * (1.0f - 1.0f / ratio);
            const float compLin = dbToLin(-grDb) * makeupLin;
            l *= compLin;
            r *= compLin;
            if (grDb > maxGrDb)
                maxGrDb = grDb;
        }

        // 3. Channel Gain & Equal-Power Pan
        l *= gainL;
        r *= gainR;

        // Main bus continuous C1-smooth soft-knee safety limiter (unity below 0.85,
        // smooth tanh knee approaching +/-1.0 with zero discontinuity).
        if (bus == BUS_MAIN)
        {
            auto softKnee = [](float x) noexcept -> float {
                constexpr float kKnee     = 0.85f;
                constexpr float kHeadroom = 1.0f - kKnee;
                const float ax = std::abs(x);
                if (ax <= kKnee)
                    return x;
                const float shaped = kKnee + kHeadroom * std::tanh((ax - kKnee) / kHeadroom);
                return (x >= 0.0f) ? shaped : -shaped;
            };
            l = softKnee(l);
            r = softKnee(r);
        }

        lBuf[n] = l;
        rBuf[n] = r;

        if (sendAmt > 0.001f && delayInL && delayInR)
        {
            delayInL[n] += l * sendAmt;
            delayInR[n] += r * sendAmt;
        }

        blockPeakL = std::max(blockPeakL, std::abs(l));
        blockPeakR = std::max(blockPeakR, std::abs(r));
    }

    // Smooth decay on peak & GR telemetry for crisp UI metering.
    const float meterDecay = std::exp(-static_cast<float>(numFrames) / (0.18f * sr));
    st.peakL    = std::max(blockPeakL, st.peakL * meterDecay);
    st.peakR    = std::max(blockPeakR, st.peakR * meterDecay);
    st.compGrDb = std::max(maxGrDb, st.compGrDb * meterDecay);

    meterPeakL_[idx].store(st.peakL, std::memory_order_relaxed);
    meterPeakR_[idx].store(st.peakR, std::memory_order_relaxed);
    meterGrDb_[idx].store(st.compGrDb, std::memory_order_relaxed);
}

void DrumMixer::process(float* const inL[kNumMixerBuses],
                        float* const inR[kNumMixerBuses],
                        float* const outL[kNumMixerBuses],
                        float* const outR[kNumMixerBuses],
                        int numFrames,
                        double bpm) noexcept
{
    if (numFrames <= 0)
        return;

    // Check if any sub-bus (1..7) is soloed.
    bool anySolo = false;
    for (int b = 1; b < kNumMixerBuses; ++b)
    {
        if (params_[static_cast<size_t>(b)].solo.load(std::memory_order_relaxed))
        {
            anySolo = true;
            break;
        }
    }

    const int scratchLen = std::min(numFrames, static_cast<int>(delaySendScratchL_.size()));
    std::fill_n(delaySendScratchL_.data(), scratchLen, 0.0f);
    std::fill_n(delaySendScratchR_.data(), scratchLen, 0.0f);

    // Seed Main Mix (bus 0) with any direct bus-0 input (e.g. non-multi-out SFZ fallback).
    for (int n = 0; n < numFrames; ++n)
    {
        outL[BUS_MAIN][n] = inL[BUS_MAIN][n];
        outR[BUS_MAIN][n] = inR[BUS_MAIN][n];
    }

    // 1. Process dedicated drum buses 1..7 and accumulate into Main Mix & Delay Send.
    for (int b = 1; b < kNumMixerBuses; ++b)
    {
        const auto& p = params_[static_cast<size_t>(b)];
        const bool muted = p.mute.load(std::memory_order_relaxed)
                         || (anySolo && !p.solo.load(std::memory_order_relaxed));

        if (muted)
        {
            std::fill_n(outL[b], numFrames, 0.0f);
            std::fill_n(outR[b], numFrames, 0.0f);
            auto& st = dsp_[static_cast<size_t>(b)];
            st.peakL    = 0.0f;
            st.peakR    = 0.0f;
            st.compGrDb = 0.0f;
            st.compEnv  = 0.0f;
            meterPeakL_[static_cast<size_t>(b)].store(0.0f, std::memory_order_relaxed);
            meterPeakR_[static_cast<size_t>(b)].store(0.0f, std::memory_order_relaxed);
            meterGrDb_[static_cast<size_t>(b)].store(0.0f, std::memory_order_relaxed);
            continue;
        }

        std::copy_n(inL[b], numFrames, outL[b]);
        std::copy_n(inR[b], numFrames, outR[b]);

        const bool canFeedDelay = (numFrames <= scratchLen);
        processSingleBus(b, outL[b], outR[b], numFrames,
                         canFeedDelay ? delaySendScratchL_.data() : nullptr,
                         canFeedDelay ? delaySendScratchR_.data() : nullptr,
                         canFeedDelay);

        if (p.routeToMain.load(std::memory_order_relaxed))
        {
            for (int n = 0; n < numFrames; ++n)
            {
                outL[BUS_MAIN][n] += outL[b][n];
                outR[BUS_MAIN][n] += outR[b][n];
            }
        }
    }

    // 2. Shared Tempo-Synced Stereo Feedback Delay (returns into Main Mix).
    const bool dlyOn = delayEnabled_.load(std::memory_order_relaxed);
    const float dlyMix = delayMix_.load(std::memory_order_relaxed);
    const int bufCap = static_cast<int>(delayBufL_.size());
    if (dlyOn && dlyMix > 0.001f && bufCap > 64 && numFrames <= scratchLen)
    {
        static constexpr double kSyncBeats[4] = { 0.25, 0.50, 0.75, 1.00 }; // 1/16, 1/8, 1/8D, 1/4
        const int syncIdx = std::clamp(delaySyncIdx_.load(std::memory_order_relaxed), 0, 3);
        const double safeBpm = std::clamp(bpm, 30.0, 300.0);
        const double delaySec = (60.0 / safeBpm) * kSyncBeats[syncIdx];
        const int delaySamplesL = std::clamp(static_cast<int>(std::llround(delaySec * sampleRate_)), 1, bufCap - 2);
        // Subtle stereo spread on right tap when ping-pong is dialed up.
        const float pingPong = delayPingPong_.load(std::memory_order_relaxed);
        const int delaySamplesR = std::clamp(
            static_cast<int>(std::llround(delaySec * (1.0 + 0.04 * static_cast<double>(pingPong)) * sampleRate_)),
            1, bufCap - 2);

        const float fb = delayFeedback_.load(std::memory_order_relaxed);
        const float toneHz = delayToneHz_.load(std::memory_order_relaxed);
        const float lpAlpha = 1.0f - std::exp(-2.0f * kPi * toneHz / static_cast<float>(sampleRate_));

        for (int n = 0; n < numFrames; ++n)
        {
            const int rL = (delayWriteIdx_ - delaySamplesL + bufCap) % bufCap;
            const int rR = (delayWriteIdx_ - delaySamplesR + bufCap) % bufCap;

            const float tapL = delayBufL_[static_cast<size_t>(rL)];
            const float tapR = delayBufR_[static_cast<size_t>(rR)];

            delayLpL_ += lpAlpha * (tapL - delayLpL_);
            delayLpR_ += lpAlpha * (tapR - delayLpR_);

            const float fbL = (1.0f - pingPong) * delayLpL_ + pingPong * delayLpR_;
            const float fbR = (1.0f - pingPong) * delayLpR_ + pingPong * delayLpL_;

            delayBufL_[static_cast<size_t>(delayWriteIdx_)] = delaySendScratchL_[static_cast<size_t>(n)] + fbL * fb;
            delayBufR_[static_cast<size_t>(delayWriteIdx_)] = delaySendScratchR_[static_cast<size_t>(n)] + fbR * fb;
            delayWriteIdx_ = (delayWriteIdx_ + 1) % bufCap;

            outL[BUS_MAIN][n] += delayLpL_ * dlyMix;
            outR[BUS_MAIN][n] += delayLpR_ * dlyMix;
        }
    }

    // 3. Process Main Mix Bus (bus 0) through Main 3-band EQ, Bus Compressor & soft limiter.
    if (params_[BUS_MAIN].mute.load(std::memory_order_relaxed))
    {
        std::fill_n(outL[BUS_MAIN], numFrames, 0.0f);
        std::fill_n(outR[BUS_MAIN], numFrames, 0.0f);
        auto& st = dsp_[BUS_MAIN];
        st.peakL    = 0.0f;
        st.peakR    = 0.0f;
        st.compGrDb = 0.0f;
        st.compEnv  = 0.0f;
        meterPeakL_[BUS_MAIN].store(0.0f, std::memory_order_relaxed);
        meterPeakR_[BUS_MAIN].store(0.0f, std::memory_order_relaxed);
        meterGrDb_[BUS_MAIN].store(0.0f, std::memory_order_relaxed);
    }
    else
    {
        processSingleBus(BUS_MAIN, outL[BUS_MAIN], outR[BUS_MAIN], numFrames, nullptr, nullptr, false);
    }
}

} // namespace groovemind
