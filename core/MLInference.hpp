// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// MLInference.hpp — Framework-free, real-time-safe neural network inference
// for GrooveMind (humanizer MLP, style classifier MLP, and GMD timing stats).
//
// Model weights are loaded off the audio thread from PyTorch-exported JSON;
// all predict() paths use fixed stack arrays or preallocated layer buffers
// with zero heap allocations.

#pragma once

#include "MiniJson.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace groovemind::MLInference
{

enum class Activation
{
    None,
    ReLU,
    Tanh,
    Sigmoid
};

inline float applyActivation(float x, Activation act) noexcept
{
    switch (act)
    {
    case Activation::ReLU:
        return x > 0.0f ? x : 0.0f;
    case Activation::Tanh:
        return std::tanh(x);
    case Activation::Sigmoid:
        return 1.0f / (1.0f + std::exp(-x));
    case Activation::None:
    default:
        return x;
    }
}

class DenseLayer
{
public:
    DenseLayer() = default;

    void initialize(int inSize, int outSize, Activation act)
    {
        inputSize_  = inSize;
        outputSize_ = outSize;
        activation_ = act;
        weights_.assign(static_cast<size_t>(inSize) * static_cast<size_t>(outSize), 0.0f);
        bias_.assign(static_cast<size_t>(outSize), 0.0f);
        output_.assign(static_cast<size_t>(outSize), 0.0f);
    }

    bool loadWeights(const JsonValue& layerData)
    {
        const auto& wVal = layerData["weights"];
        const auto& bVal = layerData["bias"];
        if (!wVal.isArray() || !bVal.isArray())
            return false;

        const auto& wArr = wVal.asArray();
        const auto& bArr = bVal.asArray();
        if (wArr.size() != weights_.size() || bArr.size() != bias_.size())
            return false;

        for (size_t i = 0; i < weights_.size(); ++i)
            weights_[i] = wArr[i].asFloat(0.0f);
        for (size_t i = 0; i < bias_.size(); ++i)
            bias_[i] = bArr[i].asFloat(0.0f);

        return true;
    }

    // Real-time-safe forward pass writing into internal preallocated output_.
    const float* forward(const float* input) noexcept
    {
        const int inN  = inputSize_;
        const int outN = outputSize_;
        const float* w = weights_.data();
        const float* b = bias_.data();
        float* out     = output_.data();

        for (int o = 0; o < outN; ++o)
        {
            float sum = b[o];
            for (int i = 0; i < inN; ++i)
                sum += input[i] * w[static_cast<size_t>(i) * static_cast<size_t>(outN) + static_cast<size_t>(o)];
            out[o] = applyActivation(sum, activation_);
        }
        return out;
    }

    int getInputSize() const noexcept { return inputSize_; }
    int getOutputSize() const noexcept { return outputSize_; }

private:
    int                inputSize_  = 0;
    int                outputSize_ = 0;
    Activation         activation_ = Activation::None;
    std::vector<float> weights_;
    std::vector<float> bias_;
    std::vector<float> output_;
};

//==============================================================================
// Humanization Model (Dense 20 -> ReLU -> Dense 32 -> ReLU -> Dense 1 -> Tanh)
class HumanizerModel
{
public:
    static constexpr int   INPUT_SIZE      = 20;
    static constexpr int   HIDDEN_SIZE     = 32;
    static constexpr int   OUTPUT_SIZE     = 1;
    static constexpr float TIMING_SCALE_MS = 50.0f;

    HumanizerModel() = default;

    bool loadFromJSON(const std::filesystem::path& jsonPath)
    {
        JsonValue parsed;
        if (!MiniJsonParser::parseFile(jsonPath, parsed))
            return false;
        return loadFromJsonValue(parsed);
    }

    bool loadFromJsonValue(const JsonValue& parsed)
    {
        const auto& layersVal = parsed["layers"];
        if (!layersVal.isArray() || layersVal.asArray().size() < 5)
            return false;

        const auto& layers = layersVal.asArray();
        DenseLayer l1, l2, out;
        l1.initialize(INPUT_SIZE, HIDDEN_SIZE, Activation::ReLU);
        if (!l1.loadWeights(layers[0]))
            return false;

        l2.initialize(HIDDEN_SIZE, HIDDEN_SIZE, Activation::ReLU);
        if (!l2.loadWeights(layers[2]))
            return false;

        out.initialize(HIDDEN_SIZE, OUTPUT_SIZE, Activation::Tanh);
        if (!out.loadWeights(layers[4]))
            return false;

        layer1_      = std::move(l1);
        layer2_      = std::move(l2);
        outputLayer_ = std::move(out);
        isLoaded_    = true;
        return true;
    }

    // Zero-allocation inference safe on the audio thread.
    float predict(int instrumentCategory, float beatPosition, float velocity,
                  int prevCategory, int nextCategory) noexcept
    {
        if (!isLoaded_)
            return 0.0f;

        std::array<float, INPUT_SIZE> input{};
        if (instrumentCategory >= 0 && instrumentCategory < 6)
            input[static_cast<size_t>(instrumentCategory)] = 1.0f;

        input[6] = beatPosition;
        input[7] = velocity;

        if (prevCategory >= 0 && prevCategory < 6)
            input[static_cast<size_t>(8 + prevCategory)] = 1.0f;

        if (nextCategory >= 0 && nextCategory < 6)
            input[static_cast<size_t>(14 + nextCategory)] = 1.0f;

        const float* h1  = layer1_.forward(input.data());
        const float* h2  = layer2_.forward(h1);
        const float* out = outputLayer_.forward(h2);
        return out[0] * TIMING_SCALE_MS;
    }

    bool loaded() const noexcept { return isLoaded_; }

private:
    DenseLayer layer1_;
    DenseLayer layer2_;
    DenseLayer outputLayer_;
    bool       isLoaded_ = false;
};

//==============================================================================
// Style Classifier Model (Dense 21 -> ReLU -> Dense 64 -> ReLU -> Dense N)
class StyleClassifierModel
{
public:
    static constexpr int NUM_STYLES   = 12;
    static constexpr int NUM_SECTIONS = 7;
    static constexpr int INPUT_SIZE   = NUM_STYLES + NUM_SECTIONS + 2; // 21
    static constexpr int HIDDEN_SIZE  = 64;

    StyleClassifierModel() = default;

    bool loadFromJSON(const std::filesystem::path& jsonPath)
    {
        JsonValue parsed;
        if (!MiniJsonParser::parseFile(jsonPath, parsed))
            return false;
        return loadFromJsonValue(parsed);
    }

    bool loadFromJsonValue(const JsonValue& parsed)
    {
        const int nPatterns = parsed["output_size"].asInt(0);
        if (nPatterns <= 0)
            return false;

        const auto& layersVal = parsed["layers"];
        if (!layersVal.isArray() || layersVal.asArray().size() < 5)
            return false;

        const auto& layers = layersVal.asArray();
        DenseLayer l1, l2, out;

        l1.initialize(INPUT_SIZE, HIDDEN_SIZE, Activation::ReLU);
        if (!l1.loadWeights(layers[0]))
            return false;

        l2.initialize(HIDDEN_SIZE, HIDDEN_SIZE, Activation::ReLU);
        if (!l2.loadWeights(layers[2]))
            return false;

        out.initialize(HIDDEN_SIZE, nPatterns, Activation::None);
        if (!out.loadWeights(layers[4]))
            return false;

        std::vector<std::string> ids;
        const auto& idsVal = parsed["pattern_ids"];
        if (idsVal.isArray())
        {
            const auto& arr = idsVal.asArray();
            ids.reserve(arr.size());
            for (const auto& id : arr)
                ids.push_back(id.asString());
        }

        layer1_        = std::move(l1);
        layer2_        = std::move(l2);
        outputLayer_   = std::move(out);
        numPatterns_   = nPatterns;
        patternIdList_ = std::move(ids);
        isLoaded_      = true;
        return true;
    }

    // Zero-allocation top-K inference safe on the audio thread.
    // Writes up to maxK (patternIndex, score) pairs sorted descending by score
    // and returns the number written.
    int predictTopK(int styleIndex, int sectionIndex,
                    float energy, float complexity,
                    std::pair<int, float>* outPairs, int maxK) noexcept
    {
        if (!isLoaded_ || !outPairs || maxK <= 0)
            return 0;

        std::array<float, INPUT_SIZE> input{};
        if (styleIndex >= 0 && styleIndex < NUM_STYLES)
            input[static_cast<size_t>(styleIndex)] = 1.0f;
        if (sectionIndex >= 0 && sectionIndex < NUM_SECTIONS)
            input[static_cast<size_t>(NUM_STYLES + sectionIndex)] = 1.0f;
        input[NUM_STYLES + NUM_SECTIONS]     = energy;
        input[NUM_STYLES + NUM_SECTIONS + 1] = complexity;

        const float* h1     = layer1_.forward(input.data());
        const float* h2     = layer2_.forward(h1);
        const float* scores = outputLayer_.forward(h2);

        const int limit = std::min(maxK, numPatterns_);
        int count = 0;

        for (int i = 0; i < numPatterns_; ++i)
        {
            const float sc = scores[i];
            if (count < limit)
            {
                int pos = count++;
                while (pos > 0 && outPairs[pos - 1].second < sc)
                {
                    outPairs[pos] = outPairs[pos - 1];
                    --pos;
                }
                outPairs[pos] = { i, sc };
            }
            else if (sc > outPairs[limit - 1].second)
            {
                int pos = limit - 1;
                while (pos > 0 && outPairs[pos - 1].second < sc)
                {
                    outPairs[pos] = outPairs[pos - 1];
                    --pos;
                }
                outPairs[pos] = { i, sc };
            }
        }
        return count;
    }

    const std::string& getPatternId(int index) const noexcept
    {
        static const std::string kEmpty;
        if (index >= 0 && static_cast<size_t>(index) < patternIdList_.size())
            return patternIdList_[static_cast<size_t>(index)];
        return kEmpty;
    }

    const std::vector<std::string>& getPatternIds() const noexcept { return patternIdList_; }
    int getNumPatterns() const noexcept { return numPatterns_; }
    bool loaded() const noexcept { return isLoaded_; }

private:
    DenseLayer               layer1_;
    DenseLayer               layer2_;
    DenseLayer               outputLayer_;
    int                      numPatterns_ = 0;
    std::vector<std::string> patternIdList_;
    bool                     isLoaded_ = false;
};

//==============================================================================
struct TimingStats
{
    float meanMs       = 0.0f;
    float stdMs        = 20.0f;
    float medianMs     = 0.0f;
    float velocityMean = 80.0f;
    float velocityStd  = 20.0f;
    int   sampleCount  = 0;
};

class TimingStatsLibrary
{
public:
    bool loadFromJSON(const std::filesystem::path& jsonPath)
    {
        JsonValue parsed;
        if (!MiniJsonParser::parseFile(jsonPath, parsed))
            return false;
        return loadFromJsonValue(parsed);
    }

    bool loadFromJsonValue(const JsonValue& parsed)
    {
        if (!parsed.isObject())
            return false;

        std::array<TimingStats, 6> nextStats{};
        bool any = false;
        for (const auto& [name, stats] : parsed.asObject())
        {
            const int catIndex = getCategoryIndex(name);
            if (catIndex >= 0 && catIndex < 6 && stats.isObject())
            {
                auto& dst = nextStats[static_cast<size_t>(catIndex)];
                dst.meanMs       = stats["timing_mean_ms"].asFloat(0.0f);
                dst.stdMs        = stats["timing_std_ms"].asFloat(20.0f);
                dst.medianMs     = stats["timing_median_ms"].asFloat(0.0f);
                dst.velocityMean = stats["velocity_mean"].asFloat(80.0f);
                dst.velocityStd  = stats["velocity_std"].asFloat(20.0f);
                dst.sampleCount  = stats["sample_count"].asInt(0);
                any = true;
            }
        }
        if (!any)
            return false;
        categoryStats_ = nextStats;
        isLoaded_ = true;
        return true;
    }

    const TimingStats& getStats(int categoryIndex) const noexcept
    {
        if (categoryIndex >= 0 && categoryIndex < 6)
            return categoryStats_[static_cast<size_t>(categoryIndex)];
        return categoryStats_[5];
    }

    bool loaded() const noexcept { return isLoaded_; }

private:
    static int getCategoryIndex(std::string_view name) noexcept
    {
        if (name == "kick")   return 0;
        if (name == "snare")  return 1;
        if (name == "hihat")  return 2;
        if (name == "tom")    return 3;
        if (name == "cymbal") return 4;
        if (name == "other")  return 5;
        return -1;
    }

    std::array<TimingStats, 6> categoryStats_{};
    bool                       isLoaded_ = false;
};

} // namespace groovemind
