// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "TrackFollower.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace groovemind
{

namespace
{
constexpr double kBeatsPerBar = 4.0;
constexpr double kSlackBeats  = 0.10;    // hosts start and loop a little beside the barline
constexpr double kJumpBeats   = 0.25;    // less than that is rounding, or a change of tempo
constexpr double kRounding    = 0.002;   // of the positions hosts report
constexpr double kCycleRest   = 16.5;    // beats a cycle may be silent at its end. More than that may be a muted track
constexpr double kNever       = -1.0e9;
constexpr float  kNoSignal    = 5.0e-4f; // -66 dB
constexpr float  kFaintDb     = -60.0f;  // hum, hiss and the tail of a reverb
constexpr float  kRangeDb     = 20.0f;   // this far below the loud ones an onset is no accent any more
constexpr float  kAlike       = 0.75f;   // bars that have this much in common go the same way
constexpr float  kSoftBars    = 0.20f;   // how much of the way a soft bar is measured by the loud notes of the region
constexpr float  kNoiseDb     = 45.0f;   // this far below them there is only fret noise and the like

// Whether two hearings of a bar tell the same story: they never match to the last millisecond.
bool sameStory(const HeardBar& a, const HeardBar& b) noexcept
{
    const int audible = std::max(a.loudest(), b.loudest()) - static_cast<int>(2.0f * kRangeDb);
    auto contains = [&](const HeardBar& all, const HeardBar& some) noexcept {
        for (int t = 0; t < HeardBar::kTicks; ++t)
        {
            const int level = some.level[static_cast<size_t>(t)];
            if (level == 0 || level < audible)
                continue;
            bool found = false;
            for (int o = std::max(0, t - 1); o <= std::min(HeardBar::kTicks - 1, t + 1); ++o)
            {
                const int other = all.level[static_cast<size_t>(o)];
                found = found || (other != 0 && std::abs(other - level) <= 6);
            }
            if (!found)
                return false;
        }
        return true;
    };
    return contains(a, b) && contains(b, a);
}

float metricWeight(int step, int steps) noexcept
{
    const int perBeat = steps / 4, sub = step % perBeat;
    return step == 0 ? 1.0f : sub == 0 ? 0.92f : sub == 2 ? 0.85f : 0.70f;
}

// How much two bars have in common [0..1]. Nothing in both is the same, too.
template <typename Steps>
float likeness(const Steps& a, const Steps& b, int steps) noexcept
{
    float common = 0.0f, all = 0.0f;
    for (int st = 0; st < steps; ++st)
    {
        const auto  i = static_cast<size_t>(st);
        const float w = metricWeight(st, steps);
        common += w * std::min(a[i], b[i]);
        all    += w * std::max(a[i], b[i]);
    }
    return all > 0.0f ? common / all : 1.0f;
}

// The bar to expect in place of one that has not been heard yet: music repeats itself, so it is the
// one that came next when the last bars went the way they just did. -1 = no idea.
int foreseen(const HeardTrack& track, int bar) noexcept
{
    constexpr int kBack = 16, kContext = 4, kSteps = 16;
    if (bar < 1 || !track.heard(bar - 1))
        return -1;

    std::array<std::array<float, kSteps>, kBack + kContext + 1> shape{}; // [1] = the bar before
    std::array<bool, kBack + kContext + 1> known{};
    for (int back = 1; back <= kBack + kContext && back <= bar; ++back)
    {
        const auto b = static_cast<size_t>(back);
        known[b] = track.heard(bar - back);
        const HeardBar heard = track.bar(bar - back);
        const int loudest = heard.loudest();
        for (int t = 0; t < HeardBar::kTicks; ++t)
        {
            const int level = heard.level[static_cast<size_t>(t)];
            const int step  = (t * kSteps + HeardBar::kTicks / 2) / HeardBar::kTicks;
            if (level > 0 && step < kSteps)
                shape[b][static_cast<size_t>(step)] = std::max(shape[b][static_cast<size_t>(step)],
                    1.0f - std::min(1.0f, static_cast<float>(loudest - level) / (2.0f * kRangeDb)));
        }
    }

    int   best      = -1;
    float bestScore = 0.0f;
    for (int back = 1; back <= kBack && back <= bar; ++back)
    {
        if (!known[static_cast<size_t>(back)])
            continue;
        int same = 0;
        while (same < kContext && known[static_cast<size_t>(back + 1 + same)] && known[static_cast<size_t>(1 + same)]
               && likeness(shape[static_cast<size_t>(1 + same)], shape[static_cast<size_t>(back + 1 + same)], kSteps) >= kAlike)
            ++same;
        // Where the music does not tell, four bars are the most likely period.
        const float score = static_cast<float>(same) + (back % 4 == 0 ? 0.6f : back % 2 == 0 ? 0.3f : 0.1f)
                          - 0.005f * static_cast<float>(back);
        if (score > bestScore)
        {
            bestScore = score;
            best      = bar - back;
        }
    }
    return best;
}
} // namespace

// ---------------------------------------------------------------------------
// HeardBar, HeardTrack
// ---------------------------------------------------------------------------
uint8_t HeardBar::fromDb(float db) noexcept
{
    return static_cast<uint8_t>(std::clamp(std::lround(2.0f * db) + 200L, 1L, 255L));
}

uint8_t HeardBar::loudest() const noexcept
{
    return *std::max_element(level.begin(), level.end());
}

bool HeardTrack::heard(int bar) const noexcept
{
    return bar >= 0 && bar < kMaxBars && bars_[static_cast<size_t>(bar)].heard.load(std::memory_order_acquire);
}

HeardBar HeardTrack::bar(int bar) const noexcept
{
    HeardBar out{};
    if (!heard(bar))
        return out;
    const auto& levels = bars_[static_cast<size_t>(bar)].levels;
    for (size_t w = 0; w < levels.size(); ++w)
    {
        const uint64_t word = levels[w].load(std::memory_order_relaxed);
        std::memcpy(out.level.data() + 8 * w, &word, 8);
    }
    return out;
}

int HeardTrack::barsHeard() const noexcept
{
    int count = 0;
    for (int bar = 0; bar < kMaxBars; ++bar)
        count += heard(bar) ? 1 : 0;
    return count;
}

void HeardTrack::store(int bar, const HeardBar& what) noexcept
{
    if (bar < 0 || bar >= kMaxBars)
        return;
    auto& into = bars_[static_cast<size_t>(bar)];
    for (size_t w = 0; w < into.levels.size(); ++w)
    {
        uint64_t word = 0;
        std::memcpy(&word, what.level.data() + 8 * w, 8);
        into.levels[w].store(word, std::memory_order_relaxed);
    }
    into.heard.store(true, std::memory_order_release);
    generation_.fetch_add(1u, std::memory_order_acq_rel);
}

void HeardTrack::forget() noexcept
{
    for (int bar = 0; bar < kMaxBars; ++bar)
        bars_[static_cast<size_t>(bar)].heard.store(false, std::memory_order_release);
    generation_.fetch_add(1u, std::memory_order_acq_rel);
}

// ---------------------------------------------------------------------------
// TrackListener
// ---------------------------------------------------------------------------
void TrackListener::prepare(double sampleRate)
{
    detector_.prepare(sampleRate);
    quietAfter_ = static_cast<int>(0.5 * sampleRate);
    atJump_     = static_cast<int>(0.025 * sampleRate);
    reset();
}

void TrackListener::reset() noexcept
{
    detector_.reset();
    now_ = last_ = Bar{};
    end_          = 0.0;
    endSample_    = 0;
    soundedAt_    = kNever;
    resting_      = true;
    quietFor_     = quietAfter_;
    stretchCount_ = 0;
    silent_.fill(0u);
}

double TrackListener::beatAt(int64_t sample) const noexcept
{
    int i = stretchCount_ - 1;
    while (i > 0 && stretches_[static_cast<size_t>(i)].from > sample)
        --i;
    if (i < 0)
        return 0.0;
    const Stretch& s = stretches_[static_cast<size_t>(i)];
    return s.beat + static_cast<double>(sample - s.from) * s.beatsPerSample;
}

void TrackListener::listen(const float* left, const float* right, int count, double beat, double beatsPerSample,
                           HeardTrack& track) noexcept
{
    if (count <= 0 || beatsPerSample <= 0.0)
        return;
    const bool jumped = resting_ || std::abs(beat - end_) > kJumpBeats;
    if (resting_)
    {
        reset();
        resting_ = false;
    }

    const int64_t start = detector_.samplesSeen();
    const bool steady = stretchCount_ > 0 && !jumped && std::abs(beatAt(start) - beat) < kRounding
        && std::abs(beatsPerSample / stretches_[static_cast<size_t>(stretchCount_ - 1)].beatsPerSample - 1.0) < 1.0e-3;
    if (!steady)
    {
        if (stretchCount_ == static_cast<int>(stretches_.size()))
        {
            std::move(stretches_.begin() + 1, stretches_.end(), stretches_.begin());
            --stretchCount_;
        }
        stretches_[static_cast<size_t>(stretchCount_++)] = { start, beat, beatsPerSample };
    }

    for (int done = 0; done < count;)
    {
        const double at    = beat + done * beatsPerSample;
        const int    bar   = static_cast<int>(std::floor(at / kBeatsPerBar + 1.0e-9));
        const bool   lands = jumped && done == 0;
        if (bar != now_.index || lands)
            turnTo(bar, at, lands, track);
        const double toBarline = ((bar + 1) * kBeatsPerBar - at) / beatsPerSample;
        const int    n         = std::clamp(static_cast<int>(std::ceil(std::min(toBarline, 1.0e6) - 1.0e-6)), 1, count - done);

        float peak = 0.0f;
        for (int i = done; i < done + n; ++i)
            peak = std::max({ peak, std::abs(left[i]), std::abs(right[i]) });
        const bool sounds = peak > kNoSignal;
        quietFor_   = sounds ? 0 : std::min(quietFor_ + n, quietAfter_);
        now_.signal = now_.signal || sounds;

        detector_.process(left + done, right + done, n, [this](const Onset& onset) noexcept { enter(onset); });
        done += n;
        end_ = beat + done * beatsPerSample;
        endSample_ = detector_.samplesSeen();
        if (sounds)
            soundedAt_ = end_;
        if (last_.index >= 0 && detector_.samplesSeen() >= last_.settled)
        {
            file(last_, track);
            last_.index = -1;
        }
    }
}

void TrackListener::rest(HeardTrack& track) noexcept
{
    if (resting_)
        return;
    // The detector is a moment behind. Silence brings out what it has not reported yet.
    constexpr std::array<float, 256> kSilence{};
    for (int left = detector_.delay(); left > 0; left -= static_cast<int>(kSilence.size()))
        detector_.process(kSilence.data(), kSilence.data(), std::min(left, static_cast<int>(kSilence.size())),
                          [this](const Onset& onset) noexcept { enter(onset); });
    turnTo(-1, 0.0, true, track);
    turnTo(-1, 0.0, true, track); // the bar that has just ended, too
    resting_  = true;
    quietFor_ = quietAfter_;
}

void TrackListener::turnTo(int bar, double beat, bool jumped, HeardTrack& track) noexcept
{
    if (last_.index >= 0)
        file(last_, track);
    last_.index = -1;

    if (now_.whole && now_.index >= 0 && end_ > (now_.index + 1) * kBeatsPerBar - kSlackBeats)
    {
        last_         = now_;
        last_.settled = endSample_ + detector_.delay();
        if (!track.heard(last_.index)) // in time for the bar that begins, see foreseen()
            file(last_, track);
    }
    if (jumped)
    {
        // The music may go on after the jump. That makes a rest of the end of a cycle, but not of a
        // whole song that has gone by without a sound: not every host says when it stops.
        if (end_ - soundedAt_ > kCycleRest)
        {
            silent_.fill(0u);
            if (!last_.signal)
                last_.index = -1;
        }
        soundedAt_ = kNever;
    }
    now_       = Bar{};
    now_.index = bar;
    now_.whole = bar >= 0 && beat - bar * kBeatsPerBar < kSlackBeats;
    now_.cutIn = jumped;
    now_.late  = jumped && beat - bar * kBeatsPerBar > kRounding;
    now_.from  = detector_.samplesSeen();
}

void TrackListener::enter(const Onset& onset) noexcept
{
    int64_t sample = onset.sample;
    if (now_.cutIn && sample < now_.from && now_.from - sample <= atJump_)
        sample = now_.from;
    const double beat = beatAt(sample);
    auto tickIn = [beat](const Bar& bar) noexcept {
        return std::lround((beat - bar.index * kBeatsPerBar) * HeardBar::kTicksPerBeat);
    };
    const bool onTheOne = now_.whole && tickIn(now_) == 0; // or a hair before
    Bar& bar = sample >= now_.from || onTheOne ? now_ : last_;
    if (bar.index < 0 || onset.levelDb < kFaintDb)
        return;
    uint8_t& there = bar.heard.level[static_cast<size_t>(std::clamp(tickIn(bar), 0L, HeardBar::kTicks - 1L))];
    there = std::max(there, HeardBar::fromDb(onset.levelDb));
}

void TrackListener::file(const Bar& bar, HeardTrack& track) noexcept
{
    if (bar.index < 0 || bar.index >= HeardTrack::kMaxBars)
        return;
    const auto     word = static_cast<size_t>(bar.index / 64);
    const uint64_t bit  = uint64_t{ 1 } << (bar.index % 64);
    if (!bar.signal)
    {
        silent_[word] |= bit;
        return;
    }

    // Silence is only a rest once the music goes on. Until then the track may just as well be muted
    // or not connected, and what is known about it stays.
    silent_[word] &= ~bit;
    for (int b = 0; b < HeardTrack::kMaxBars; ++b)
    {
        const bool rested = (silent_[static_cast<size_t>(b / 64)] >> (b % 64) & 1u) != 0u;
        if (rested && (!track.heard(b) || track.bar(b).loudest() > 0))
            track.store(b, HeardBar{});
    }
    silent_.fill(0u);

    HeardBar heard = bar.heard;
    if (track.heard(bar.index))
    {
        // Two things are better taken from the last time: what a jump cut into, which looks like an
        // onset, and what the detector could not tell yet when the song went elsewhere. Where nothing
        // sounds after a jump, the jump cut into nothing: a downbeat that is gone has been taken out.
        const HeardBar before = track.bar(bar.index);
        const bool     cut    = bar.cutIn && (bar.late || heard.level[0] > 0 || heard.level[1] > 0);
        const double unsure = static_cast<double>(std::max<int64_t>(0, bar.settled - detector_.samplesSeen()))
                            * stretches_[static_cast<size_t>(std::max(0, stretchCount_ - 1))].beatsPerSample * HeardBar::kTicksPerBeat;
        for (int t = 0; t < HeardBar::kTicks; ++t)
            if ((cut && t < 2) || t >= HeardBar::kTicks - unsure)
                heard.level[static_cast<size_t>(t)] = before.level[static_cast<size_t>(t)];
        if (sameStory(before, heard))
            return;
    }
    track.store(bar.index, heard);
}

// ---------------------------------------------------------------------------
// FollowedRegion
// ---------------------------------------------------------------------------
FollowedRegion::FollowedRegion(const HeardTrack& track, int firstBar, int bars, const FollowGrid& grid) noexcept
    : steps_(grid.steps), bars_(std::clamp(bars, 0, kMaxBars))
{
    // The step each tick is closest to; steps_ is the next downbeat.
    std::array<int, HeardBar::kTicks> nearest{};
    for (int t = 0; t < HeardBar::kTicks; ++t)
    {
        nearest[static_cast<size_t>(t)] = steps_;
        float closest = static_cast<float>(HeardBar::kTicks - t);
        for (int st = 0; st < steps_; st += grid.stride)
        {
            const float apart = std::abs(static_cast<float>(t) - grid.tick[static_cast<size_t>(st)]);
            if (apart < closest)
            {
                closest = apart;
                nearest[static_cast<size_t>(t)] = st;
            }
        }
    }

    // One bar of run-up, then the region.
    std::array<uint8_t, (kMaxBars + 1) * FollowGrid::kMaxSteps> level{};
    const int end = (bars_ + 1) * steps_;
    for (int b = -1; b < bars_; ++b)
    {
        int from = firstBar + b;
        if (!track.heard(from))
            from = b < 0 ? -1 : foreseen(track, from);
        if (from < 0)
            continue;
        if (b >= 0)
            known_[static_cast<size_t>(b)] = true;
        const HeardBar heard = track.bar(from);
        for (int t = 0; t < HeardBar::kTicks; ++t)
        {
            const int i = (b + 1) * steps_ + nearest[static_cast<size_t>(t)];
            if (i < end)
                level[static_cast<size_t>(i)] = std::max(level[static_cast<size_t>(i)], heard.level[static_cast<size_t>(t)]);
        }
    }

    // What counts as loud from step `from` to `to`: one onset in seven is louder. 0 = nothing plays.
    auto loudIn = [&](int from, int to) noexcept {
        std::array<int, 256> histogram{};
        int onsets = 0;
        for (int i = from; i < to; ++i)
        {
            if (level[static_cast<size_t>(i)] == 0)
                continue;
            ++histogram[level[static_cast<size_t>(i)]];
            ++onsets;
        }
        if (onsets == 0)
            return 0;
        int loud = 255;
        for (int above = histogram[255]; above * 7 < onsets;)
            above += histogram[static_cast<size_t>(--loud)];
        return loud;
    };
    const int loudest = loudIn(steps_, end);
    if (loudest == 0)
        return;

    // A soft passage has accents of its own, though they weigh less than those of a loud one.
    std::array<float, (kMaxBars + 1) * FollowGrid::kMaxSteps> strength{};
    for (int from = 0; from < end; from += steps_)
    {
        const int   own  = loudIn(from, from + steps_);
        const float loud = static_cast<float>(own) + kSoftBars * static_cast<float>(loudest - own);
        for (int i = from; i < from + steps_; ++i)
        {
            const auto at = static_cast<float>(level[static_cast<size_t>(i)]);
            if (at > 0.0f && static_cast<float>(loudest) - at <= 2.0f * kNoiseDb)
                strength[static_cast<size_t>(i)] = std::clamp(1.0f - (loud - at) / (2.0f * kRangeDb), 0.0f, 1.0f);
        }
    }

    // An accent stands out from the notes within a beat of it, all the more after a pause.
    const int perBeat = steps_ / 4;
    for (int i = steps_; i < end; ++i)
    {
        const float own = strength[static_cast<size_t>(i)];
        if (own <= 0.0f)
            continue;
        float around = 0.0f;
        int   count  = 0;
        for (int o = std::max(0, i - perBeat); o <= std::min(end - 1, i + perBeat); ++o)
        {
            if (o == i || strength[static_cast<size_t>(o)] <= 0.0f)
                continue;
            around += strength[static_cast<size_t>(o)];
            ++count;
        }
        if (count > 0)
            around /= static_cast<float>(count);
        bool paused = true;
        for (int o = std::max(0, i - (perBeat + 1) / 2); o < i; ++o)
            paused = paused && strength[static_cast<size_t>(o)] <= 0.0f;
        const float accent = own * (0.70f + 0.45f * (own - around)) * (paused ? 1.15f : 1.0f);
        accents_[static_cast<size_t>(i / steps_ - 1)][static_cast<size_t>(i % steps_)] = std::min(accent, 1.0f);
    }
    shareAmongAlike();
}

void FollowedRegion::shareAmongAlike() noexcept
{
    constexpr float kAccent = 0.28f; // weaker ones go with the flow

    std::array<int, kMaxBars> group{}; // the first bar that went the same way
    for (int b = 0; b < bars_; ++b)
    {
        group[static_cast<size_t>(b)] = b;
        float best = kAlike;
        for (int o = 0; o < b && known_[static_cast<size_t>(b)]; ++o)
        {
            if (group[static_cast<size_t>(o)] != o || !known_[static_cast<size_t>(o)])
                continue;
            const float alike = likeness(accents_[static_cast<size_t>(o)], accents_[static_cast<size_t>(b)], steps_);
            if (alike >= best)
            {
                best = alike;
                group[static_cast<size_t>(b)] = o;
            }
        }
    }

    const auto own = accents_;
    for (int b = 0; b < bars_; ++b)
    {
        Steps& shared = accents_[static_cast<size_t>(b)];
        if (!known_[static_cast<size_t>(b)])
            continue;
        shared.fill(0.0f);
        int count = 0;
        for (int o = 0; o < bars_; ++o)
        {
            if (group[static_cast<size_t>(o)] != group[static_cast<size_t>(b)])
                continue;
            ++count;
            for (size_t i = 0; i < shared.size(); ++i)
                shared[i] += own[static_cast<size_t>(o)][i];
        }
        for (float& accent : shared)
        {
            accent /= static_cast<float>(count);
            if (accent < kAccent)
                accent = 0.0f;
        }
    }
}

} // namespace groovemind
