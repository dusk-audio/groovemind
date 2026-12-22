// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// TempoTracker.cpp — Real-time-safe tempo tracker implementation.

#include "TempoTracker.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace groovemind
{

TempoTracker::TempoTracker()
{
    beatPeriodSamples_ = sampleRate_ * 60.0 / estimatedBpm_;
}

void TempoTracker::prepare(double newSampleRate) noexcept
{
    if (newSampleRate > 0.0 && std::isfinite(newSampleRate))
        sampleRate_ = newSampleRate;
    beatPeriodSamples_ = sampleRate_ * 60.0 / estimatedBpm_;
    reset();
}

void TempoTracker::reset() noexcept
{
    transientTimes_.fill(0.0);
    transientStrengths_.fill(0.0f);
    transientCount_ = 0;
    transientHead_  = 0;

    recentIOIs_.fill(0.0);
    ioiCount_ = 0;
    ioiHead_  = 0;

    tempoHistogram_.fill(0.0f);

    estimatedBpm_      = hasTempoHint_ ? tempoHint_ : 120.0;
    confidence_        = 0.0f;
    lastBeatTime_      = 0.0;
    hasBeatAnchor_     = false;
    beatPeriodSamples_ = sampleRate_ * 60.0 / estimatedBpm_;
    stableFrameCount_  = 0;
    previousBpm_       = estimatedBpm_;
}

void TempoTracker::setTempoRange(double newMinBpm, double newMaxBpm) noexcept
{
    minBpm_ = std::clamp(newMinBpm, 30.0, 300.0);
    maxBpm_ = std::clamp(newMaxBpm, 30.0, 300.0);
    if (maxBpm_ < minBpm_)
        std::swap(minBpm_, maxBpm_);
}

void TempoTracker::setAdaptationRate(float rate) noexcept
{
    adaptationRate_ = std::clamp(rate, 0.0f, 1.0f);
}

void TempoTracker::setTempoHint(double bpm) noexcept
{
    if (!std::isfinite(bpm))
        return;
    tempoHint_    = std::clamp(bpm, minBpm_, maxBpm_);
    hasTempoHint_ = true;

    if (confidence_ < 0.3f)
    {
        estimatedBpm_      = tempoHint_;
        beatPeriodSamples_ = sampleRate_ * 60.0 / estimatedBpm_;
    }
}

void TempoTracker::clearTempoHint() noexcept
{
    hasTempoHint_ = false;
}

void TempoTracker::addTransient(double timeInSamples, float strength, int /*instrumentCategory*/) noexcept
{
    const size_t prevCount = transientCount_;
    const size_t prevHead  = transientHead_;

    transientTimes_[transientHead_]     = timeInSamples;
    transientStrengths_[transientHead_] = strength;
    transientHead_ = (transientHead_ + 1) % kMaxTransients;
    if (transientCount_ < kMaxTransients)
        ++transientCount_;

    auto recordIoi = [this](double ioiSamples, float weight, bool addToRing) noexcept
    {
        if (addToRing)
        {
            recentIOIs_[ioiHead_] = ioiSamples;
            ioiHead_ = (ioiHead_ + 1) % kMaxIOIs;
            if (ioiCount_ < kMaxIOIs)
                ++ioiCount_;
        }

        const int bin = ioiToHistogramBin(ioiSamples);
        if (bin >= 0 && bin < kHistogramSize)
        {
            tempoHistogram_[static_cast<size_t>(bin)] += weight;
            const int halfBin   = ioiToHistogramBin(ioiSamples * 0.5);
            const int doubleBin = ioiToHistogramBin(ioiSamples * 2.0);
            if (halfBin >= 0 && halfBin < kHistogramSize)
                tempoHistogram_[static_cast<size_t>(halfBin)] += weight * 0.3f;
            if (doubleBin >= 0 && doubleBin < kHistogramSize)
                tempoHistogram_[static_cast<size_t>(doubleBin)] += weight * 0.3f;
        }
    };

    // Scan up to 8 prior onsets so dense subdivisions (e.g. 16th notes < 200 ms)
    // and flams still contribute valid beat-range inter-onset intervals.
    constexpr size_t kMaxLookback = 8;
    const size_t lookback = std::min(prevCount, kMaxLookback);
    int recordedInRange = 0;

    for (size_t lag = 1; lag <= lookback; ++lag)
    {
        const size_t idx          = (prevHead + kMaxTransients - lag) % kMaxTransients;
        const double ioi          = timeInSamples - transientTimes_[idx];
        const double ioiMs        = ioi * 1000.0 / sampleRate_;
        const float  prevStrength = std::max(0.25f, transientStrengths_[idx]);
        const float  pairWeight   = std::max(0.05f, strength) * prevStrength;

        if (ioiMs <= 0.0)
            continue;

        if (ioiMs < kHistogramMinPeriodMs)
        {
            // Fold periodic fast subdivisions (50..200 ms, e.g. 16ths) by powers of 2
            // into the histogram beat window while ignoring <50 ms flams/grace notes.
            if (lag == 1 && ioiMs >= 50.0)
            {
                double foldedIoi = ioi;
                while (foldedIoi * 1000.0 / sampleRate_ < kHistogramMinPeriodMs)
                    foldedIoi *= 2.0;
                if (foldedIoi * 1000.0 / sampleRate_ <= kHistogramMaxPeriodMs)
                {
                    recordIoi(foldedIoi, pairWeight, true);
                    ++recordedInRange;
                }
            }
            continue;
        }

        if (ioiMs > kHistogramMaxPeriodMs)
            break;

        const float lagDecay = (recordedInRange == 0) ? 1.0f : 0.45f;
        recordIoi(ioi, pairWeight * lagDecay, recordedInRange == 0);
        ++recordedInRange;
        if (recordedInRange >= 2)
            break;
    }

    for (float& bin : tempoHistogram_)
        bin *= 0.98f;

    updateTempoEstimate();

    // Anchor and phase-lock lastBeatTime_ directly to observed onset times rather
    // than snapping to an integer grid starting at sample 0.
    if (confidence_ > 0.3f && beatPeriodSamples_ > 0.0)
    {
        if (!hasBeatAnchor_)
        {
            lastBeatTime_  = timeInSamples;
            hasBeatAnchor_ = true;
        }
        else
        {
            const double beatsFromAnchor = (timeInSamples - lastBeatTime_) / beatPeriodSamples_;
            const double nearestBeatTime = lastBeatTime_ + std::round(beatsFromAnchor) * beatPeriodSamples_;
            const double phaseError      = timeInSamples - nearestBeatTime;
            if (std::fabs(phaseError) <= 0.35 * beatPeriodSamples_)
            {
                const double phaseAlpha = std::clamp(static_cast<double>(adaptationRate_) * std::max(0.25, static_cast<double>(strength)), 0.1, 0.5);
                lastBeatTime_ = nearestBeatTime + phaseAlpha * phaseError;
            }
        }
    }
}

int TempoTracker::ioiToHistogramBin(double ioiSamples) const noexcept
{
    const double ioiMs = ioiSamples * 1000.0 / sampleRate_;
    if (ioiMs < kHistogramMinPeriodMs || ioiMs > kHistogramMaxPeriodMs)
        return -1;

    const double logMin = std::log(kHistogramMinPeriodMs);
    const double logMax = std::log(kHistogramMaxPeriodMs);
    const double normalized = (std::log(ioiMs) - logMin) / (logMax - logMin);
    return std::clamp(static_cast<int>(normalized * (kHistogramSize - 1)), 0, kHistogramSize - 1);
}

double TempoTracker::findDominantPeriod() const noexcept
{
    int   peakBin   = 0;
    float peakValue = 0.0f;
    for (int i = 0; i < kHistogramSize; ++i)
    {
        if (tempoHistogram_[static_cast<size_t>(i)] > peakValue)
        {
            peakValue = tempoHistogram_[static_cast<size_t>(i)];
            peakBin   = i;
        }
    }
    if (peakValue < 0.1f)
        return 0.0;

    const double logMin     = std::log(kHistogramMinPeriodMs);
    const double logMax     = std::log(kHistogramMaxPeriodMs);
    const double normalized = static_cast<double>(peakBin) / (kHistogramSize - 1);
    return std::exp(logMin + normalized * (logMax - logMin));
}

double TempoTracker::correctOctaveError(double rawBpm) const noexcept
{
    if (hasTempoHint_ && tempoHint_ > 0.0)
    {
        // Choose the octave (power-of-two multiple) nearest the host tempo hint.
        // The generic 80-160 BPM preference below must not run when a hint exists:
        // it would halve a legitimate 180 BPM estimate to 90 BPM.
        // The clamped raw tempo is no octave of what was heard, so it is only the fallback
        // for when no octave lies in range and never competes with one that does.
        double best = std::clamp(rawBpm, minBpm_, maxBpm_);
        double bestDist = std::numeric_limits<double>::infinity();
        for (int oct = -4; oct <= 4; ++oct)
        {
            const double cand = rawBpm * std::pow(2.0, oct);
            if (cand < minBpm_ || cand > maxBpm_)
                continue;
            const double dist = std::abs(cand - tempoHint_);
            if (dist < bestDist)
            {
                best = cand;
                bestDist = dist;
            }
        }
        return best;
    }

    double adjustedBpm = rawBpm;
    while (adjustedBpm > 160.0 && adjustedBpm * 0.5 >= minBpm_)
        adjustedBpm *= 0.5;
    while (adjustedBpm < 80.0 && adjustedBpm * 2.0 <= maxBpm_)
        adjustedBpm *= 2.0;
    return adjustedBpm;
}

void TempoTracker::updateTempoEstimate() noexcept
{
    if (ioiCount_ < 4)
    {
        confidence_ = 0.0f;
        return;
    }

    const double dominantPeriodMs = findDominantPeriod();
    if (dominantPeriodMs < kHistogramMinPeriodMs)
    {
        confidence_ = 0.0f;
        return;
    }

    const double rawBpm       = periodMsToBpm(dominantPeriodMs);
    const double correctedBpm = std::clamp(correctOctaveError(rawBpm), minBpm_, maxBpm_);

    float peakStrength  = 0.0f;
    float totalStrength = 0.0f;
    for (float bin : tempoHistogram_)
    {
        if (bin > peakStrength)
            peakStrength = bin;
        totalStrength += bin;
    }

    confidence_ = (totalStrength > 0.01f) ? (peakStrength / totalStrength) : 0.0f;
    confidence_ = std::clamp(confidence_ * 3.0f, 0.0f, 1.0f);

    if (confidence_ > 0.3f)
    {
        const double smoothingFactor = static_cast<double>(adaptationRate_ * confidence_);
        estimatedBpm_      = estimatedBpm_ + smoothingFactor * (correctedBpm - estimatedBpm_);
        beatPeriodSamples_ = sampleRate_ * 60.0 / estimatedBpm_;
    }

    if (std::fabs(estimatedBpm_ - previousBpm_) < 2.0)
        ++stableFrameCount_;
    else
        stableFrameCount_ = 0;

    previousBpm_ = estimatedBpm_;
}

TempoEstimate TempoTracker::getTempoEstimate() const noexcept
{
    TempoEstimate result;
    result.bpm        = estimatedBpm_;
    result.confidence = confidence_;
    result.isStable   = (stableFrameCount_ >= kStableThreshold);
    return result;
}

float TempoTracker::getBeatPhase(double currentTimeInSamples) const noexcept
{
    if (beatPeriodSamples_ <= 0.0)
        return 0.0f;
    double phase = std::fmod(currentTimeInSamples - lastBeatTime_, beatPeriodSamples_) / beatPeriodSamples_;
    if (phase < 0.0)
        phase += 1.0;
    return static_cast<float>(phase);
}

} // namespace groovemind
