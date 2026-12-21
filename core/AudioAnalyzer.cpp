// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// AudioAnalyzer.cpp — Real-time-safe Follow Mode audio analyzer implementation.

#include "AudioAnalyzer.hpp"

#include <algorithm>
#include <cmath>

namespace groovemind
{

namespace
{
    constexpr double kTwoPi = 6.28318530717958647692;
}

AudioAnalyzer::AudioAnalyzer()
{
    prepare(44100.0, 512);
}

void AudioAnalyzer::prepare(double newSampleRate, int maxBlockSize)
{
    if (newSampleRate > 0.0 && std::isfinite(newSampleRate))
        sampleRate_ = newSampleRate;
    blockSize_ = std::max(64, maxBlockSize);

    attackTimeMs_  = 5.0f;
    releaseTimeMs_ = 100.0f;
    energyAttackCoeff_  = 1.0f - std::exp(-1.0f / (static_cast<float>(sampleRate_) * attackTimeMs_ * 0.001f));
    energyReleaseCoeff_ = 1.0f - std::exp(-1.0f / (static_cast<float>(sampleRate_) * releaseTimeMs_ * 0.001f));

    onsetWindowSamples_     = static_cast<int>(sampleRate_ * 2.0);
    minFillIntervalSamples_ = static_cast<int>(sampleRate_ * 4.0);

    monoBuffer_.assign(static_cast<size_t>(blockSize_), 0.0f);
    updateFilterCoefficients();
    reset();
}

void AudioAnalyzer::reset() noexcept
{
    currentAnalysis_ = AudioAnalysisResult();

    energyEnvelope_ = 0.0f;
    peakEnergy_     = 0.001f;
    energyHistory_.fill(0.0f);
    energyHistoryIndex_ = 0;

    prevEnergy_         = 0.0f;
    onsetActive_        = false;
    onsetCount_         = 0;
    samplesSinceReset_  = 0;
    totalWarmupSamples_ = 0;

    lowpassState_      = 0.0f;
    bandpassLowState_  = 0.0f;
    bandpassHighState_ = 0.0f;
    highpassState_     = 0.0f;

    lowBandEnergy_  = 0.0f;
    midBandEnergy_  = 0.0f;
    highBandEnergy_ = 0.0f;
    prevLowEnergy_  = 0.0f;
    prevMidEnergy_  = 0.0f;
    prevHighEnergy_ = 0.0f;

    spectralFluxHistory_.fill(0.0f);
    spectralFluxIndex_    = 0;
    avgSpectralFlux_      = 0.0f;
    samplesSinceLastFill_ = minFillIntervalSamples_;

    lastBeatPosition_ = 0.0;
    beatEnergies_.fill(0.0f);
    currentBeatIndex_ = 0;
}

void AudioAnalyzer::setSensitivity(float newSensitivity) noexcept
{
    sensitivity_    = std::clamp(newSensitivity, 0.0f, 1.0f);
    onsetThreshold_ = 0.15f * (1.0f - sensitivity_ * 0.7f);
}

void AudioAnalyzer::setEnergySmoothing(float timeMs) noexcept
{
    releaseTimeMs_ = std::clamp(timeMs, 20.0f, 500.0f);
    energyReleaseCoeff_ = 1.0f - std::exp(-1.0f / (static_cast<float>(sampleRate_) * releaseTimeMs_ * 0.001f));
}

void AudioAnalyzer::setFillSensitivity(float newSensitivity) noexcept
{
    fillSensitivity_ = std::clamp(newSensitivity, 0.0f, 1.0f);
}

void AudioAnalyzer::updateFilterCoefficients() noexcept
{
    const float twoPiOverSr = static_cast<float>(kTwoPi / sampleRate_);
    lowCutoff_  = 1.0f - std::exp(-200.0f * twoPiOverSr);
    midCutoff_  = 1.0f - std::exp(-2000.0f * twoPiOverSr);
    highCutoff_ = 1.0f - std::exp(-6000.0f * twoPiOverSr);
}

void AudioAnalyzer::processBlock(const float* leftChannel, const float* rightChannel,
                                 int numSamples, double /*hostBpm*/, double hostPositionBeats) noexcept
{
    if (numSamples <= 0 || leftChannel == nullptr)
        return;

    const float* right = rightChannel != nullptr ? rightChannel : leftChannel;

    // Process in chunks fitting the preallocated scratch buffer (or stack chunk
    // if a host sends a surprise oversized block) — zero heap allocations.
    int offset = 0;
    std::array<float, kFallbackChunkSize> fallbackChunk{};
    while (offset < numSamples)
    {
        float* monoDst = nullptr;
        int chunk = 0;
        if (!monoBuffer_.empty())
        {
            monoDst = monoBuffer_.data();
            chunk   = std::min(numSamples - offset, static_cast<int>(monoBuffer_.size()));
        }
        else
        {
            monoDst = fallbackChunk.data();
            chunk   = std::min(numSamples - offset, kFallbackChunkSize);
        }

        for (int i = 0; i < chunk; ++i)
            monoDst[i] = (leftChannel[offset + i] + right[offset + i]) * 0.5f;

        updateEnergyFollower(monoDst, chunk);
        detectOnsets(monoDst, chunk);
        analyzeSpectrum(monoDst, chunk);
        detectSectionChanges();

        const int warmupCap = static_cast<int>(sampleRate_ * 2.0);
        samplesSinceReset_ += chunk;
        totalWarmupSamples_ = std::min(warmupCap, totalWarmupSamples_ + chunk);
        if (samplesSinceLastFill_ <= minFillIntervalSamples_)
            samplesSinceLastFill_ = std::min(minFillIntervalSamples_ + 1, samplesSinceLastFill_ + chunk);
        offset += chunk;
    }

    trackBeats(hostPositionBeats);

    const float signalPresence = currentAnalysis_.smoothedEnergy > 0.01f ? 1.0f : 0.0f;
    const float timeConfidence = std::min(
        1.0f, static_cast<float>(totalWarmupSamples_) / static_cast<float>(sampleRate_ * 2.0));
    currentAnalysis_.confidence = signalPresence * timeConfidence;
    currentAnalysis_.isActive   = currentAnalysis_.smoothedEnergy > 0.01f;
}

void AudioAnalyzer::updateEnergyFollower(const float* monoData, int numSamples) noexcept
{
    float blockEnergy = 0.0f;
    for (int i = 0; i < numSamples; ++i)
        blockEnergy += monoData[i] * monoData[i];
    blockEnergy = std::sqrt(blockEnergy / static_cast<float>(numSamples));

    // Scale per-sample time constants by `numSamples` so chunk-rate envelope
    // tracking matches the intended attack/release times at every block size.
    const float dtSec = static_cast<float>(numSamples) / static_cast<float>(std::max(8000.0, sampleRate_));
    const float blockAttackCoeff  = 1.0f - std::exp(-dtSec / std::max(0.0005f, attackTimeMs_ * 0.001f));
    const float blockReleaseCoeff = 1.0f - std::exp(-dtSec / std::max(0.001f,  releaseTimeMs_ * 0.001f));

    if (blockEnergy > energyEnvelope_)
        energyEnvelope_ += blockAttackCoeff * (blockEnergy - energyEnvelope_);
    else
        energyEnvelope_ += blockReleaseCoeff * (blockEnergy - energyEnvelope_);

    if (energyEnvelope_ > peakEnergy_)
        peakEnergy_ = energyEnvelope_;
    else
        peakEnergy_ *= 0.9999f;

    peakEnergy_ = std::max(peakEnergy_, 0.001f);

    currentAnalysis_.energy = std::clamp(energyEnvelope_ / peakEnergy_, 0.0f, 1.0f);

    energyHistory_[static_cast<size_t>(energyHistoryIndex_)] = currentAnalysis_.energy;
    energyHistoryIndex_ = (energyHistoryIndex_ + 1) % static_cast<int>(energyHistory_.size());

    float sum = 0.0f;
    for (float v : energyHistory_)
        sum += v;
    currentAnalysis_.smoothedEnergy = sum / static_cast<float>(energyHistory_.size());
}

void AudioAnalyzer::detectOnsets(const float* monoData, int numSamples) noexcept
{
    float blockEnergy = 0.0f;
    for (int i = 0; i < numSamples; ++i)
        blockEnergy += std::fabs(monoData[i]);
    blockEnergy /= static_cast<float>(numSamples);

    const float energyDelta = blockEnergy - prevEnergy_;
    if (!onsetActive_ && energyDelta > onsetThreshold_ && blockEnergy > 0.02f)
    {
        ++onsetCount_;
        onsetActive_ = true;
    }
    else if (onsetActive_ && (energyDelta <= onsetThreshold_ * 0.5f || blockEnergy <= 0.015f))
    {
        onsetActive_ = false;
    }

    prevEnergy_ = prevEnergy_ * 0.9f + blockEnergy * 0.1f;

    if (samplesSinceReset_ > onsetWindowSamples_)
    {
        const float onsetsPerSec = static_cast<float>(onsetCount_) * static_cast<float>(sampleRate_)
                                 / static_cast<float>(onsetWindowSamples_);
        currentAnalysis_.onsetDensity = std::clamp(onsetsPerSec / 8.0f, 0.0f, 1.0f);
        onsetCount_        = onsetCount_ / 4;
        samplesSinceReset_ = 0;
    }
}

void AudioAnalyzer::analyzeSpectrum(const float* monoData, int numSamples) noexcept
{
    float lowSum = 0.0f, midSum = 0.0f, highSum = 0.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        const float sample = monoData[i];
        const float low    = applyLowpass(sample, lowpassState_, lowCutoff_);
        lowSum += std::fabs(low);

        float mid = applyHighpass(sample, bandpassLowState_, lowCutoff_);
        mid = applyLowpass(mid, bandpassHighState_, midCutoff_);
        midSum += std::fabs(mid);

        const float high = applyHighpass(sample, highpassState_, midCutoff_);
        highSum += std::fabs(high);
    }

