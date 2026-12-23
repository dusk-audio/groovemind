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
    clean.transitionFillBeats = std::clamp(clean.transitionFillBeats, 0, 8);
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

void applyFreePlay(CompositionContext& ctx) noexcept
{
    ctx.barInSection = ctx.barIndex;
    if (ctx.session.enabled)
        return;
    if (ctx.session.autoFills && (ctx.barIndex % 4) == 3)
        ctx.fillActive = true;
    if ((ctx.barIndex % 4) == 0 && ctx.barIndex > 0)
        ctx.crashOnDownbeat = true;
}

void applyArrangerDecision(CompositionContext& ctx, const ArrangerBarDecision& dec) noexcept
{
    ctx.sectionIndex    = dec.sectionIndex;
    ctx.barInSection    = dec.barInPart;
    ctx.crashOnDownbeat = dec.crashOnDownbeat;
    if (dec.energyOverride >= 0.0f)     ctx.energy     = dec.energyOverride;
    if (dec.complexityOverride >= 0.0f) ctx.complexity = dec.complexityOverride;
    if (dec.loudnessOverride >= 0.0f)
    {
        ctx.loudness      = dec.loudnessOverride;
        ctx.feel.loudness = dec.loudnessOverride;
    }
    if (dec.triggerFill)
    {
        ctx.fillActive      = true;
        ctx.fillLengthBeats = dec.fillLengthBeats;
        ctx.fillBarOffset   = dec.fillBarOffset;
        ctx.fillIntensity   = dec.fillIntensity;
    }
}

namespace
{
constexpr double kBeatsPerBar = 4.0;

struct RegionBar
{
    int  region  = 0;
    int  bar     = 0;
    int  bars    = 8;
    bool endFill = true; // may the region close with a fill nobody asked for?

    bool isLast() const noexcept { return bar + 1 >= bars; }
};

RegionBar locateBar(const CompositionContext& ctx, const SongArranger* arranger) noexcept
{
    if (arranger != nullptr)
    {
        const auto dec = arranger->evaluateBar(ctx.barIndex);
        return { dec.partIndex, dec.barInPart, dec.partTotalBars, arranger->part(dec.partIndex).transitionFill };
    }
    const int bars = std::max(1, ctx.session.regionBars);
    return { ctx.barIndex / bars, ctx.barIndex % bars, bars, true };
}

SessionFill fillLeadingOut(const CompositionContext& ctx,
                           const RegionBar& at,
                           const StyleModel& style,
                           const DrummerModel& drummer) noexcept
{
    auto plan = [&](int bar, bool force) noexcept {
        if (!force && !at.endFill && bar + 1 >= at.bars)
            return SessionFill{};
        return SessionDrummer::planFill(ctx, style, drummer, bar, at.bars, at.region, force);
    };

    SessionFill fill = plan(at.bar, ctx.fillActive);
    if (ctx.fillLengthBeats <= 4 || at.isLast())
        return fill;

    // First bar of a two-bar fill: play through, the next bar brings the landing.
    const bool opensTwoBars = ctx.fillActive ? ctx.fillBarOffset == 0
                                             : !fill.active && plan(at.bar + 1, false).active;
    if (opensTwoBars)
    {
        fill           = plan(at.bar, true);
        if (fill.recording < 0) // a recorded one is as long as it is
            fill.startStep = 0;
        fill.landing   = FillLanding::None;
    }
    return fill;
}
} // namespace

void resolveSessionBar(CompositionContext& ctx,
                       const CompositionContext& globals,
                       const SongArranger* arranger,
                       const StyleLibrary& styles,
                       const DrummerLibrary& drummers,
                       bool prevBarFillForced) noexcept
{
    if (!ctx.session.enabled)
        return;

    const StyleModel&   style   = styles.get(ctx.styleIndex);
    const DrummerModel& drummer = drummers.get(ctx.drummerIndex);
    const RegionBar     at      = locateBar(ctx, arranger);

    auto contextAt = [&](int barIndex) noexcept {
        CompositionContext other = globals;
        other.barIndex = barIndex;
        if (arranger != nullptr)
            applyArrangerDecision(other, arranger->evaluateBar(barIndex));
        return other;
    };

    SessionBarState state{};
    state.barInRegion = at.bar;
    state.regionBars  = at.bars;

    if (ctx.enableFillLayer)
    {
        state.fill = fillLeadingOut(ctx, at, style, drummer);
        if (ctx.barIndex > 0)
        {
            CompositionContext before = contextAt(ctx.barIndex - 1);
            if (prevBarFillForced)
            {
                before.fillActive      = true;
                before.fillLengthBeats = std::min(before.fillLengthBeats, 4);
            }
            const SessionFill last = fillLeadingOut(before, locateBar(before, arranger), style, drummer);
            if (last.active)
            {
                state.landing     = last.landing;
                state.landingSeed = last.seed;
                state.landingRecorded = last.recording >= 0;
            }
        }
    }

    // A new part announces itself even when nothing led into it.
    if (state.landing == FillLanding::None && ctx.crashOnDownbeat && ctx.familyEnabled[4]
        && sectionProfile(ctx.sectionIndex).allowCrashDownbeat)
    {
        state.landing     = FillLanding::Crash;
        state.landingSeed = proceduralHash(ctx.session.fillSeed, static_cast<uint32_t>(at.region + 1), 0u);
    }

    // Two fills in a row: the hands finish the first one before they start the next.
    if (state.fill.active)
        state.fill.startStep = std::max(state.fill.startStep,
                                        SessionDrummer::firstStepAfterLanding(ctx, style, drummer, state.landing, state.landingSeed));

    if (ctx.enableFillLayer && !ctx.fillActive)
        state.midFill = SessionDrummer::planMidBarFill(ctx, style, drummer, at.bar, at.bars, at.region,
                                                       state.landing, state.landingSeed);

    if (arranger != nullptr)
    {
        const int    barsLeft = at.bars - at.bar;
        const double length   = std::clamp(static_cast<double>(at.bars) * 0.5, 1.0, 8.0);
        const double start    = static_cast<double>(barsLeft) * kBeatsPerBar - length;
        if (start < kBeatsPerBar)
        {
            state.glideTarget    = SessionDrummer::intensity(contextAt(ctx.barIndex + barsLeft));
            state.glideStartBeat = start;
            state.glideBeats     = length;
        }
    }

    ctx.session.bar = state;
}

} // namespace groovemind
