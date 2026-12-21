// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "SongArranger.hpp"

#include <algorithm>

namespace groovemind
{

SongArranger::SongArranger()
{
    resetDefaultArrangement();
}

void SongArranger::resetDefaultArrangement() noexcept
{
    count_ = 0;
    // Classic song arc: Intro(2) -> Verse(8) -> Pre-Chorus(4) -> Chorus(8) -> Bridge(4) -> Chorus(8) -> Outro(4)
    auto push = [&](int sec, int bars, float e, bool transFill, int transBeats, float transInt, int repEvery, int repBeats) {
        SongPart p;
        p.sectionIndex        = sec;
        p.bars                = bars;
        p.energyOverride      = e;
        p.transitionFill      = transFill;
        p.transitionFillBeats = transBeats;
        p.transitionIntensity = transInt;
        p.repetitionFillEvery = repEvery;
        p.repetitionFillBeats = repBeats;
        p.repetitionIntensity = 0.40f;
        addPart(p);
    };

    push(0, 2, 0.45f, true,  2, 0.50f, 0, 1); // Intro
    push(1, 8, 0.58f, true,  2, 0.62f, 4, 1); // Verse
    push(2, 4, 0.72f, true,  4, 0.78f, 0, 1); // Pre-Chorus
    push(3, 8, 0.88f, true,  2, 0.75f, 4, 2); // Chorus
    push(4, 4, 0.66f, true,  4, 0.80f, 0, 1); // Bridge
    push(3, 8, 0.92f, true,  2, 0.70f, 4, 2); // Chorus 2
    push(6, 4, 0.52f, false, 2, 0.45f, 0, 1); // Outro
}

int SongArranger::totalBars() const noexcept
{
    int sum = 0;
    for (int i = 0; i < count_; ++i)
        sum += std::max(1, parts_[static_cast<size_t>(i)].bars);
    return sum;
}

const SongPart& SongArranger::part(int index) const noexcept
{
    return parts_[static_cast<size_t>(std::clamp(index, 0, std::max(0, count_ - 1)))];
}

SongPart& SongArranger::part(int index) noexcept
{
    return parts_[static_cast<size_t>(std::clamp(index, 0, std::max(0, count_ - 1)))];
}

bool SongArranger::addPart(const SongPart& p) noexcept
{
    if (count_ >= kMaxParts)
        return false;
    SongPart clean = p;
    clean.sectionIndex = std::clamp(clean.sectionIndex, 0, 6);
    clean.bars = std::clamp(clean.bars, 1, 32);
    clean.transitionFillBeats = std::clamp(clean.transitionFillBeats, 1, 8);
    clean.repetitionFillEvery = std::clamp(clean.repetitionFillEvery, 0, 16);
    clean.repetitionFillBeats = std::clamp(clean.repetitionFillBeats, 1, 4);
    parts_[static_cast<size_t>(count_++)] = clean;
    return true;
}

bool SongArranger::insertPart(int index, const SongPart& p) noexcept
{
    if (count_ >= kMaxParts)
        return false;
    const int pos = std::clamp(index, 0, count_);
    for (int i = count_; i > pos; --i)
        parts_[static_cast<size_t>(i)] = parts_[static_cast<size_t>(i - 1)];
    SongPart clean = p;
    clean.sectionIndex = std::clamp(clean.sectionIndex, 0, 6);
    clean.bars = std::clamp(clean.bars, 1, 32);
    parts_[static_cast<size_t>(pos)] = clean;
    ++count_;
    return true;
}

bool SongArranger::removePart(int index) noexcept
{
    if (count_ <= 1 || index < 0 || index >= count_)
        return false;
    for (int i = index; i < count_ - 1; ++i)
        parts_[static_cast<size_t>(i)] = parts_[static_cast<size_t>(i + 1)];
    --count_;
    return true;
}

bool SongArranger::movePart(int fromIndex, int toIndex) noexcept
{
    if (fromIndex < 0 || fromIndex >= count_ || toIndex < 0 || toIndex >= count_ || fromIndex == toIndex)
        return false;
    const SongPart item = parts_[static_cast<size_t>(fromIndex)];
    if (fromIndex < toIndex)
    {
        for (int i = fromIndex; i < toIndex; ++i)
            parts_[static_cast<size_t>(i)] = parts_[static_cast<size_t>(i + 1)];
    }
    else
    {
        for (int i = fromIndex; i > toIndex; --i)
            parts_[static_cast<size_t>(i)] = parts_[static_cast<size_t>(i - 1)];
    }
    parts_[static_cast<size_t>(toIndex)] = item;
    return true;
}

ArrangerBarDecision SongArranger::evaluateBar(int absoluteBar) const noexcept
{
    ArrangerBarDecision out{};
    if (count_ <= 0)
        return out;

    const int total = std::max(1, totalBars());
    int barPos = absoluteBar;
    if (barPos < 0)
        barPos = 0;
    if (loopSong_)
        barPos = barPos % total;
    else
        barPos = std::min(barPos, total - 1);

    int accum = 0;
    int partIdx = count_ - 1;
    int barInPart = 0;
    for (int i = 0; i < count_; ++i)
    {
        const int len = std::max(1, parts_[static_cast<size_t>(i)].bars);
        if (barPos < accum + len)
        {
            partIdx = i;
            barInPart = barPos - accum;
            break;
        }
        accum += len;
    }

    const SongPart& cur = parts_[static_cast<size_t>(partIdx)];
    out.partIndex          = partIdx;
    out.sectionIndex       = cur.sectionIndex;
    out.barInPart          = barInPart;
    out.partTotalBars      = std::max(1, cur.bars);
    out.energyOverride     = cur.energyOverride;
    out.complexityOverride = cur.complexityOverride;
    out.loudnessOverride   = cur.loudnessOverride;

    // Crash on the first bar of a new part (after a transition fill or section change).
    if (barInPart == 0 && (absoluteBar > 0 || cur.sectionIndex == 3))
        out.crashOnDownbeat = true;

    const int barsRemaining = out.partTotalBars - barInPart; // 1 on final bar

    // Post-repetition-fill downbeat crash applies even on the final bar of a part
    // (e.g. a 5-bar part with repetitionFillEvery=4 has a fill on bar 3 -> crash on bar 4).
    if (cur.repetitionFillEvery >= 2 && barInPart > 0 && (barInPart % cur.repetitionFillEvery) == 0)
        out.crashOnDownbeat = true;

    // 1. Transition fill at the end of the part.
    if (cur.transitionFill)
    {
        const int fillBars = (cur.transitionFillBeats > 4 && out.partTotalBars >= 2) ? 2 : 1;
        if (barsRemaining <= fillBars)
        {
            out.triggerFill     = true;
            out.fillLengthBeats = cur.transitionFillBeats;
            out.fillBarOffset   = fillBars - barsRemaining; // 0 then 1 for 2-bar fill
            out.fillIntensity   = cur.transitionIntensity;
            return out;
        }
    }

    // 2. Repetition fill inside long sections (e.g., every 4 or 8 bars, excluding the final bar).
    if (cur.repetitionFillEvery >= 2 && barsRemaining > 1)
    {
        if (((barInPart + 1) % cur.repetitionFillEvery) == 0)
        {
            out.triggerFill     = true;
            out.fillLengthBeats = cur.repetitionFillBeats;
            out.fillBarOffset   = 0;
            out.fillIntensity   = cur.repetitionIntensity;
        }
    }

    return out;
}

} // namespace groovemind
