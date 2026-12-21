// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// GrooveExtractor.cpp — Real-time-safe groove extraction implementation.

#include "GrooveExtractor.hpp"

#include <algorithm>
#include <cmath>

namespace groovemind
{

GrooveExtractor::GrooveExtractor()
{
    extractedGroove_.reset();
}

void GrooveExtractor::prepare(double newSampleRate) noexcept
{
    if (newSampleRate > 0.0 && std::isfinite(newSampleRate))
        sampleRate_ = newSampleRate;
    reset();
}

void GrooveExtractor::reset() noexcept
{
    hitHead_  = 0;
    hitCount_ = 0;
    accumulatedTimingOffsets_.fill(0.0f);
    accumulatedVelocities_.fill(0.0f);
    slotHitCounts_.fill(0.0f);
    extractedGroove_.reset();
    barsAnalyzed_     = 0;
    lastBarStartTime_ = 0.0;
    hasBarStart_      = false;
    barLengthSamples_ = 0.0;
}

void GrooveExtractor::setAnalysisWindowBars(int bars) noexcept
{
    analysisWindowBars_ = std::clamp(bars, 1, 16);
}

void GrooveExtractor::setAdaptationRate(float rate) noexcept
{
    adaptationRate_ = std::clamp(rate, 0.0f, 1.0f);
}

void GrooveExtractor::notifyBarStart(double timeInSamples) noexcept
{
    if (hasBarStart_ && timeInSamples > lastBarStartTime_)
    {
        barLengthSamples_ = timeInSamples - lastBarStartTime_;
        ++barsAnalyzed_;
        if (barsAnalyzed_ % 2 == 0)
            updateExtractedGroove();
    }
    lastBarStartTime_ = timeInSamples;
    hasBarStart_      = true;
}

int GrooveExtractor::quantizeToSlot(double timeInSamples, double barStartTime, double bpm) const noexcept
{
    if (bpm <= 0.0)
        return 0;

    const double samplesPerBar = (sampleRate_ / (bpm / 60.0)) * 4.0;
    double positionInBar = std::fmod((timeInSamples - barStartTime) / samplesPerBar, 1.0);
    if (positionInBar < 0.0)
        positionInBar += 1.0;

    const int slot = static_cast<int>(std::round(positionInBar * ExtractedGroove::SLOTS_PER_BAR));
    return slot % ExtractedGroove::SLOTS_PER_BAR;
}

float GrooveExtractor::calculateTimingOffset(double timeInSamples, int slot,
                                             double barStartTime, double bpm) const noexcept
{
    if (bpm <= 0.0)
        return 0.0f;

    const double samplesPerBar  = (sampleRate_ / (bpm / 60.0)) * 4.0;
    const double samplesPerSlot = samplesPerBar / ExtractedGroove::SLOTS_PER_BAR;
    const double gridPosition   = barStartTime + slot * samplesPerSlot;
    double offsetSamples        = timeInSamples - gridPosition;

    if (offsetSamples > samplesPerBar * 0.5)
        offsetSamples -= samplesPerBar;
    if (offsetSamples < -samplesPerBar * 0.5)
        offsetSamples += samplesPerBar;

    const float offsetMs = static_cast<float>(offsetSamples * 1000.0 / sampleRate_);
    return std::clamp(offsetMs, -50.0f, 50.0f);
}

void GrooveExtractor::addTransient(const TransientEvent& event, double currentBpm,
                                   double barStartTimeInSamples) noexcept
{
    if (currentBpm <= 0.0)
        return;

    if (std::isfinite(barStartTimeInSamples))
    {
        lastBarStartTime_ = barStartTimeInSamples;
        hasBarStart_      = true;
    }

    barLengthSamples_ = (sampleRate_ / (currentBpm / 60.0)) * 4.0;

    const int slot = quantizeToSlot(event.timeInSamples, lastBarStartTime_, currentBpm);
    const float timingOffsetMs = calculateTimingOffset(
        event.timeInSamples, slot, lastBarStartTime_, currentBpm);

    recentHits_[hitHead_] = { slot, timingOffsetMs, event.strength, event.instrumentCategory };
    hitHead_ = (hitHead_ + 1) % kMaxHits;
    if (hitCount_ < kMaxHits)
        ++hitCount_;

    accumulatedTimingOffsets_[static_cast<size_t>(slot)] += timingOffsetMs;
    accumulatedVelocities_[static_cast<size_t>(slot)]    += event.strength;
    slotHitCounts_[static_cast<size_t>(slot)]            += 1.0f;
}

void GrooveExtractor::updateExtractedGroove() noexcept
{
    int slotsWithData = 0;
    for (int i = 0; i < ExtractedGroove::SLOTS_PER_BAR; ++i)
    {
        const size_t idx = static_cast<size_t>(i);
        if (slotHitCounts_[idx] > 1e-4f)
        {
            const float newTiming   = accumulatedTimingOffsets_[idx] / slotHitCounts_[idx];
            const float newVelocity = accumulatedVelocities_[idx] / slotHitCounts_[idx];

            extractedGroove_.timingOffsets[idx] =
                extractedGroove_.timingOffsets[idx] * (1.0f - adaptationRate_) + newTiming * adaptationRate_;

            const float velMul = std::clamp(newVelocity * 2.0f, 0.5f, 1.5f);
            extractedGroove_.velocityMultipliers[idx] =
                extractedGroove_.velocityMultipliers[idx] * (1.0f - adaptationRate_) + velMul * adaptationRate_;

            extractedGroove_.confidence[idx] = std::clamp(
                slotHitCounts_[idx] / static_cast<float>(analysisWindowBars_ * 2),
                0.0f, 1.0f);
            ++slotsWithData;
        }
        else
        {
            extractedGroove_.confidence[idx] *= 0.9f;
        }
    }

    extractedGroove_.overallConfidence =
        static_cast<float>(slotsWithData) / static_cast<float>(ExtractedGroove::SLOTS_PER_BAR);
    extractedGroove_.isValid =
        (barsAnalyzed_ >= analysisWindowBars_ / 2) && (extractedGroove_.overallConfidence > 0.3f);

    for (int i = 0; i < ExtractedGroove::SLOTS_PER_BAR; ++i)
    {
        const size_t idx = static_cast<size_t>(i);
        accumulatedTimingOffsets_[idx] *= 0.7f;
        accumulatedVelocities_[idx]    *= 0.7f;
        slotHitCounts_[idx]            *= 0.7f;
    }
}

float GrooveExtractor::getAnalysisProgress() const noexcept
{
    return std::clamp(
        static_cast<float>(barsAnalyzed_) / static_cast<float>(analysisWindowBars_),
        0.0f, 1.0f);
}

//==============================================================================
FollowModeController::FollowModeController() = default;

void FollowModeController::prepare(double newSampleRate, int maxBlockSize)
{
    if (newSampleRate > 0.0 && std::isfinite(newSampleRate))
        sampleRate_ = newSampleRate;
    transientDetector_.prepare(sampleRate_, maxBlockSize);
    tempoTracker_.prepare(sampleRate_);
    grooveExtractor_.prepare(sampleRate_);
    lastTransientCount_ = 0;
    streamSampleCursor_ = 0.0;
    currentBarStart_    = 0.0;
    lastPositionBeats_  = -1.0;
}

void FollowModeController::reset() noexcept
{
    transientDetector_.reset();
    tempoTracker_.reset();
    grooveExtractor_.reset();
    lastTransientCount_ = 0;
    currentBpm_         = 120.0;
    streamSampleCursor_ = 0.0;
    currentBarStart_    = 0.0;
    lastPositionBeats_  = -1.0;
}

void FollowModeController::setSensitivity(float sensitivity) noexcept
{
    transientDetector_.setSensitivity(sensitivity);
}

void FollowModeController::setTempoSource(int source) noexcept
{
    tempoSource_ = std::clamp(source, 0, 1);
}

void FollowModeController::setGrooveAmount(float amount) noexcept
{
    grooveAmount_ = std::clamp(amount, 0.0f, 1.0f);
}

void FollowModeController::updateBarTracking(double hostPositionBeats, double hostBpm) noexcept
{
    if (hostBpm <= 0.0)
        return;

    const double currentBar     = std::floor(hostPositionBeats / 4.0);
    const double lastBar        = std::floor(lastPositionBeats_ / 4.0);
    const double barStartBeats  = currentBar * 4.0;
    const double samplesPerBeat = sampleRate_ / (hostBpm / 60.0);
    const double samplesIntoBar = (hostPositionBeats - barStartBeats) * samplesPerBeat;

    // Keep the sample-to-beat origin synced on every block so mid-bar tempo changes
    // or Follow Mode re-enables immediately map transients to the right slot, while
    // firing bar-completion notifications strictly on bar boundaries/seeks.
    currentBarStart_ = streamSampleCursor_ - samplesIntoBar;

    if (lastPositionBeats_ < 0.0 || currentBar != lastBar || hostPositionBeats < lastPositionBeats_)
        grooveExtractor_.notifyBarStart(currentBarStart_);

    lastPositionBeats_ = hostPositionBeats;
}

void FollowModeController::processAudio(const float* leftChannel, const float* rightChannel,
                                        int numSamples, double hostBpm, double hostPositionBeats) noexcept
{
    if (!followEnabled_ || numSamples <= 0 || leftChannel == nullptr)
    {
        lastTransientCount_ = 0;
        return;
    }

    updateBarTracking(hostPositionBeats, hostBpm);

    if (tempoSource_ == 0)
    {
        const auto est = tempoTracker_.getTempoEstimate();
        if (est.confidence > 0.5f && est.isStable)
        {
            currentBpm_ = est.bpm;
        }
        else
        {
            currentBpm_ = hostBpm;
            tempoTracker_.setTempoHint(hostBpm);
        }
    }
    else
    {
        currentBpm_ = hostBpm;
        tempoTracker_.setTempoHint(hostBpm);
    }

    lastTransientCount_ = transientDetector_.processStereo(
        leftChannel, rightChannel, numSamples,
        lastTransients_.data(), lastTransients_.size());

    // Quantize groove extraction on the same host BPM grid used for currentBarStart_
    // so GrooveExtractor's 16th-note slots align with DrummerEngine's host-grid consumer.
    const double grooveBpm = (hostBpm > 0.0) ? hostBpm : currentBpm_;
    for (size_t i = 0; i < lastTransientCount_; ++i)
    {
        const auto& tr = lastTransients_[i];
        tempoTracker_.addTransient(tr.timeInSamples, tr.strength, tr.instrumentCategory);
        grooveExtractor_.addTransient(tr, grooveBpm, currentBarStart_);
    }

    streamSampleCursor_ += static_cast<double>(numSamples);
}

float FollowModeController::applyGroove(double beatPosition, float originalOffsetMs) const noexcept
{
    if (!followEnabled_ || grooveAmount_ < 0.01f)
        return originalOffsetMs;

    const auto& groove = grooveExtractor_.getExtractedGroove();
    if (!groove.isValid)
        return originalOffsetMs;

    double posInBar = std::fmod(beatPosition, 4.0) / 4.0;
    if (posInBar < 0.0)
        posInBar += 1.0;

    const int slot = std::clamp(
        static_cast<int>(posInBar * ExtractedGroove::SLOTS_PER_BAR),
        0, ExtractedGroove::SLOTS_PER_BAR - 1);

    return originalOffsetMs
         + groove.timingOffsets[static_cast<size_t>(slot)]
         * grooveAmount_
         * groove.confidence[static_cast<size_t>(slot)];
}

float FollowModeController::applyGrooveVelocity(double beatPosition, float originalVelocity) const noexcept
{
    if (!followEnabled_ || grooveAmount_ < 0.01f)
        return originalVelocity;

    const auto& groove = grooveExtractor_.getExtractedGroove();
    if (!groove.isValid)
        return originalVelocity;

    double posInBar = std::fmod(beatPosition, 4.0) / 4.0;
    if (posInBar < 0.0)
        posInBar += 1.0;

    const int slot = std::clamp(
        static_cast<int>(posInBar * ExtractedGroove::SLOTS_PER_BAR),
        0, ExtractedGroove::SLOTS_PER_BAR - 1);

    const float mult = groove.velocityMultipliers[static_cast<size_t>(slot)];
    const float conf = groove.confidence[static_cast<size_t>(slot)];
    const float eff  = 1.0f + (mult - 1.0f) * grooveAmount_ * conf;
    return originalVelocity * eff;
}

} // namespace groovemind
