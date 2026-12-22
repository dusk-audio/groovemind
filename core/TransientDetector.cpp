// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// TransientDetector.cpp — Real-time-safe transient detection implementation.

#include "TransientDetector.hpp"

#include <algorithm>
#include <cmath>

namespace groovemind
{

namespace
{
    constexpr double kTwoPi = 6.28318530717958647692;
}

TransientDetector::TransientDetector()
{
    prepare(44100.0, 512);
}

void TransientDetector::prepare(double newSampleRate, int maxBlockSize)
{
    if (newSampleRate > 0.0 && std::isfinite(newSampleRate))
        sampleRate_ = newSampleRate;

    const float attackTimeMs  = 1.0f;
    const float releaseTimeMs = 50.0f;
    attackCoeff_  = 1.0f - std::exp(-1.0f / (static_cast<float>(sampleRate_) * attackTimeMs * 0.001f));
    releaseCoeff_ = 1.0f - std::exp(-1.0f / (static_cast<float>(sampleRate_) * releaseTimeMs * 0.001f));

    holdTimeSamples_ = static_cast<int>(holdTimeMs_ * 0.001f * static_cast<float>(sampleRate_));
    monoBuffer_.assign(static_cast<size_t>(std::max(64, maxBlockSize)), 0.0f);

    updateFilterCoefficients();
    reset();
}

void TransientDetector::reset() noexcept
{
    envelope_              = 0.0f;
    previousEnvelope_      = 0.0f;
    envelopeDelta_         = 0.0f;
    inTransient_           = false;
    holdCounter_           = 0;
    totalSamplesProcessed_ = 0;
    peakSamplesLeft_       = 0;

    bandEnergies_.fill(0.0f);
    prevBandEnergies_.fill(0.0f);

    lowpassState_      = 0.0f;
    bandpassLowState_  = 0.0f;
    bandpassHighState_ = 0.0f;
    highpassState_     = 0.0f;
}

void TransientDetector::updateFilterCoefficients() noexcept
{
    const float twoPiOverSr = static_cast<float>(kTwoPi / sampleRate_);
    lowCutoff_  = 1.0f - std::exp(-200.0f * twoPiOverSr);
    midCutoff_  = 1.0f - std::exp(-2000.0f * twoPiOverSr);
    highCutoff_ = 1.0f - std::exp(-8000.0f * twoPiOverSr);
}

void TransientDetector::setSensitivity(float newSensitivity) noexcept
{
    sensitivity_ = std::clamp(newSensitivity, 0.0f, 1.0f);
}

void TransientDetector::setThreshold(float newThreshold) noexcept
{
    threshold_ = std::clamp(newThreshold, 0.0f, 1.0f);
}

void TransientDetector::setHoldTime(float newHoldTimeMs) noexcept
{
    holdTimeMs_      = std::clamp(newHoldTimeMs, 10.0f, 200.0f);
    holdTimeSamples_ = static_cast<int>(holdTimeMs_ * 0.001f * static_cast<float>(sampleRate_));
}

size_t TransientDetector::processStereo(const float* leftChannel, const float* rightChannel,
                                        int numSamples,
                                        TransientEvent* outEvents, size_t maxEvents) noexcept
{
    if (numSamples <= 0 || leftChannel == nullptr)
        return 0;

    const float* right = rightChannel != nullptr ? rightChannel : leftChannel;
    size_t totalFound = 0;
    int offset = 0;
    std::array<float, 256> fallback{};

    while (offset < numSamples)
    {
        float* dst = !monoBuffer_.empty() ? monoBuffer_.data() : fallback.data();
        const int cap = !monoBuffer_.empty() ? static_cast<int>(monoBuffer_.size())
                                             : static_cast<int>(fallback.size());
        const int chunk = std::min(numSamples - offset, cap);
        for (int i = 0; i < chunk; ++i)
            dst[i] = (leftChannel[offset + i] + right[offset + i]) * 0.5f;

        const size_t remaining = (outEvents != nullptr && totalFound < maxEvents)
                                     ? (maxEvents - totalFound) : 0;
        totalFound += process(dst, chunk,
                              remaining > 0 ? (outEvents + totalFound) : nullptr,
                              remaining);
        offset += chunk;
    }
    return totalFound;
}

size_t TransientDetector::process(const float* audioData, int numSamples,
                                  TransientEvent* outEvents, size_t maxEvents) noexcept
{
    if (numSamples <= 0 || audioData == nullptr)
        return 0;

    size_t found = 0;
    const float effectiveThreshold = threshold_ * (1.0f - sensitivity_ * 0.8f);
    // Scale slope threshold with attackCoeff_ (sample-rate independent) so normalized
    // [-1, 1] transients trigger reliably from 44.1 kHz through 192 kHz.
    const float minDelta           = attackCoeff_ * 0.25f * (1.0f - sensitivity_ * 0.85f);

    for (int i = 0; i < numSamples; ++i)
    {
        const float sample    = audioData[i];
        const float absSample = std::fabs(sample);

        if (absSample > envelope_)
            envelope_ += attackCoeff_ * (absSample - envelope_);
        else
            envelope_ += releaseCoeff_ * (absSample - envelope_);

        envelopeDelta_ = envelope_ - previousEnvelope_;

        const float lowBand  = applyLowpass(sample, lowpassState_, lowCutoff_);
        const float midBand  = applyHighpass(sample, bandpassLowState_, lowCutoff_)
                             - applyHighpass(sample, bandpassHighState_, midCutoff_);
        const float highBand = applyHighpass(sample, highpassState_, highCutoff_);

        bandEnergies_[0] = bandEnergies_[0] * 0.99f + std::fabs(lowBand) * 0.01f;
        bandEnergies_[1] = bandEnergies_[1] * 0.99f + std::fabs(midBand) * 0.01f;
        bandEnergies_[2] = bandEnergies_[2] * 0.99f + std::fabs(highBand) * 0.01f;

        if (holdCounter_ > 0)
            --holdCounter_;

        // Report the last onset once its attack window ends. The hold time is longer than
        // the window, so a new onset can never overwrite one still being measured.
        if (peakSamplesLeft_ > 0)
        {
            pendingOnset_.strength = std::max(pendingOnset_.strength, absSample);
            if (--peakSamplesLeft_ == 0 && outEvents != nullptr && found < maxEvents)
            {
                pendingOnset_.strength = std::clamp(pendingOnset_.strength, 0.0f, 1.0f);
                outEvents[found++] = pendingOnset_;
            }
        }

        if (!inTransient_ && holdCounter_ == 0)
        {
            if (envelopeDelta_ > minDelta && envelope_ > effectiveThreshold)
            {
                inTransient_ = true;
                holdCounter_ = holdTimeSamples_;

                // Measure attack peak over a short window from onset detection so
                // strength distinguishes quiet vs loud attacks instead of reflecting
                // only the threshold crossing amplitude.
                pendingOnset_.timeInSamples      = static_cast<double>(totalSamplesProcessed_ + i);
                pendingOnset_.strength           = std::max(envelope_, absSample);
                pendingOnset_.lowEnergy          = bandEnergies_[0];
                pendingOnset_.midEnergy          = bandEnergies_[1];
                pendingOnset_.highEnergy         = bandEnergies_[2];
                pendingOnset_.instrumentCategory = classifyInstrument(
                    bandEnergies_[0], bandEnergies_[1], bandEnergies_[2]);
                peakSamplesLeft_ = std::max(16, static_cast<int>(sampleRate_ * 0.002)) - 1;
            }
        }

        if (inTransient_ && envelopeDelta_ < 0.0f)
            inTransient_ = false;

        previousEnvelope_ = envelope_;
        prevBandEnergies_ = bandEnergies_;
    }

    totalSamplesProcessed_ += numSamples;
    return found;
}

int TransientDetector::classifyInstrument(float lowEnergy, float midEnergy, float highEnergy) const noexcept
{
    const float totalEnergy = lowEnergy + midEnergy + highEnergy;
    if (totalEnergy < 0.0001f)
        return 5;

    const float lowRatio  = lowEnergy / totalEnergy;
    const float midRatio  = midEnergy / totalEnergy;
    const float highRatio = highEnergy / totalEnergy;

    if (lowRatio > 0.6f)                      return 0; // Kick
    if (highRatio > 0.5f)                     return 2; // Hi-hat
    if (midRatio > 0.3f && highRatio > 0.2f)  return 1; // Snare
    if (lowRatio > 0.3f && midRatio > 0.3f)   return 3; // Tom
    if (highRatio > 0.4f)                     return 4; // Cymbal
    return 5;
}

} // namespace groovemind
