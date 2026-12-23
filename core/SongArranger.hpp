// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// SongArranger.hpp — Part-based song arranger with transition & repetition
// fill control plus RT-safe LiveLoop performance capture/replay.

#pragma once

#include "DrumTypes.hpp"
#include "GrooveComposer.hpp"

#include <array>
#include <cstdint>

namespace groovemind
{

struct SongPart
{
    int   sectionIndex         = 1;     // 0=Intro..6=Outro
    int   bars                 = 8;     // 1..32 bars
    float energyOverride       = -1.0f; // < 0 means inherit global parameter
    float complexityOverride   = -1.0f; // < 0 means inherit global parameter
    float loudnessOverride     = -1.0f; // < 0 means inherit global parameter

    // Transition fill at the end of this part leading into the next part.
    bool  transitionFill       = true;
    int   transitionFillBeats  = 2;     // 1, 2, 4, or 8, 0 = automatic
    float transitionIntensity  = 0.65f; // [0..1]

    // Repetition fill every N bars within long parts (0 = off, e.g. 4 or 8).
    int   repetitionFillEvery  = 4;
    int   repetitionFillBeats  = 1;     // 1 or 2 beats
    float repetitionIntensity  = 0.42f; // [0..1]
};

struct ArrangerBarDecision
{
    int   partIndex          = 0;
    int   sectionIndex       = 1;
    int   barInPart          = 0;
    int   partTotalBars      = 4;
    bool  triggerFill        = false;
    int   fillLengthBeats    = 2;
    int   fillBarOffset      = 0;
    float fillIntensity      = 0.55f;
    bool  crashOnDownbeat    = false;
    float energyOverride     = -1.0f;
    float complexityOverride = -1.0f;
    float loudnessOverride   = -1.0f;
};

class SongArranger
{
public:
    static constexpr int kMaxParts = 32;

    SongArranger();

    void resetDefaultArrangement() noexcept;

    int  partCount() const noexcept { return count_; }
    int  totalBars() const noexcept;
    bool isEnabled() const noexcept { return enabled_; }
    void setEnabled(bool enabled) noexcept { enabled_ = enabled; }
    bool isLoopingSong() const noexcept { return loopSong_; }
    void setLoopingSong(bool loop) noexcept { loopSong_ = loop; }

    const SongPart& part(int index) const noexcept;
    SongPart&       part(int index) noexcept;

    bool addPart(const SongPart& p) noexcept;
    bool insertPart(int index, const SongPart& p) noexcept;
    bool removePart(int index) noexcept;
    bool movePart(int fromIndex, int toIndex) noexcept;

    // Resolve the song part, transition fill, repetition fill, and post-fill
    // crash for any absolute bar index (RT-safe, zero allocations).
    ArrangerBarDecision evaluateBar(int absoluteBar) const noexcept;

private:
    std::array<SongPart, kMaxParts> parts_{};
    int  count_    = 0;
    bool enabled_  = false;
    bool loopSong_ = true;
};

// Put what the arranger dictates for a bar on top of the global settings in `ctx`.
void applyArrangerDecision(CompositionContext& ctx, const ArrangerBarDecision& dec) noexcept;

// What takes its place while there is no arranger. Without a session player either, every fourth bar ends
// on a fill and the one after it begins with a crash.
void applyFreePlay(CompositionContext& ctx) noexcept;

// Session player: find ctx's bar in its region (the arranger part, or a phrase of
// `session.regionBars` when `arranger` is null) and work out the fill leading out of it, how the
// fill before it lands, and the glide towards the next part. Call it once `ctx` is complete.
// `globals` is the same context before any arranger override; `prevBarFillForced` tells that
// the user asked for a fill in the bar before. RT-safe.
void resolveSessionBar(CompositionContext& ctx,
                       const CompositionContext& globals,
                       const SongArranger* arranger,
                       const StyleLibrary& styles,
                       const DrummerLibrary& drummers,
                       bool prevBarFillForced = false) noexcept;

// RT-safe LiveLoop buffer: freezes 1, 2, or 4 procedurally composed bars
// (including limb assignments and feel offsets) for immediate live looping,
// auditioning, bar editing, or MIDI export.
class LiveLoopBuffer
{
public:
    static constexpr int kMaxBars = 4;

    LiveLoopBuffer() = default;

    void clear() noexcept
    {
        active_        = false;
        capturedCount_ = 0;
        originBar_     = 0;
        slotValid_.fill(false);
    }