    const float invN      = 1.0f / static_cast<float>(numSamples);
    const float smoothing = 0.1f;
    lowBandEnergy_  = lowBandEnergy_ * (1.0f - smoothing) + (lowSum * invN) * smoothing;
    midBandEnergy_  = midBandEnergy_ * (1.0f - smoothing) + (midSum * invN) * smoothing;
    highBandEnergy_ = highBandEnergy_ * (1.0f - smoothing) + (highSum * invN) * smoothing;

    const float totalEnergy = lowBandEnergy_ + midBandEnergy_ + highBandEnergy_;
    if (totalEnergy > 0.0001f)
    {
        currentAnalysis_.lowEnergyRatio  = lowBandEnergy_ / totalEnergy;
        currentAnalysis_.midEnergyRatio  = midBandEnergy_ / totalEnergy;
        currentAnalysis_.highEnergyRatio = highBandEnergy_ / totalEnergy;
    }

    float flux = std::fabs(lowBandEnergy_ - prevLowEnergy_)
               + std::fabs(midBandEnergy_ - prevMidEnergy_)
               + std::fabs(highBandEnergy_ - prevHighEnergy_);
    currentAnalysis_.spectralFlux = std::clamp(flux * 10.0f, 0.0f, 1.0f);

    prevLowEnergy_  = lowBandEnergy_;
    prevMidEnergy_  = midBandEnergy_;
    prevHighEnergy_ = highBandEnergy_;
}

