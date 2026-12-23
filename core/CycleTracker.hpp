// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// CycleTracker.hpp — Turns back at the end of the host's cycle.
//
// Some hosts do not end a block where their cycle ends. It runs past the end, and the next one starts
// just as far behind the beginning: what is played around the jump comes from the wrong bar, and hits
// get lost or doubled. Hosts that work this way do not say so, but the first jump back shows where the
// cycle is. From then on slice() turns back at the right sample. A block longer than a sixteenth can
// leave more than one place for it; then the likeliest is taken until the host proves it wrong.

#pragma once

#include <algorithm>
#include <cmath>

namespace groovemind
{

class CycleTracker
{
public:
    struct Slice
    {
        int    frames = 0;
        double ppq    = 0.0; // song position of the first sample [quarter notes]
    };

    // Takes in the host's next block.
    void beginBlock(bool playing, double ppq, int frames, double beatsPerSample) noexcept
    {
        const double back = start_ + blockLength_ - ppq;
        if (!playing || !playing_)
            forget(); // the next start may come without a cycle, or with another one
        else if (back > kJump)
            turned(ppq, back);
        else if (back < -kJump)
            forget();
        else if (turnsBack_)
            wentOn();

        const double end = ppq + static_cast<double>(frames) * beatsPerSample;
        playing_        = playing;
        start_          = ppq;
        beatsPerSample_ = beatsPerSample;
        blockLength_    = end - ppq;
        turnsBack_      = to_ > from_ && ppq < to_ - 0.5 * beatsPerSample && end > to_ + 0.5 * beatsPerSample;
    }

    // What to play from sample `offset` of the block on: `most` samples, or fewer up to where it turns back.
    Slice slice(int offset, int most) const noexcept
    {
        const double ppq = start_ + static_cast<double>(offset) * beatsPerSample_;
        if (!turnsBack_)
            return { most, ppq };
        const int turn = static_cast<int>(std::lround((to_ - start_) / beatsPerSample_));
        if (offset < turn)
            return { std::min(most, turn - offset), ppq };
        return { most, ppq - (to_ - from_) };
    }

private:
    static constexpr double kSixteenth = 0.25;
    static constexpr double kJump      = 0.25;  // less than that is rounding
    static constexpr double kRounding  = 0.002; // of the positions

    void forget() noexcept { from_ = to_ = 0.0; }

    // The host jumped over `length` beats back to `ppq`: a cycle spans whole sixteenths, and the last
    // block ran past its end by no more than its own length. Any other jump is somebody moving the
    // playhead, or a cycle that was switched off.
    void turned(double ppq, double length) noexcept
    {
        const double whole = std::round(length / kSixteenth) * kSixteenth;
        double first = std::ceil((ppq - blockLength_ - kRounding) / kSixteenth);
        double last  = std::floor((ppq + kRounding) / kSixteenth);
        if (std::abs(length - whole) > kRounding || first > last)
        {
            forget();
            return;
        }
        // The same cycle again: it has to be where both turns allow it.
        if (whole == to_ - from_ && std::max(first, first_) <= std::min(last, last_))
        {
            first = std::max(first, first_);
            last  = std::min(last, last_);
        }
        settle(first, last, whole);
    }

    // The host did not turn back in the last block, so its cycle ends later than that, if there is one.
    void wentOn() noexcept
    {
        const double length = to_ - from_;
        settle(std::max(from_ / kSixteenth + 1.0, std::ceil((start_ + blockLength_ - length - kRounding) / kSixteenth)),
               last_, length);
    }

    // The cycle begins on one of these sixteenths, most likely on one that is a beat.
    void settle(double first, double last, double length) noexcept
    {
        first_ = first;
        last_  = last;
        forget();
        if (first > last)
            return;
        const double beat = std::floor(last / 4.0) * 4.0;
        from_ = (beat >= first ? beat : last) * kSixteenth;
        to_   = from_ + length;
    }

    double from_           = 0.0; // the cycle [quarter notes]; not known while both are the same
    double to_             = 0.0;
    double first_          = 0.0; // where it may begin, in sixteenths from bar 1 on
    double last_           = 0.0;
    double start_          = 0.0; // the current block
    double beatsPerSample_ = 0.0;
    double blockLength_    = 0.0;
    bool   turnsBack_      = false;
    bool   playing_        = false;
};

} // namespace groovemind