    bool isActive() const noexcept { return active_ && capturedCount_ > 0; }
    int  lengthBars() const noexcept { return lengthBars_; }
    int  capturedBars() const noexcept { return capturedCount_; }
    int  originBar() const noexcept { return originBar_; }
    void setOriginBar(int bar) noexcept { originBar_ = std::max(0, bar); }

    void setLengthBars(int bars) noexcept
    {
        if (bars <= 1) lengthBars_ = 1;
        else if (bars <= 2) lengthBars_ = 2;
        else lengthBars_ = 4;
    }

    void setActive(bool active) noexcept { active_ = active; }

    // Store a bar into slot `slotIndex` [0, kMaxBars - 1].
    // Only contiguous valid prefix [0 .. capturedCount_ - 1] is exposed for playback.
    void storeBar(int slotIndex, const ComposedBar& bar) noexcept
    {
        if (slotIndex < 0 || slotIndex >= kMaxBars)
            return;
        bars_[static_cast<size_t>(slotIndex)]      = bar;
        slotValid_[static_cast<size_t>(slotIndex)] = true;
        int contiguous = 0;
        while (contiguous < kMaxBars && slotValid_[static_cast<size_t>(contiguous)])
            ++contiguous;
        capturedCount_ = contiguous;
    }

    // Rolling background capture while LiveLoop is inactive:
    // refreshes an already-captured barIndex in place, appends until full, and
    // rotates the window once full so enabling LiveLoop always freezes the latest
    // live groove rather than stale early bars.
    void pushRollingBar(const ComposedBar& bar) noexcept
    {
        for (int i = 0; i < capturedCount_; ++i)
        {
            if (bars_[static_cast<size_t>(i)].barIndex == bar.barIndex)
            {
                bars_[static_cast<size_t>(i)] = bar;
                return;
            }
        }
        if (capturedCount_ < lengthBars_)
        {
            if (capturedCount_ == 0)
                originBar_ = std::max(0, bar.barIndex);
            storeBar(capturedCount_, bar);
            return;
        }
        // Buffer full: rotate left to retain the most recent `lengthBars_` distinct bars.
        const int span = std::max(1, std::min(lengthBars_, kMaxBars));
        for (int i = 0; i + 1 < span; ++i)
        {
            bars_[static_cast<size_t>(i)]      = bars_[static_cast<size_t>(i + 1)];
            slotValid_[static_cast<size_t>(i)] = slotValid_[static_cast<size_t>(i + 1)];
        }
        bars_[static_cast<size_t>(span - 1)]      = bar;
        slotValid_[static_cast<size_t>(span - 1)] = true;
        for (int i = span; i < kMaxBars; ++i)
            slotValid_[static_cast<size_t>(i)] = false;
        capturedCount_ = span;
        originBar_     = std::max(0, bars_[0].barIndex);
    }

    void captureSequence(const ComposedBar* srcBars, int numBars, int startBar = 0) noexcept
    {
        slotValid_.fill(false);
        const int n = std::clamp(numBars, 0, kMaxBars);
        for (int i = 0; i < n; ++i)
        {
            bars_[static_cast<size_t>(i)]      = srcBars[i];
            slotValid_[static_cast<size_t>(i)] = true;
        }
        capturedCount_ = n;
        originBar_     = (n > 0) ? std::max(0, startBar) : 0;
        if (n > 0)
        {
            setLengthBars(n);
            active_ = true;
        }
        else
        {
            active_ = false;
        }
    }

    const ComposedBar& getBarForPlayback(int absoluteBar) const noexcept
    {
        const int span = std::max(1, std::min(lengthBars_, capturedCount_));
        const int rel  = absoluteBar - originBar_;
        const int slot = ((rel % span) + span) % span;
        if (slotValid_[static_cast<size_t>(slot)])
            return bars_[static_cast<size_t>(slot)];
        for (int i = 0; i < kMaxBars; ++i)
            if (slotValid_[static_cast<size_t>(i)])
                return bars_[static_cast<size_t>(i)];
        return bars_[0];
    }

    const ComposedBar& barAt(int slotIndex) const noexcept
    {
        return bars_[static_cast<size_t>(std::clamp(slotIndex, 0, kMaxBars - 1))];
    }

    ComposedBar& barAt(int slotIndex) noexcept
    {
        return bars_[static_cast<size_t>(std::clamp(slotIndex, 0, kMaxBars - 1))];
    }

private:
    std::array<ComposedBar, kMaxBars> bars_{};
    std::array<bool, kMaxBars>        slotValid_{};
    int  lengthBars_    = 2;
    int  capturedCount_ = 0;
    int  originBar_     = 0;
    bool active_        = false;
};

} // namespace groovemind
