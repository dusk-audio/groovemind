// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// CycleTracker.hpp — Turns back at the end of the host's cycle.
//
// Some hosts do not end a block where their cycle ends. It runs past the end, and the next one starts
// just as far behind the beginning: what is played around the jump comes from the wrong bar, and hits
// get lost or doubled. Hosts that work this way do not say so, but the first jump back shows where the
// cycle is. From then on slice() turns back at the right sample.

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
        if (!playing || !playing_)
            from_ = to_ = 0.0; // the next start may come without a cycle, or with another one
        else if (std::abs(ppq - next_) > 0.25)
            locate(ppq, next_ - ppq);

        const double length = static_cast<double>(frames) * beatsPerSample;
        const double end    = ppq + length;
        playing_        = playing;
        start_          = ppq;
        beatsPerSample_ = beatsPerSample;
        blockLength_    = length;
        turnsBack_      = to_ > from_ && ppq < to_ - 0.5 * beatsPerSample && end > to_ + 0.5 * beatsPerSample;
        next_           = turnsBack_ ? end - (to_ - from_) : end;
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
    // After a jump over `length` beats back to `ppq`: a cycle spans whole sixteenths, and the last
    // block ran past its end by no more than its own length. Any other jump is somebody moving the
    // playhead, or a cycle that was switched off.
    void locate(double ppq, double length) noexcept
    {
        constexpr double kSixteenth = 0.25;
        constexpr double kRounding  = 0.002; // of the positions
        const double whole = std::round(length / kSixteenth) * kSixteenth;
        from_ = to_ = 0.0;
        if (whole <= 0.0 || std::abs(length - whole) > kRounding)
            return;
        for (const double grid : { 1.0, kSixteenth })
        {
            const double line = std::floor((ppq + kRounding) / grid) * grid;
            if (ppq - line > blockLength_ + kRounding)
                continue;
            from_ = line;
            to_   = line + whole;
            return;
        }
    }

    double from_           = 0.0; // the cycle [quarter notes]; not known while both are the same
    double to_             = 0.0;
    double start_          = 0.0; // the current block
    double beatsPerSample_ = 0.0;
    double blockLength_    = 0.0;
    double next_           = 0.0; // where the next block starts unless playback jumps
    bool   turnsBack_      = false;
    bool   playing_        = false;
};

} // namespace groovemind
