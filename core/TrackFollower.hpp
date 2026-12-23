// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// TrackFollower.hpp — Lets the drummer play along with another track. A plug-in cannot read that
// track ahead of time, so it listens on the side chain while the song plays (TrackListener) and
// keeps what it hears under the bar of the song it belongs to (HeardTrack). From then on it knows
// the whole part, and FollowedRegion works out the accents, one region at a time.

#pragma once

#include "OnsetDetector.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

namespace groovemind
{

// The onsets of one bar of four beats, on a grid that sixteenths and triplets both fall on.
struct HeardBar
{
    static constexpr int kTicksPerBeat = 24;
    static constexpr int kTicks        = 4 * kTicksPerBeat;

    std::array<uint8_t, kTicks> level{}; // 0 = nothing begins here, otherwise see fromDb()

    static uint8_t fromDb(float db) noexcept;                               // half decibels, 200 = 0 dB
    static float   toDb(uint8_t level) noexcept { return 0.5f * (static_cast<float>(level) - 200.0f); }

    uint8_t loudest() const noexcept;
};

// What the followed track plays, as far as it has been heard. One thread listens and others may
// restore, forget and read at any time: nobody ever waits, at worst a reader sees a bar that is
// half new, and the generation tells it to look again.
class HeardTrack
{
public:
    static constexpr int kMaxBars = 1024;

    HeardTrack() : bars_(std::make_unique<Bar[]>(kMaxBars)) {}

    bool     heard(int bar) const noexcept;
    HeardBar bar(int bar) const noexcept; // empty if it has not been heard
    int      barsHeard() const noexcept;
    uint32_t generation() const noexcept { return generation_.load(std::memory_order_acquire); } // another one after every change

    void store(int bar, const HeardBar& what) noexcept;
    void forget() noexcept;

private:
    struct Bar
    {
        std::array<std::atomic<uint64_t>, HeardBar::kTicks / 8> levels{};
        std::atomic<bool> heard{ false };
    };
    std::unique_ptr<Bar[]> bars_;
    std::atomic<uint32_t>  generation_{ 0 };
};

// Writes a HeardTrack while the song plays. Audio thread only.
class TrackListener
{
public:
    void prepare(double sampleRate); // allocates
    void reset() noexcept;

    // A block of the followed track, which plays from `beat` of the song on.
    void listen(const float* left, const float* right, int count, double beat, double beatsPerSample,
                HeardTrack& track) noexcept;

    // The song does not play. What has only just been heard is still filed.
    void rest(HeardTrack& track) noexcept;

    bool hears() const noexcept { return quietFor_ < quietAfter_; } // something comes in right now

private:
    struct Bar
    {
        int      index   = -1;
        bool     whole   = false; // listened to from its first beat on
        bool     cutIn   = false; // entered by a jump: what rings there looks like an onset
        bool     late    = false; // ... to just behind the barline: the downbeat may have been missed
        bool     signal  = false;
        int64_t  from    = 0;     // sample it began at
        int64_t  settled = 0;     // sample after which no more onsets can turn up in it
        HeardBar heard{};
    };
    struct Stretch // of song, played without a jump at one tempo
    {
        int64_t from           = 0;
        double  beat           = 0.0;
        double  beatsPerSample = 0.0;
    };

    void   turnTo(int bar, double beat, bool jumped, HeardTrack& track) noexcept;
    void   enter(const Onset& onset) noexcept;
    void   file(const Bar& bar, HeardTrack& track) noexcept;
    double beatAt(int64_t sample) const noexcept;

    OnsetDetector detector_;
    Bar     now_{};
    Bar     last_{};
    double  end_       = 0.0; // where the song was after the last block
    int64_t endSample_ = 0;   // ... and the detector
    double  soundedAt_ = 0.0; // where the last sound was, if there was one since the last jump
    bool    resting_ = true;
    int     quietAfter_ = 0;
    int     quietFor_   = 0;
    int     atJump_     = 0; // samples an onset may seem to lie before the jump that causes it
    std::array<Stretch, 32> stretches_{};
    int     stretchCount_ = 0;
    std::array<uint64_t, HeardTrack::kMaxBars / 64> silent_{}; // bars without a sound since the music stopped
};

// Where the steps of the drummer's grid are played in a bar, swing included.
struct FollowGrid
{
    static constexpr int kMaxSteps = 16;

    int steps  = 16;
    int stride = 1;                     // 2 = only every other step is played (half-time)
    std::array<float, kMaxSteps> tick{}; // see HeardBar
};

// The accents one region of the drummer's part has to follow. Bars that go alike share the same
// ones, so that the groove holds together, and a bar the song reaches for the first time is
// expected to go the way it went before.
class FollowedRegion
{
public:
    static constexpr int kMaxBars = 32;

    FollowedRegion() = default; // nothing to follow
    FollowedRegion(const HeardTrack& track, int firstBar, int bars, const FollowGrid& grid) noexcept;

    int   bars() const noexcept { return bars_; }
    // Bars count from the start of the region.
    bool  knows(int bar) const noexcept { return bar >= 0 && bar < bars_ && known_[static_cast<size_t>(bar)]; }
    float accent(int bar, int step) const noexcept // 0 = none .. 1 = as clear as it gets
    {
        return knows(bar) ? accents_[static_cast<size_t>(bar)][static_cast<size_t>(step)] : 0.0f;
    }

private:
    using Steps = std::array<float, FollowGrid::kMaxSteps>;

    void shareAmongAlike() noexcept;

    int steps_ = 16;
    int bars_  = 0;
    std::array<bool, kMaxBars>  known_{};
    std::array<Steps, kMaxBars> accents_{};
};

} // namespace groovemind
