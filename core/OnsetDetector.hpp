// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// OnsetDetector.hpp — Finds where the notes, strums and hits of another track begin and how loud
// they are. Compares short spectra a few milliseconds apart, so that a new chord counts even while
// the last one still rings. Framework-free and RT-safe after prepare(); the result does not depend
// on how the audio is cut into blocks.

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace groovemind
{

struct Onset
{
    int64_t sample  = 0;    // where it begins, counted from the last reset()
    float   levelDb = 0.0f; // how loud it is: 0 dB = about as loud as a track gets
};

class OnsetDetector
{
public:
    OnsetDetector() { prepare(48000.0); }

    void prepare(double sampleRate); // allocates
    void reset() noexcept;

    // Calls found(const Onset&) for every onset once it is certain, in the order they are played.
    template <typename Found>
    void process(const float* left, const float* right, int count, Found&& found) noexcept
    {
        while (count > 0)
        {
            const int taken = collect(left, right, count);
            left += taken;
            right += taken;
            count -= taken;
            Onset onset;
            if (missing_ == 0 && analyse(onset))
                found(onset);
        }
    }

    int64_t samplesSeen() const noexcept { return seen_; }
    // No onset is reported later than this many samples after it began.
    int     delay() const noexcept       { return delay_; }

private:
    static constexpr int kMaxBands = 64;
    static constexpr int kHistory  = 64; // frames, a power of two
    using Bands = std::array<float, kMaxBands>;

    int  collect(const float* left, const float* right, int count) noexcept;
    bool analyse(Onset& onset) noexcept;
    void spectrum(Bands& loudness) noexcept;
    void transform() noexcept;
    bool isPeak(int64_t frame) noexcept;
    float loudnessOf(int64_t frame) noexcept;
    float loudestAround(const Bands& bands, int band) const noexcept;

    Bands& loud(int64_t frame) noexcept { return loudness_[static_cast<size_t>(frame & (kHistory - 1))]; }
    float& rise(int64_t frame) noexcept { return rise_[static_cast<size_t>(frame & (kHistory - 1))]; }

    int decimation_ = 1;   // samples averaged into one, so that high rates cost no more
    int size_       = 0;   // of a frame, after decimation
    int hop_        = 0;   // from one frame to the next, after decimation
    int early_      = 0;   // how far an onset lies before the end of the frame that shows it best
    int delay_      = 0;

    std::vector<float>   window_, cosine_, sine_, ringL_, ringR_, re_, im_;
    std::vector<int32_t> reversed_;
    std::array<int, kMaxBands + 1> edge_{}; // first bin of each band
    int bands_ = 0;

    int64_t seen_    = 0;
    int     silent_  = 0;  // samples since the last sound, after decimation
    int     missing_ = 0;  // samples to come before the next frame is complete
    int     write_   = 0;
    int     held_    = 0;  // samples in the sums below
    float   sumL_ = 0.0f, sumR_ = 0.0f;
    int64_t frame_   = -1; // the last one that was analysed
    float   loudest_ = 0.0f;
    bool    waiting_ = false; // an onset is found, but not reported yet
    int64_t best_    = 0;     // its frame
    Onset   candidate_{};
    std::array<Bands, kHistory> loudness_{};
    std::array<float, kHistory> rise_{};
};

} // namespace groovemind
