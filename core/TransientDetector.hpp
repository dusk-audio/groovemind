// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// TransientDetector.hpp — Framework-free, real-time-safe drum onset detector.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace groovemind
{

struct TransientEvent
{
    double timeInSamples      = 0.0;
    float  strength           = 0.0f;
    int    instrumentCategory = -1; // 0=kick, 1=snare, 2=hihat, 3=tom, 4=cymbal, 5=other
    float  lowEnergy          = 0.0f;
    float  midEnergy          = 0.0f;
    float  highEnergy         = 0.0f;
};

class TransientDetector
{
public:
    static constexpr size_t kMaxEventsPerBlock = 64;

    TransientDetector();
    ~TransientDetector() = default;

    TransientDetector(const TransientDetector&) = delete;
    TransientDetector& operator=(const TransientDetector&) = delete;

    void prepare(double sampleRate, int maxBlockSize);
    void reset() noexcept;

    // Writes detected events into outEvents (up to maxEvents) and returns count.
    // An event is reported once its ~2 ms attack peak is known, which may be a later call
    // than the one holding the onset; timeInSamples is always the onset itself.
    size_t process(const float* audioData, int numSamples,
                   TransientEvent* outEvents, size_t maxEvents) noexcept;

    size_t processStereo(const float* leftChannel, const float* rightChannel,
                         int numSamples,
                         TransientEvent* outEvents, size_t maxEvents) noexcept;

    void setSensitivity(float sensitivity) noexcept;
    void setThreshold(float threshold) noexcept;
    void setHoldTime(float holdTimeMs) noexcept;

    float getCurrentEnvelope() const noexcept { return envelope_; }
    bool  isDetecting() const noexcept        { return inTransient_; }

private:
    static constexpr int kNumBands = 3;

    int  classifyInstrument(float lowEnergy, float midEnergy, float highEnergy) const noexcept;
    void updateFilterCoefficients() noexcept;

    static float applyLowpass(float input, float& state, float coeff) noexcept
    {
        state = state + coeff * (input - state);
        return state;
    }

    static float applyHighpass(float input, float& state, float coeff) noexcept
    {
        const float lp = applyLowpass(input, state, coeff);
        return input - lp;
    }

    double sampleRate_      = 44100.0;
    float  sensitivity_     = 0.5f;
    float  threshold_       = 0.2f;
    float  holdTimeMs_      = 30.0f;
    int    holdTimeSamples_ = 1323;

    float   envelope_              = 0.0f;
    float   attackCoeff_           = 0.0f;
    float   releaseCoeff_          = 0.0f;
    float   previousEnvelope_      = 0.0f;
    float   envelopeDelta_         = 0.0f;
    bool    inTransient_           = false;
    int     holdCounter_           = 0;
    int64_t totalSamplesProcessed_ = 0;

    // Onset whose attack peak is still being measured (strength holds the running peak).
    // Kept across process() calls so block boundaries cannot change the result.
    TransientEvent pendingOnset_{};
    int            peakSamplesLeft_ = 0;

    std::array<float, kNumBands> bandEnergies_{};
    std::array<float, kNumBands> prevBandEnergies_{};

    float lowpassState_      = 0.0f;
    float bandpassLowState_  = 0.0f;
    float bandpassHighState_ = 0.0f;
    float highpassState_     = 0.0f;

    float lowCutoff_  = 0.0f;
    float midCutoff_  = 0.0f;
    float highCutoff_ = 0.0f;

    std::vector<float> monoBuffer_;
};

} // namespace groovemind
