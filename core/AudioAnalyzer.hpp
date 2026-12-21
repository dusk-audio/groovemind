// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// AudioAnalyzer.hpp — Framework-free, real-time-safe Follow Mode audio analyzer.

#pragma once

#include <array>
#include <vector>

namespace groovemind
{

struct AudioAnalysisResult
{
    float energy                = 0.0f;
    float smoothedEnergy        = 0.0f;
    float onsetDensity          = 0.0f;
    float spectralFlux          = 0.0f;
    float lowEnergyRatio        = 0.0f;
    float midEnergyRatio        = 0.0f;
    float highEnergyRatio       = 0.0f;
    float downbeatStrength      = 0.0f;
    bool  sectionChangeDetected = false;
    bool  suggestFill           = false;
    bool  isActive              = false;
    float confidence            = 0.0f;
};

class AudioAnalyzer
{
public:
    AudioAnalyzer();
    ~AudioAnalyzer() = default;

    AudioAnalyzer(const AudioAnalyzer&) = delete;
    AudioAnalyzer& operator=(const AudioAnalyzer&) = delete;

    void prepare(double sampleRate, int maxBlockSize);
    void reset() noexcept;

    void processBlock(const float* leftChannel, const float* rightChannel,
                      int numSamples, double hostBpm, double hostPositionBeats) noexcept;

    const AudioAnalysisResult& getAnalysis() const noexcept { return currentAnalysis_; }

    void setSensitivity(float sensitivity) noexcept;
    void setEnergySmoothing(float timeMs) noexcept;
    void setFillSensitivity(float sensitivity) noexcept;

private:
    static constexpr int kFallbackChunkSize = 256;

    void  updateEnergyFollower(const float* monoData, int numSamples) noexcept;
    void  detectOnsets(const float* monoData, int numSamples) noexcept;
    void  analyzeSpectrum(const float* monoData, int numSamples) noexcept;
    void  updateFilterCoefficients() noexcept;
    void  detectSectionChanges() noexcept;
    void  trackBeats(double hostPositionBeats) noexcept;

    static float applyLowpass(float input, float& state, float coeff) noexcept
    {
        state += coeff * (input - state);
        return state;
    }

    static float applyHighpass(float input, float& state, float coeff) noexcept
    {
        state += coeff * (input - state);
        return input - state;
    }

    double sampleRate_ = 44100.0;
    int    blockSize_  = 512;

    AudioAnalysisResult currentAnalysis_;

    float sensitivity_     = 0.5f;
    float fillSensitivity_ = 0.5f;

    // Preallocated mono sum buffer (sized in prepare(); never resized in processBlock()).
    std::vector<float> monoBuffer_;

    // Energy follower
    float                energyEnvelope_     = 0.0f;
    float                attackTimeMs_       = 5.0f;
    float                releaseTimeMs_      = 100.0f;
    float                energyAttackCoeff_  = 0.0f;
    float                energyReleaseCoeff_ = 0.0f;
    float                peakEnergy_         = 0.001f;
    std::array<float, 64> energyHistory_{};
    int                  energyHistoryIndex_ = 0;

    // Onset detection
    float prevEnergy_         = 0.0f;
    float onsetThreshold_     = 0.1f;
    bool  onsetActive_        = false;
    int   onsetCount_         = 0;
    int   samplesSinceReset_  = 0;
    int   totalWarmupSamples_ = 0;
    int   onsetWindowSamples_ = 88200;

    // 3-band spectral analysis
    float lowpassState_      = 0.0f;
    float bandpassLowState_  = 0.0f;
    float bandpassHighState_ = 0.0f;
    float highpassState_     = 0.0f;

    float lowCutoff_  = 0.0f;
    float midCutoff_  = 0.0f;
    float highCutoff_ = 0.0f;

    float lowBandEnergy_  = 0.0f;
    float midBandEnergy_  = 0.0f;
    float highBandEnergy_ = 0.0f;

    float prevLowEnergy_  = 0.0f;
    float prevMidEnergy_  = 0.0f;
    float prevHighEnergy_ = 0.0f;

    // Section / fill detection
    std::array<float, 32> spectralFluxHistory_{};
    int   spectralFluxIndex_      = 0;
    float avgSpectralFlux_        = 0.0f;
    int   samplesSinceLastFill_   = 0;
    int   minFillIntervalSamples_ = 176400;

    // Beat / accent tracking
    double               lastBeatPosition_ = 0.0;
    std::array<float, 4> beatEnergies_{};
    int                  currentBeatIndex_ = 0;
};

} // namespace groovemind
