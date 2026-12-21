// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// TempoTracker.hpp — Framework-free, real-time-safe IOI histogram tempo tracker.

#pragma once

#include <array>
#include <cstddef>

namespace groovemind
{

struct TempoEstimate
{
    double bpm        = 120.0;
    float  confidence = 0.0f;
    bool   isStable   = false;
};

class TempoTracker
{
public:
    TempoTracker();
    ~TempoTracker() = default;

    TempoTracker(const TempoTracker&) = delete;
    TempoTracker& operator=(const TempoTracker&) = delete;

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;

    void addTransient(double timeInSamples, float strength, int instrumentCategory) noexcept;

    TempoEstimate getTempoEstimate() const noexcept;
    float         getBeatPhase(double currentTimeInSamples) const noexcept;

    void setTempoRange(double minBpm, double maxBpm) noexcept;
    void setAdaptationRate(float rate) noexcept;
    void setTempoHint(double bpm) noexcept;
    void clearTempoHint() noexcept;

private:
    static constexpr size_t kMaxTransients         = 64;
    static constexpr size_t kMaxIOIs               = 128;
    static constexpr int    kHistogramSize         = 256;
    static constexpr double kHistogramMinPeriodMs  = 200.0;
    static constexpr double kHistogramMaxPeriodMs  = 1500.0;
    static constexpr int    kStableThreshold       = 8;

    static double periodMsToBpm(double periodMs) noexcept { return 60000.0 / periodMs; }

    int    ioiToHistogramBin(double ioiSamples) const noexcept;
    double findDominantPeriod() const noexcept;
    void   updateTempoEstimate() noexcept;
    double correctOctaveError(double rawBpm) const noexcept;

    double sampleRate_    = 44100.0;
    double minBpm_        = 60.0;
    double maxBpm_        = 200.0;
    double tempoHint_     = 0.0;
    bool   hasTempoHint_  = false;

    std::array<double, kMaxTransients> transientTimes_{};
    std::array<float, kMaxTransients>  transientStrengths_{};
    size_t                             transientCount_ = 0;
    size_t                             transientHead_  = 0;

    std::array<double, kMaxIOIs> recentIOIs_{};
    size_t                       ioiCount_ = 0;
    size_t                       ioiHead_  = 0;

    std::array<float, kHistogramSize> tempoHistogram_{};

    double estimatedBpm_      = 120.0;
    float  confidence_        = 0.0f;
    double lastBeatTime_      = 0.0;
    bool   hasBeatAnchor_     = false;
    double beatPeriodSamples_ = 22050.0;

    int    stableFrameCount_ = 0;
    double previousBpm_      = 120.0;
    float  adaptationRate_   = 0.3f;
};

} // namespace groovemind
