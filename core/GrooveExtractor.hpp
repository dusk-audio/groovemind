// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// GrooveExtractor.hpp — Framework-free, real-time-safe groove template
// extractor and FollowModeController.

#pragma once

#include "TempoTracker.hpp"
#include "TransientDetector.hpp"

#include <array>
#include <cstddef>

namespace groovemind
{

struct ExtractedGroove
{
    static constexpr int SLOTS_PER_BAR = 16;

    std::array<float, SLOTS_PER_BAR> timingOffsets{};
    std::array<float, SLOTS_PER_BAR> velocityMultipliers{};
    std::array<float, SLOTS_PER_BAR> confidence{};
    float                            overallConfidence = 0.0f;
    bool                             isValid           = false;

    void reset() noexcept
    {
        timingOffsets.fill(0.0f);
        velocityMultipliers.fill(1.0f);
        confidence.fill(0.0f);
        overallConfidence = 0.0f;
        isValid           = false;
    }
};

class GrooveExtractor
{
public:
    GrooveExtractor();
    ~GrooveExtractor() = default;

    GrooveExtractor(const GrooveExtractor&) = delete;
    GrooveExtractor& operator=(const GrooveExtractor&) = delete;

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;

    void addTransient(const TransientEvent& event, double currentBpm,
                      double barStartTimeInSamples) noexcept;
    void notifyBarStart(double timeInSamples) noexcept;

    const ExtractedGroove& getExtractedGroove() const noexcept { return extractedGroove_; }

    void  setAnalysisWindowBars(int bars) noexcept;
    void  setAdaptationRate(float rate) noexcept;
    float getAnalysisProgress() const noexcept;

private:
    struct GrooveHit
    {
        int   slotIndex          = 0;
        float timingOffsetMs     = 0.0f;
        float normalizedStrength = 0.0f;
        int   instrumentCategory = 0;
    };

    static constexpr size_t kMaxHits = 256;

    int   quantizeToSlot(double timeInSamples, double barStartTime, double bpm) const noexcept;
    float calculateTimingOffset(double timeInSamples, int slot,
                                double barStartTime, double bpm) const noexcept;
    void  updateExtractedGroove() noexcept;

    double sampleRate_         = 44100.0;
    int    analysisWindowBars_ = 4;
    float  adaptationRate_     = 0.3f;
    double lastBarStartTime_   = 0.0;
    bool   hasBarStart_        = false;
    double barLengthSamples_   = 0.0;
    int    barsAnalyzed_       = 0;

    std::array<GrooveHit, kMaxHits> recentHits_{};
    size_t                          hitHead_  = 0;
    size_t                          hitCount_ = 0;

    std::array<float, ExtractedGroove::SLOTS_PER_BAR> accumulatedTimingOffsets_{};
    std::array<float, ExtractedGroove::SLOTS_PER_BAR> accumulatedVelocities_{};
    std::array<float, ExtractedGroove::SLOTS_PER_BAR> slotHitCounts_{};

    ExtractedGroove extractedGroove_;
};

class FollowModeController
{
public:
    FollowModeController();
    ~FollowModeController() = default;

    FollowModeController(const FollowModeController&) = delete;
    FollowModeController& operator=(const FollowModeController&) = delete;

    void prepare(double sampleRate, int maxBlockSize);
    void reset() noexcept;

    void processAudio(const float* leftChannel, const float* rightChannel,
                      int numSamples, double hostBpm, double hostPositionBeats) noexcept;

    void setEnabled(bool enabled) noexcept { followEnabled_ = enabled; }
    bool isEnabled() const noexcept        { return followEnabled_; }

    const ExtractedGroove& getExtractedGroove() const noexcept { return grooveExtractor_.getExtractedGroove(); }
    TempoEstimate          getTempoEstimate() const noexcept   { return tempoTracker_.getTempoEstimate(); }
    size_t                 getLastTransientCount() const noexcept { return lastTransientCount_; }
    const TransientEvent*  getLastTransients() const noexcept  { return lastTransients_.data(); }

    void setSensitivity(float sensitivity) noexcept;
    void setTempoSource(int source) noexcept;
    void setGrooveAmount(float amount) noexcept;

    float applyGroove(double beatPosition, float originalOffsetMs) const noexcept;
    float applyGrooveVelocity(double beatPosition, float originalVelocity) const noexcept;

private:
    void updateBarTracking(double hostPositionBeats, double hostBpm) noexcept;

    TransientDetector transientDetector_;
    TempoTracker      tempoTracker_;
    GrooveExtractor   grooveExtractor_;

    bool   followEnabled_     = false;
    int    tempoSource_       = 0;
    float  grooveAmount_      = 0.7f;
    double sampleRate_         = 44100.0;
    double currentBpm_         = 120.0;
    double streamSampleCursor_ = 0.0;
    double currentBarStart_    = 0.0;
    double lastPositionBeats_  = -1.0;

    std::array<TransientEvent, TransientDetector::kMaxEventsPerBlock> lastTransients_{};
    size_t                                                            lastTransientCount_ = 0;
};

} // namespace groovemind