void AudioAnalyzer::detectSectionChanges() noexcept
{
    spectralFluxHistory_[static_cast<size_t>(spectralFluxIndex_)] = currentAnalysis_.spectralFlux;
    spectralFluxIndex_ = (spectralFluxIndex_ + 1) % static_cast<int>(spectralFluxHistory_.size());

    float sum = 0.0f;
    for (float v : spectralFluxHistory_)
        sum += v;
    avgSpectralFlux_ = sum / static_cast<float>(spectralFluxHistory_.size());

    float fluxThreshold = avgSpectralFlux_ * (2.5f - fillSensitivity_ * 1.5f);
    fluxThreshold = std::max(fluxThreshold, 0.1f);

    currentAnalysis_.sectionChangeDetected = false;
    currentAnalysis_.suggestFill           = false;

    if (currentAnalysis_.spectralFlux > fluxThreshold
        && samplesSinceLastFill_ > minFillIntervalSamples_)
    {
        if (currentAnalysis_.spectralFlux > 0.3f
            || std::fabs(currentAnalysis_.energy - currentAnalysis_.smoothedEnergy) > 0.2f)
        {
            currentAnalysis_.sectionChangeDetected = true;
            currentAnalysis_.suggestFill           = true;
            samplesSinceLastFill_                  = 0;
        }
    }
}

void AudioAnalyzer::trackBeats(double hostPositionBeats) noexcept
{
    double wrapped = std::fmod(hostPositionBeats, 4.0);
    if (wrapped < 0.0)
        wrapped += 4.0;
    const int currentBeat = std::clamp(static_cast<int>(wrapped), 0, 3);

    if (currentBeat != currentBeatIndex_ && hostPositionBeats > lastBeatPosition_)
    {
        beatEnergies_[static_cast<size_t>(currentBeatIndex_)] = currentAnalysis_.energy;
        currentBeatIndex_ = currentBeat;

        const float beat1Energy   = beatEnergies_[0];
        const float otherBeatsAvg = (beatEnergies_[1] + beatEnergies_[2] + beatEnergies_[3]) / 3.0f;
        if (otherBeatsAvg > 0.01f)
        {
            currentAnalysis_.downbeatStrength = std::clamp(
                (beat1Energy / otherBeatsAvg) - 0.5f, 0.0f, 1.0f);
        }
    }
    lastBeatPosition_ = hostPositionBeats;
}

} // namespace groovemind
