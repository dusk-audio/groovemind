// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// TrackFollowerTest.cpp — Playing along with another track: hearing where its notes begin, filing
// them under the bars of the song, taking the kick to its accents, and all of it in the engine.

#include "DrummerEngine.hpp"
#include "MidiFileReader.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace groovemind;

namespace
{
int gFailures = 0;

void check(bool cond, const std::string& msg)
{
    if (!cond)
    {
        std::cerr << "FAIL: " << msg << "\n";
        ++gFailures;
    }
}

const StyleLibrary   kStyles;
const DrummerLibrary kDrummers;

constexpr double kRate = 48000.0;
constexpr int    kPop  = 1;

using Steps = std::set<int>;
using Bar   = std::map<int, float>;   // sixteenth -> dB
using Part  = std::vector<Bar>;

Bar accents(const Steps& steps, float db = 0.0f)
{
    Bar bar;
    for (const int step : steps)
        bar[step] = db;
    return bar;
}

Part times(int count, const Part& bars)
{
    Part part;
    for (int i = 0; i < count; ++i)
        part.insert(part.end(), bars.begin(), bars.end());
    return part;
}

std::string text(const Steps& steps)
{
    std::string s;
    for (const int step : steps)
        s += " " + std::to_string(step);
    return s.empty() ? " none" : s;
}

bool contains(const Steps& all, const Steps& some)
{
    return std::includes(all.begin(), all.end(), some.begin(), some.end());
}

// ---------------------------------------------------------------------------
// Sound
// ---------------------------------------------------------------------------
struct Note
{
    double sec = 0.0;
    float  db  = 0.0f;
    double hz  = 55.0;
};

// Plucked strings that ring on for a while.
std::vector<float> pluck(const std::vector<Note>& notes, double seconds, double rate)
{
    std::vector<float> audio(static_cast<size_t>(seconds * rate), 0.0f);
    for (const Note& note : notes)
    {
        const auto   from = static_cast<size_t>(std::max(0.0, std::round(note.sec * rate)));
        const auto   to   = std::min(audio.size(), from + static_cast<size_t>(0.6 * rate));
        const double gain = 0.2 * std::pow(10.0, note.db / 20.0);
        for (size_t i = from; i < to; ++i)
        {
            const double t = static_cast<double>(i - from) / rate;
            double y = 0.0;
            for (int k = 1; k <= 12 && k * note.hz < 0.4 * rate; ++k)
                y += std::sin(6.283185307 * note.hz * k * t + 0.3 * k) / k * std::exp(-t * (2.5 + 1.8 * k));
            audio[i] += static_cast<float>(gain * y * std::min(1.0, t / 0.002) * std::min(1.0, (0.6 - t) / 0.02));
        }
    }
    return audio;
}

std::vector<float> perform(const Part& part, double bpm, double rate, double firstBeat = 0.0)
{
    static constexpr double kRoots[] = { 55.0, 65.4, 49.0, 73.4 };
    std::vector<Note> notes;
    for (size_t b = 0; b < part.size(); ++b)
        for (const auto& [step, db] : part[b])
            notes.push_back({ (firstBeat + 4.0 * static_cast<double>(b) + 0.25 * step) * 60.0 / bpm, db, kRoots[b % 4] });
    return pluck(notes, (firstBeat + 4.0 * static_cast<double>(part.size())) * 60.0 / bpm, rate);
}

std::vector<Onset> onsetsIn(const std::vector<float>& left, const std::vector<float>& right, double rate, int block)
{
    OnsetDetector detector;
    detector.prepare(rate);
    std::vector<Onset> found;
    for (size_t at = 0; at < left.size(); at += static_cast<size_t>(block))
        detector.process(left.data() + at, right.data() + at, static_cast<int>(std::min(left.size() - at, static_cast<size_t>(block))),
                         [&](const Onset& onset) { found.push_back(onset); });
    return found;
}

void testOnsetsAreFoundAtAnyRate()
{
    std::vector<Note> notes;
    const float levels[] = { 0.0f, -8.0f, -4.0f, -12.0f };
    for (int i = 0; i < 24; ++i)
        notes.push_back({ 0.25 + 0.21 * i, levels[i % 4], 55.0 * std::pow(2.0, (i * 5 % 12) / 12.0) });
    for (const double rate : { 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        const auto audio = pluck(notes, 6.0, rate);
        const auto found = onsetsIn(audio, audio, rate, 512);
        const std::string where = " at " + std::to_string(static_cast<int>(rate)) + " Hz";
        std::set<size_t> met;
        for (const Onset& onset : found)
        {
            const double sec  = static_cast<double>(onset.sample) / rate;
            const auto   note = std::find_if(notes.begin(), notes.end(), [sec](const Note& n) { return std::abs(n.sec - sec) < 0.016; });
            if (note != notes.end())
                check(met.insert(static_cast<size_t>(note - notes.begin())).second, "Every note counts once" + where);
            else
                check(onset.levelDb < -40.0f, "What is no note is faint" + where + " (" + std::to_string(onset.levelDb) + " dB)");
        }
        check(met.size() == notes.size(), "Every note is found when it begins" + where + " (" + std::to_string(met.size()) + ")");
        OnsetDetector detector;
        detector.prepare(rate);
        check(detector.delay() < 0.15 * rate, "Onsets are known soon after they happen" + where);
    }
}

void testOnsetsDoNotDependOnBlocks()
{
    const auto audio = perform(times(2, { accents({ 0, 3, 6, 10, 13 }) }), 118.0, kRate);
    const auto whole = onsetsIn(audio, audio, kRate, static_cast<int>(audio.size()));
    for (const int block : { 1, 17, 512, 4096 })
    {
        const auto cut = onsetsIn(audio, audio, kRate, block);
        check(cut.size() == whole.size() && std::equal(cut.begin(), cut.end(), whole.begin(), [](const Onset& a, const Onset& b) {
                  return a.sample == b.sample && a.levelDb == b.levelDb;
              }), "Onsets do not depend on the block size " + std::to_string(block));
    }
}

void testLevelsAreRelative()
{
    const Part part = times(2, { { { 0, 0.0f }, { 4, -10.0f }, { 8, -5.0f }, { 12, 0.0f } } });
    const auto loud = perform(part, 100.0, kRate);
    auto quiet = loud, inverted = loud;
    for (float& x : quiet)    x *= 0.1f; // -20 dB
    for (float& x : inverted) x = -x;
    const auto a = onsetsIn(loud, loud, kRate, 512), b = onsetsIn(quiet, quiet, kRate, 512), c = onsetsIn(loud, inverted, kRate, 512);
    check(a.size() == 8 && b.size() == a.size() && c.size() == a.size(), "Quiet tracks and wide ones are heard as well");
    for (size_t i = 0; i < std::min({ a.size(), b.size(), c.size() }); ++i)
    {
        check(a[i].levelDb - b[i].levelDb > 15.0f && a[i].levelDb - b[i].levelDb < 30.0f, "A track 20 dB down is heard softer");
        check(std::abs(a[i].levelDb - c[i].levelDb) < 0.5f, "Opposite phases do not cancel");
        check(i % 4 != 1 || a[i].levelDb < a[i - 1].levelDb - 4.0f, "Soft notes are softer");
    }
}

void testSteadySoundsHaveNoOnsets()
{
    std::vector<float> tone(static_cast<size_t>(4.0 * kRate)), noise(tone.size()), silence(tone.size(), 0.0f);
    uint32_t random = 7u;
    for (size_t i = 0; i < tone.size(); ++i)
    {
        const double t = static_cast<double>(i) / kRate;
        tone[i]  = static_cast<float>(0.2 * std::sin(6.283185307 * (220.0 * t + 0.4 * std::sin(6.283185307 * 5.0 * t)))); // vibrato
        random   = random * 1664525u + 1013904223u;
        noise[i] = 0.1f * (static_cast<float>(random >> 8) / 8388608.0f - 1.0f);
    }
    for (const auto& [sound, name] : { std::pair{ &tone, "A held note" }, std::pair{ &noise, "Noise" }, std::pair{ &silence, "Silence" } })
    {
        int later = 0;
        for (const Onset& onset : onsetsIn(*sound, *sound, kRate, 512))
            later += onset.sample > static_cast<int64_t>(0.2 * kRate) && onset.levelDb > -30.0f ? 1 : 0;
        check(later == 0, std::string(name) + " has no onsets once it is there (" + std::to_string(later) + ")");
    }
}

// ---------------------------------------------------------------------------
// Listening
// ---------------------------------------------------------------------------
// A song with the track to follow, played the way a host does.
struct Tape
{
    std::vector<float> audio;
    double bpm = 120.0;

    double beatsPerSample() const { return bpm / 60.0 / kRate; }
    void play(TrackListener& ear, HeardTrack& track, double fromBeat, double toBeat, int block = 512, bool muted = false) const
    {
        std::vector<float> chunk(static_cast<size_t>(block));
        const auto total = static_cast<int64_t>(std::llround((toBeat - fromBeat) / beatsPerSample()));
        for (int64_t done = 0; done < total;)
        {
            const int    n    = static_cast<int>(std::min<int64_t>(block, total - done));
            const double beat = fromBeat + static_cast<double>(done) * beatsPerSample();
            const auto   at   = std::llround(beat / beatsPerSample());
            for (int i = 0; i < n; ++i)
            {
                const int64_t s = at + i;
                chunk[static_cast<size_t>(i)] = muted || s < 0 || s >= static_cast<int64_t>(audio.size()) ? 0.0f : audio[static_cast<size_t>(s)];
            }
            ear.listen(chunk.data(), chunk.data(), n, beat, beatsPerSample(), track);
            done += n;
        }
    }
};

// Where the loud notes of a heard bar are, in ticks.
Steps ticksOf(const HeardBar& bar)
{
    Steps ticks;
    for (int t = 0; t < HeardBar::kTicks; ++t)
        if (bar.level[static_cast<size_t>(t)] > 0 && bar.level[static_cast<size_t>(t)] + 50 > bar.loudest())
            ticks.insert(t);
    return ticks;
}

bool plays(const HeardTrack& track, int bar, const Bar& what)
{
    const Steps ticks = ticksOf(track.bar(bar));
    bool same = track.heard(bar) && ticks.size() == what.size();
    for (const auto& [step, db] : what)
        same = same && std::any_of(ticks.begin(), ticks.end(), [s = step](int t) { return std::abs(t - 6 * s) <= 1; });
    return same;
}

void testBarsBelongToTheSong()
{
    const Part part = { accents({ 0, 6, 10 }), accents({ 3, 8, 15 }), accents({ 2, 4, 12 }), accents({ 0, 14 }) };
    for (const double bpm : { 72.0, 120.0, 171.0 })
    {
        const Tape tape{ perform(part, bpm, kRate), bpm };
        for (const int block : { 64, 512, 2048 })
        {
            HeardTrack track;
            TrackListener ear;
            ear.prepare(kRate);
            tape.play(ear, track, 0.0, 16.0, block);
            check(ear.hears(), "The listener knows that there is something to hear");
            ear.rest(track);
            check(!ear.hears() && track.barsHeard() == 4, "Four bars are known after playing them once");
            for (int b = 0; b < 4; ++b)
                check(plays(track, b, part[static_cast<size_t>(b)]), "Bar " + std::to_string(b + 1) + " is heard as it is played at "
                          + std::to_string(static_cast<int>(bpm)) + " BPM:" + text(ticksOf(track.bar(b))));
        }
    }
}

void testOnlyWholeBarsCount()
{
    const Part part = times(4, { accents({ 0, 4, 7, 12 }) });
    const Tape tape{ perform(part, 120.0, kRate), 120.0 };
    HeardTrack track;
    TrackListener ear;
    ear.prepare(kRate);
    tape.play(ear, track, 5.0, 14.5); // from the middle of bar 2 to the middle of bar 4
    ear.rest(track);
    check(!track.heard(1) && plays(track, 2, part[2]) && !track.heard(3), "Bars that were not heard from end to end stay unknown");

    // Moving the playhead is the same as stopping there.
    tape.play(ear, track, 0.0, 2.0);
    tape.play(ear, track, 4.0, 8.0);
    ear.rest(track);
    check(!track.heard(0) && plays(track, 1, part[1]), "A jump leaves one bar and starts another");

    // Hosts start a little before or after the barline, and count in before the song begins.
    HeardTrack rounded;
    tape.play(ear, rounded, 4.02, 8.0);
    ear.rest(rounded);
    check(rounded.heard(1), "A start just behind the barline still counts");
    HeardTrack counted;
    tape.play(ear, counted, -4.0, 4.0);
    ear.rest(counted);
    check(counted.barsHeard() == 1 && plays(counted, 0, part[0]), "A count-in is no part of the song");
}

void testCyclesSettle()
{
    const Part part = { accents({ 0, 6, 10 }), accents({ 0, 3, 8, 14 }) };
    const Tape tape{ perform(part, 126.0, kRate), 126.0 };
    HeardTrack track;
    TrackListener ear;
    ear.prepare(kRate);
    tape.play(ear, track, 0.0, 8.0);
    tape.play(ear, track, 0.0, 8.0);
    const uint32_t once = track.generation();
    for (int turn = 0; turn < 4; ++turn)
        tape.play(ear, track, 0.0, 8.0, 512 + 37 * turn);
    ear.rest(track);
    check(track.barsHeard() == 2 && plays(track, 0, part[0]) && plays(track, 1, part[1]), "A cycle is heard like any other part");
    check(track.generation() == once, "Hearing the same again changes nothing");

    // The track plays something else now.
    const Tape edited{ perform({ part[0], accents({ 0, 5, 9, 14 }) }, 126.0, kRate), 126.0 };
    edited.play(ear, track, 0.0, 8.0);
    ear.rest(track);
    check(plays(track, 1, accents({ 0, 5, 9, 14 })) && plays(track, 0, part[0]), "A bar that has changed is heard anew");
}

void testTheLastNoteCounts()
{
    // It has only just begun when the song stops, and the detector is a moment behind.
    for (const double bpm : { 120.0, 171.0, 240.0 })
    {
        const Part part = { accents({ 0, 8 }), accents({ 0, 6, 15 }) };
        const Tape tape{ perform(part, bpm, kRate), bpm };
        HeardTrack track;
        TrackListener ear;
        ear.prepare(kRate);
        tape.play(ear, track, 0.0, 8.0);
        ear.rest(track);
        check(plays(track, 1, part[1]), "The last note before the end is heard at " + std::to_string(static_cast<int>(bpm)) + " BPM:" + text(ticksOf(track.bar(1))));
    }
}

void testADownbeatCanGo()
{
    const Tape with{ perform({ accents({ 0, 6, 10 }), accents({ 0, 8 }) }, 120.0, kRate), 120.0 };
    const Tape without{ perform({ accents({ 6, 10 }), accents({ 0, 8 }) }, 120.0, kRate), 120.0 };
    HeardTrack track;
    TrackListener ear;
    ear.prepare(kRate);
    with.play(ear, track, 0.0, 8.0);
    ear.rest(track);
    check(plays(track, 0, accents({ 0, 6, 10 })), "The downbeat is heard");
    with.play(ear, track, 0.04, 8.0);
    ear.rest(track);
    check(plays(track, 0, accents({ 0, 6, 10 })), "Whoever comes in behind it has not heard that it is gone");
    without.play(ear, track, 0.0, 8.0);
    ear.rest(track);
    check(plays(track, 0, accents({ 6, 10 })) && plays(track, 1, accents({ 0, 8 })), "Taken out of the track, it is gone:" + text(ticksOf(track.bar(0))));
}

void testSilenceIsARestOnlyInMusic()
{
    const Part part = { accents({ 0, 6 }), accents({ 0, 8 }), accents({ 0, 10 }) };
    const Tape tape{ perform(part, 120.0, kRate), 120.0 };
    HeardTrack track;
    TrackListener ear;
    ear.prepare(kRate);
    tape.play(ear, track, 0.0, 12.0);
    ear.rest(track);
    const uint32_t before = track.generation();
    tape.play(ear, track, 0.0, 12.0, 512, true); // somebody muted the track
    ear.rest(track);
    check(track.generation() == before && plays(track, 1, part[1]), "A muted track is not forgotten");

    const Tape paused{ perform({ part[0], {}, part[2] }, 120.0, kRate), 120.0 };
    HeardTrack rests;
    paused.play(ear, rests, 0.0, 8.0);
    ear.rest(rests);
    check(!rests.heard(1), "Silence may be the end of the track");
    paused.play(ear, track, 0.0, 12.0);
    ear.rest(track);
    check(track.heard(1) && ticksOf(track.bar(1)).empty() && plays(track, 2, part[2]), "Silence between notes is a rest");

    track.forget();
    check(track.barsHeard() == 0 && !track.heard(0) && track.bar(0).loudest() == 0, "Forgetting starts over");
}

void testSilenceBeforeAJump()
{
    // Not every host says that it has stopped before it starts over.
    Part part;
    for (int bar = 0; bar < 12; ++bar)
        part.push_back(accents({ 0, 3 + bar % 3, 9 + bar % 4 }));
    const Tape tape{ perform(part, 120.0, kRate), 120.0 };
    auto allKnown = [&part](const HeardTrack& track) {
        bool known = true;
        for (int bar = 0; bar < 12; ++bar)
            known = known && plays(track, bar, part[static_cast<size_t>(bar)]);
        return known;
    };
    HeardTrack track, fresh;
    TrackListener ear;
    ear.prepare(kRate);
    tape.play(ear, track, 0.0, 48.0);
    tape.play(ear, track, 0.0, 48.0, 512, true);
    tape.play(ear, track, 0.0, 6.0);
    check(allKnown(track), "What is known survives a time through without a sound");
    ear.rest(track);

    tape.play(ear, fresh, 0.0, 48.0, 512, true);
    tape.play(ear, fresh, 0.0, 6.0);
    check(plays(fresh, 0, part[0]) && fresh.barsHeard() == 1, "Bars that went by without a sound stay unknown");
    ear.rest(fresh);

    tape.play(ear, track, 0.0, 12.0);
    tape.play(ear, track, 12.0, 48.0, 512, true);
    tape.play(ear, track, 0.0, 6.0);
    check(allKnown(track), "A long silence up to a jump is no rest");
    ear.rest(track);

    // But a cycle may end in a rest.
    const Tape paused{ perform({ part[0], part[1], part[2], {} }, 120.0, kRate), 120.0 };
    for (int turn = 0; turn < 2; ++turn)
        paused.play(ear, track, 0.0, 16.0);
    check(plays(track, 2, part[2]) && track.heard(3) && ticksOf(track.bar(3)).empty(), "A cycle may end in a rest");
}

// ---------------------------------------------------------------------------
// Following
// ---------------------------------------------------------------------------
// The track as if it had been heard, `ticks` later than on the straight grid.
std::unique_ptr<HeardTrack> heard(const Part& part, const std::function<int(int)>& tickOf = [](int step) { return 6 * step; })
{
    auto track = std::make_unique<HeardTrack>();
    for (size_t b = 0; b < part.size(); ++b)
    {
        HeardBar bar{};
        for (const auto& [step, db] : part[b])
            bar.level[static_cast<size_t>(tickOf(step))] = HeardBar::fromDb(db);
        track->store(static_cast<int>(b), bar);
    }
    return track;
}

CompositionContext playing(int style = kPop, int drummer = 0)
{
    CompositionContext ctx{};
    ctx.styleIndex         = style;
    ctx.drummerIndex       = drummer;
    ctx.fillLengthBeats    = 0;
    ctx.session.enabled    = true;
    ctx.session.fillAmount = 0.0f;
    ctx.session.regionBars = 4;
    ctx.accentAmount       = 0.0f;
    ctx.bpm                = std::min(120.0, static_cast<double>(kStyles.get(style).tempoMaxBpm));
    return ctx;
}

ComposedBar asked(CompositionContext ctx, int bar)
{
    const CompositionContext globals = ctx;
    ctx.barIndex = bar;
    resolveSessionBar(ctx, globals, nullptr, kStyles, kDrummers);
    const auto& style = kStyles.get(ctx.styleIndex);
    ComposedBar out{};
    out.clear();
    out.subdivisions = style.subdivisions;
    SessionDrummer::compose(ctx, style, kDrummers.get(ctx.drummerIndex), out);
    return out;
}

template <typename Pred>
Steps stepsWhere(const ComposedBar& bar, Pred&& pred)
{
    Steps steps;
    for (int i = 0; i < bar.count; ++i)
        if (pred(bar.events[static_cast<size_t>(i)]))
            steps.insert(bar.events[static_cast<size_t>(i)].stepIndex);
    return steps;
}

Steps kicks(const ComposedBar& bar)
{
    return stepsWhere(bar, [](const DrumEvent& ev) { return ev.piece == DrumPiece::Kick; });
}

Steps kicksOf(const CompositionContext& ctx, int bar) { return kicks(asked(ctx, bar)); }

using Hits = std::vector<std::tuple<int, DrumPiece, float>>;
Hits hitsOf(const ComposedBar& bar, bool withKick = true)
{
    Hits hits;
    for (int i = 0; i < bar.count; ++i)
        if (const auto& ev = bar.events[static_cast<size_t>(i)]; !ev.muted && (withKick || ev.piece != DrumPiece::Kick))
            hits.emplace_back(ev.stepIndex, ev.piece, ev.velocity);
    std::sort(hits.begin(), hits.end());
    return hits;
}

int styleNamed(const std::string& id)
{
    for (int s = 0; s < kStyles.count(); ++s)
        if (kStyles.get(s).id == id)
            return s;
    check(false, "Style " + id + " exists");
    return 0;
}

void testKickGoesWithTheAccents()
{
    auto ctx = playing();
    ctx.complexity = 0.65f;
    const auto loud = heard(times(4, { accents({ 0, 3, 7, 10 }) }));
    ctx.follow = loud.get();
    check(kicksOf(ctx, 1) == Steps({ 0, 3, 7, 10 }), "The kick plays the accents:" + text(kicksOf(ctx, 1)));

    // How loud the track is does not matter, and neither do its soft notes.
    const auto quiet = heard(times(4, { accents({ 0, 3, 7, 10 }, -30.0f) }));
    ctx.follow = quiet.get();
    check(kicksOf(ctx, 1) == Steps({ 0, 3, 7, 10 }), "A quiet track has accents, too:" + text(kicksOf(ctx, 1)));
    Bar strummed;
    for (int step = 0; step < 16; ++step)
        strummed[step] = -12.0f;
    for (const int step : { 0, 3, 7, 10 })
        strummed[step] = 0.0f;
    const auto dense = heard(times(4, { strummed }));
    ctx.follow = dense.get();
    check(kicksOf(ctx, 1) == Steps({ 0, 3, 7, 10 }), "Soft notes are no accents:" + text(kicksOf(ctx, 1)));

    // A soft passage counts next to a loud one, fret noise does not.
    const Bar riff = accents({ 0, 3, 7, 10 }), softer = accents({ 0, 6, 11 }, -30.0f), noise = accents({ 1, 5, 13 }, -50.0f);
    const auto uneven = heard({ riff, softer, noise, riff });
    ctx.follow = uneven.get();
    check(contains(kicksOf(ctx, 1), { 0, 6, 11 }), "Soft passages have accents, too:" + text(kicksOf(ctx, 1)));
    const Steps besideNoise = kicksOf(ctx, 2);
    ctx.follow = nullptr;
    check(besideNoise == kicksOf(ctx, 2), "Noise has none:" + text(besideNoise));

    // Busier parts take more of them, the clearest first.
    const auto ladder = heard(times(4, { Bar{ { 0, 0.0f }, { 3, -2.0f }, { 6, -5.0f }, { 9, -8.0f } } }));
    ctx.follow = ladder.get();
    Steps before;
    for (const auto& [complexity, expected] : { std::pair{ 0.05f, Steps{ 0 } }, std::pair{ 0.30f, Steps{ 0, 3 } },
                                                std::pair{ 0.45f, Steps{ 0, 3, 6 } }, std::pair{ 0.65f, Steps{ 0, 3, 6, 9 } } })
    {
        ctx.complexity = complexity;
        const auto now = kicksOf(ctx, 1);
        check(now == expected && contains(now, before), "Complexity adds accents by strength:" + text(now));
        before = now;
    }
}

void testOnlyTheKickFollows()
{
    const auto track = heard(times(8, { accents({ 0, 3, 7, 10, 14 }) }));
    for (int s = 0; s < kStyles.count(); ++s)
    {
        auto ctx = playing(s);
        ctx.session.fillAmount = 0.9f;
        ctx.complexity = 0.8f;
        const std::string where = " (" + kStyles.get(s).name + ")";
        int moved = 0;
        for (int bar = 0; bar < 8; ++bar)
        {
            ctx.follow = nullptr;
            const auto alone = asked(ctx, bar);
            ctx.follow = track.get();
            const auto along = asked(ctx, bar);
            const auto rhythmOf = [](const ComposedBar& b) {
                Hits hits;
                for (const auto& [step, piece, velocity] : hitsOf(b, false)) // the hat leans on the kick a little
                    hits.emplace_back(step, piece, 0.0f);
                return hits;
            };
            check(rhythmOf(alone) == rhythmOf(along), "Hands and fills do what they always do" + where);
            moved += kicks(alone) != kicks(along) ? 1 : 0;
        }
        check(moved > 0, "The kick goes somewhere else" + where);
        for (const float off : { 0.0f, 1.0f })
        {
            const HeardTrack nothing;
            ctx.follow       = off > 0.0f ? &nothing : track.get();
            ctx.followAmount = off;
            const auto some = asked(ctx, 2);
            ctx.follow = nullptr;
            check(hitsOf(some) == hitsOf(asked(ctx, 2)), "Without a track or an amount nothing changes" + where);
        }
    }

    // Where the track has nothing for a kick the part is the drummer's own.
    auto ctx = playing();
    const auto rests = heard({ accents({ 0, 3, 7 }), {}, accents({ 4, 12 }), accents({ 0 }) });
    for (int bar = 1; bar < 4; ++bar)
    {
        ctx.follow = nullptr;
        const auto alone = asked(ctx, bar);
        ctx.follow = rests.get();
        check(hitsOf(alone) == hitsOf(asked(ctx, bar)), "Rests and backbeats leave the part alone (bar " + std::to_string(bar + 1) + ")");
    }

    // Steps somebody typed in are meant that way.
    ctx.session.manualPattern = true;
    ctx.session.manual.kick   = 0x0101u;
    ctx.follow                = track.get();
    check(kicksOf(ctx, 1) == Steps({ 0, 8 }), "A manual pattern does not follow");
}

void testPulseStays()
{
    auto ctx = playing(styleNamed("electronic"));
    const auto track = heard(times(4, { accents({ 2, 7, 10 }) }));
    ctx.follow = track.get();
    Steps before = { 0, 4, 8, 12 };
    for (const float complexity : { 0.0f, 0.4f, 0.7f, 1.0f })
    {
        ctx.complexity = complexity;
        const auto now = kicksOf(ctx, 2);
        check(contains(now, before), "Four on the floor goes on, accents come on top:" + text(now));
        before = now;
    }
    check(contains(before, { 2, 7, 10 }), "All accents fit in at full complexity:" + text(before));

    ctx = playing();
    ctx.session.kickSnarePattern = 7; // double-time: a kick on every beat
    ctx.follow = track.get();
    check(contains(kicksOf(ctx, 1), { 0, 4, 8, 12 }), "So does a pattern with a pulse");
}

void testPushTakesTheDownbeat()
{
    auto ctx = playing();
    const auto track = heard(times(4, { accents({ 6, 11, 15 }) }));
    ctx.follow = track.get();
    for (const float complexity : { 0.05f, 0.3f, 0.5f, 0.8f })
    {
        ctx.complexity = complexity;
        check(contains(kicksOf(ctx, 0), { 0, 15 }), "A region starts on its downbeat:" + text(kicksOf(ctx, 0)));
        for (int bar = 1; bar < 4; ++bar)
            check(kicksOf(ctx, bar).count(0) == 0 && kicksOf(ctx, bar).count(15) == 1,
                  "The kick comes in early with the band:" + text(kicksOf(ctx, bar)));
    }
    ctx.followAmount = 0.3f;
    check(kicksOf(ctx, 1).count(0) == 1, "Not if the drummer hardly follows");

    // A fill in place of the early kick: then the downbeat has to have one.
    ctx.followAmount       = 1.0f;
    ctx.session.fillAmount = 1.0f;
    int landed = 0;
    for (uint32_t seed = 1; seed <= 40; ++seed)
    {
        ctx.session.fillSeed = seed;
        for (int bar = 1; bar < 4; ++bar)
        {
            CompositionContext resolved = ctx;
            resolved.barIndex = bar;
            resolveSessionBar(resolved, ctx, nullptr, kStyles, kDrummers);
            if (resolved.session.bar.landingSeed == 0u)
                continue;
            ++landed;
            check(kicksOf(ctx, bar).count(0) == 1, "No hole after a fill");
        }
    }
    check(landed > 20, "There were fills to land");
}

void testAlikeBarsStayAlike()
{
    // The same riff played by a human, and another one in the last bar.
    Part part;
    uint32_t random = 11u;
    for (int bar = 0; bar < 8; ++bar)
    {
        Bar riff = accents(bar == 7 ? Steps{ 0, 2, 5, 9, 13 } : Steps{ 0, 3, 6, 10 });
        for (auto& [step, db] : riff)
        {
            random = random * 1664525u + 1013904223u;
            db     = -4.0f * static_cast<float>(random >> 24) / 255.0f;
        }
        riff[8] = -14.0f;
        part.push_back(riff);
    }
    const auto track = heard(part);
    auto ctx = playing();
    ctx.follow = track.get();
    ctx.session.regionBars = 8;
    for (const float complexity : { 0.3f, 0.45f, 0.65f })
    {
        ctx.complexity = complexity;
        for (int bar = 1; bar < 7; ++bar)
            check(kicksOf(ctx, bar) == kicksOf(ctx, 0), "Bars that go alike get the same kick (bar " + std::to_string(bar + 1) + ")"
                      + text(kicksOf(ctx, bar)));
    }
    check(contains(kicksOf(ctx, 7), { 0, 5, 9 }), "Another riff gets another one:" + text(kicksOf(ctx, 7)));

    // Regenerate chooses among accents that are about the same, not whether to follow.
    ctx.complexity = 0.45f;
    std::set<Steps> takes;
    for (uint32_t seed = 1; seed <= 30; ++seed)
    {
        ctx.session.grooveSeed = seed;
        const auto take = kicksOf(ctx, 1);
        check(take.size() == 3 && contains({ 0, 3, 6, 10 }, take), "Every take follows:" + text(take));
        takes.insert(take);
    }
    check(!takes.empty() && takes.size() <= 3, "Takes differ in little");
}

void testExpectsWhatItKnows()
{
    // Four bars that have come round twice, and the song has just reached the third time.
    const Part phrase = { accents({ 0, 3, 7 }), accents({ 0, 6, 10 }), accents({ 0, 3, 7 }), accents({ 0, 5, 9, 14 }) };
    const auto track = heard(times(2, phrase));
    auto ctx = playing();
    ctx.follow     = track.get();
    ctx.complexity = 0.65f;
    check(contains(kicksOf(ctx, 8), { 0, 3, 7 }), "A new bar goes on like the phrase before:" + text(kicksOf(ctx, 8)));
    auto partly = heard(times(2, phrase));
    HeardBar bar{};
    for (const int step : { 0, 3, 7 })
        bar.level[static_cast<size_t>(6 * step)] = HeardBar::fromDb(0.0f);
    partly->store(8, bar);
    ctx.follow = partly.get();
    check(contains(kicksOf(ctx, 9), { 0, 6, 10 }), "One bar on it is the second of the phrase:" + text(kicksOf(ctx, 9)));

    const auto one = heard({ accents({ 0, 5, 9 }) });
    ctx.follow = one.get();
    check(contains(kicksOf(ctx, 1), { 0, 5, 9 }), "After one bar the best guess is the same again");
    ctx.session.regionBars = 32;
    ctx.follow = nullptr;
    const auto own = hitsOf(asked(ctx, 30));
    ctx.follow = one.get();
    check(own == hitsOf(asked(ctx, 30)), "Far from anything known the part is the drummer's own");
}

void testOtherGrids()
{
    // Half-time: the pattern takes two bars and has no step on odd sixteenths.
    auto ctx = playing();
    ctx.complexity        = 1.0f;
    ctx.session.tempoFeel = TempoFeel::HalfTime;
    const auto slow = heard(times(4, { accents({ 0, 6 }), accents({ 2, 10 }) }));
    ctx.follow = slow.get();
    check(contains(kicksOf(ctx, 2), { 0, 6 }) && contains(kicksOf(ctx, 3), { 2, 10 }),
          "Half-time follows in both bars of its pattern:" + text(kicksOf(ctx, 2)) + " |" + text(kicksOf(ctx, 3)));
    ctx.session.tempoFeel = TempoFeel::DoubleTime;
    const auto fast = heard(times(4, { accents({ 0, 3, 9, 11 }) }));
    ctx.follow = fast.get();
    check(contains(kicksOf(ctx, 1), { 0, 3, 9, 11 }), "Double-time follows in both halves of the bar:" + text(kicksOf(ctx, 1)));

    // Triplets.
    ctx = playing(styleNamed("blues"));
    ctx.complexity = 0.8f;
    const auto shuffled = heard(times(4, { accents({ 0, 2, 7, 8 }) }), [](int step) { return 8 * step; });
    ctx.follow = shuffled.get();
    check(contains(kicksOf(ctx, 1), { 0, 2, 7, 8 }) || contains(kicksOf(ctx, 1), { 0, 2, 8 }),
          "Triplet styles hear triplets:" + text(kicksOf(ctx, 1)));

    // Swung eighths belong to the eighths of a drummer who swings as well.
    ctx = playing();
    ctx.complexity = 0.65f;
    ctx.feel.swing = 0.67f;
    const auto swung = heard(times(4, { accents({ 0, 6, 10, 14 }) }), [](int step) { return 6 * step + (step % 4 == 2 ? 4 : 0); });
    ctx.follow = swung.get();
    check(kicksOf(ctx, 1) == Steps({ 0, 6, 10, 14 }), "Swing is no syncopation:" + text(kicksOf(ctx, 1)));

    // A little early is still on the beat, also across the barline.
    ctx.feel.swing = 0.0f;
    const auto early = heard(times(4, { accents({ 0, 6, 10 }) }), [](int step) { return step == 0 ? 95 : 6 * step - 1; });
    ctx.follow = early.get();
    ctx.complexity = 0.45f;
    check(kicksOf(ctx, 1) == Steps({ 0, 6, 10 }), "A hasty player means the same steps:" + text(kicksOf(ctx, 1)));
}

// Whatever the track does, one foot can play it, and never three sixteenths in a row.
void testFollowingIsPlayable()
{
    uint32_t random = 5u;
    auto next = [&random](uint32_t below) { random = random * 1664525u + 1013904223u; return (random >> 8) % below; };
    int unplayable = 0, runs = 0, bars = 0;
    for (int round = 0; round < 60; ++round)
    {
        Part part;
        for (int bar = 0; bar < 8; ++bar)
        {
            Bar notes;
            for (int step = 0; step < 16; ++step)
                if (next(100) < 20u + 60u * static_cast<uint32_t>(round % 2))
                    notes[step] = -static_cast<float>(next(14));
            part.push_back(notes);
        }
        const auto track = heard(part);
        const int  style = round % kStyles.count();
        auto ctx = playing(style, round % kDrummers.count());
        ctx.follow             = track.get();
        ctx.complexity         = static_cast<float>(next(101)) / 100.0f;
        ctx.session.fillAmount = static_cast<float>(next(101)) / 100.0f;
        ctx.session.regionBars = 8;
        ctx.session.kickSnarePattern = static_cast<int>(next(8));
        ctx.bpm = round % 3 == 0 ? 200.0 : ctx.bpm;
        GrooveComposer composer;
        const FeelEngine feel;
        LimbBoundaryState boundary{};
        for (int bar = 0; bar < 8; ++bar)
        {
            CompositionContext at = ctx;
            at.barIndex = bar;
            resolveSessionBar(at, ctx, nullptr, kStyles, kDrummers);
            ComposedBar played{};
            const LimbBoundaryState before = boundary;
            composer.composeBar(at, kStyles, kDrummers, feel, nullptr, played, bar > 0 ? &before : nullptr);
            boundary = LimbSimulator::extractTerminalState(played, kDrummers.get(ctx.drummerIndex), ctx.bpm, true);
            unplayable += LimbSimulator::verifyPlayablePerformed(played, kDrummers.get(ctx.drummerIndex), ctx.bpm, bar > 0 ? &before : nullptr) ? 0 : 1;
            ++bars;
            if (played.subdivisions == 16 && !at.session.bar.fill.active && !at.session.bar.midFill.active
                && SessionDrummer::resolveTempoFeel(at, kStyles.get(style)) == TempoFeel::Normal)
            {
                const Steps foot = kicks(played);
                for (const int step : foot)
                    runs += foot.count(step + 1) != 0 && foot.count(step + 2) != 0 ? 1 : 0;
            }
        }
    }
    check(unplayable == 0, std::to_string(unplayable) + " of " + std::to_string(bars) + " bars ask too much of one foot");
    check(runs == 0, "The kick never plays three sixteenths in a row (" + std::to_string(runs) + ")");
}

// The free-running drummer follows as well, in their own loose way.
void testFreeDrummerFollows()
{
    const auto track = heard(times(4, { accents({ 0, 3, 7, 10 }) }));
    auto ctx = playing();
    ctx.session.enabled = false;
    ctx.complexity      = 0.5f;
    GrooveComposer composer;
    const FeelEngine feel;
    auto share = [&](const HeardTrack* follow) {
        int on = 0, all = 0;
        for (uint32_t seed = 1; seed <= 200; ++seed)
        {
            CompositionContext at = ctx;
            at.follow        = follow;
            at.barIndex      = static_cast<int>(seed % 4);
            at.variationSeed = seed;
            ComposedBar bar{};
            composer.composeBar(at, kStyles, kDrummers, feel, nullptr, bar);
            for (const int step : kicks(bar))
            {
                on  += step == 3 || step == 7 || step == 10 ? 1 : 0;
                all += step != 0 ? 1 : 0;
            }
        }
        return static_cast<double>(on) / std::max(1, all);
    };
    check(share(track.get()) > share(nullptr) + 0.25, "Most kicks go with the accents");
}

// ---------------------------------------------------------------------------
// In the engine
// ---------------------------------------------------------------------------
struct Host
{
    explicit Host(DrummerEngine& e) : engine(e)
    {
        for (int b = 0; b < kNumMixerBuses; ++b)
        {
            left[static_cast<size_t>(b)].assign(512, 0.0f);
            right[static_cast<size_t>(b)].assign(512, 0.0f);
            outL[b] = left[static_cast<size_t>(b)].data();
            outR[b] = right[static_cast<size_t>(b)].data();
        }
        engine.prepare(kRate, 512);
    }

    // The kicks the engine sends out from one beat to another, in sixteenths of the song.
    Steps play(const Tape& tape, double fromBeat, double toBeat, bool connected = true)
    {
        Steps kicks;
        std::vector<float> chunk(512);
        const double perSample = tape.beatsPerSample();
        const auto   blocks = static_cast<int>(std::llround((toBeat - fromBeat) / (512 * perSample)));
        for (int k = 0; k < blocks; ++k)
        {
            const double beat = fromBeat + 512.0 * k * perSample;
            const auto   at   = std::llround(beat / perSample);
            for (int i = 0; i < 512; ++i)
                chunk[static_cast<size_t>(i)] = at + i >= 0 && at + i < static_cast<int64_t>(tape.audio.size()) ? tape.audio[static_cast<size_t>(at + i)] : 0.0f;
            engine.processBlock(connected ? chunk.data() : nullptr, connected ? chunk.data() : nullptr, outL, outR, 512, midi, true, tape.bpm, beat);
            for (int i = 0; i < midi.size(); ++i)
                if ((midi[i].data[0] & 0xF0u) == 0x90u && midi[i].data[1] == 36 && midi[i].data[2] > 0)
                    kicks.insert(static_cast<int>(std::lround((beat + midi[i].sampleOffset * perSample) * 4.0)));
        }
        return kicks;
    }

    void stop(double beat, int blocks = 4)
    {
        for (int k = 0; k < blocks; ++k)
            engine.processBlock(nullptr, nullptr, outL, outR, 512, midi, false, 120.0, beat);
    }

    DrummerEngine& engine;
    std::array<std::vector<float>, kNumMixerBuses> left, right;
    float* outL[kNumMixerBuses]{};
    float* outR[kNumMixerBuses]{};
    MidiEventBuffer midi;
};

// The kicks on screen, in sixteenths of the song.
Steps kicksInView(const DrummerEngine& engine, int bars)
{
    Steps kicks;
    for (int bar = 0; bar < bars;)
    {
        const auto plan = engine.getSessionRegionPlan(bar);
        for (const auto& composed : engine.composeRegion(plan))
            for (int i = 0; i < composed.count; ++i)
                if (const auto& ev = composed.events[static_cast<size_t>(i)]; ev.piece == DrumPiece::Kick && !ev.muted && composed.barIndex < bars)
                    kicks.insert(composed.barIndex * 16 + ev.stepIndex);
        bar = plan.firstBar + plan.bars;
    }
    return kicks;
}

void testEngineFollows()
{
    const Part part = times(2, { accents({ 0, 3, 6, 10 }), accents({ 0, 3, 6, 10 }), accents({ 0, 3, 6, 10 }), accents({ 0, 2, 7, 9 }) });
    const Tape tape{ perform(part, 120.0, kRate), 120.0 };
    auto engine = std::make_unique<DrummerEngine>();
    Host host(*engine);
    engine->setParameter(PARAM_STYLE, static_cast<float>(kPop));
    engine->setParameter(PARAM_FILL_AMOUNT, 0.0f);
    engine->setParameter(PARAM_COMPLEXITY, 0.70f);
    engine->setParameter(PARAM_REGION_LENGTH, 0.0f); // 4 bars
    engine->setParameter(PARAM_TIMEKEEPER, 1.0f);
    check(engine->getParameter(PARAM_FOLLOW_ENABLED) >= 0.5f, "Choosing a side chain is all it takes");
    host.play(tape, 0.0, 32.0, false);
    host.stop(0.0);
    const Steps own = kicksInView(*engine, 8);
    check(engine->heardTrack().barsHeard() == 0 && !engine->getTelemetry().hearsTrack, "Without a side chain there is nothing to follow");

    host.play(tape, 0.0, 32.0);
    check(engine->getTelemetry().hearsTrack, "The editor can tell that the track plays");
    host.stop(0.0);
    check(!engine->getTelemetry().hearsTrack && engine->heardTrack().barsHeard() == 8, "One pass and the track is known");
    const Steps seen = kicksInView(*engine, 8);
    check(seen != own, "The part on screen follows");
    for (int bar = 0; bar < 8; ++bar)
        for (const auto& [step, db] : part[static_cast<size_t>(bar)])
            check(seen.count(16 * bar + step) == 1, "Kick on accent " + std::to_string(step) + " of bar " + std::to_string(bar + 1));

    // From now on what you see is what plays, with the side chain or without it.
    check(host.play(tape, 0.0, 32.0) == seen, "Playback is what the editor shows");
    host.stop(0.0);
    check(kicksInView(*engine, 8) == seen, "Hearing it again changes nothing");
    check(host.play(tape, 0.0, 32.0, false) == seen, "The part stays when the side chain is gone");
    const auto smf = engine->exportRegionMidi(4);
    std::vector<PatternMidiEvent> events;
    double seconds = 0.0;
    check(MidiFileReader::parseBytes(smf.data(), smf.size(), events, seconds), "Export is a readable MIDI file");
    Steps exported, secondHalf;
    for (const auto& ev : events)
        if (ev.isNoteOn() && ev.note == 36)
            exported.insert(64 + static_cast<int>(std::lround(ev.timeSeconds * 8.0)));
    std::copy_if(seen.begin(), seen.end(), std::inserter(secondHalf, secondHalf.end()), [](int step) { return step >= 64; });
    check(exported == secondHalf, "Region export follows, too:" + text(exported));

    const auto plan = engine->getSessionRegionPlan(4);
    check(plan.followed.bars() == 4 && plan.followed.accent(0, 3) > 0.0f && plan.followed.accent(0, 4) == 0.0f, "The editor knows the accents");

    // At half time only every other step is played, on screen as well.
    engine->setParameter(PARAM_TEMPO_FEEL, 2.0f);
    const auto slow = engine->getSessionRegionPlan(4);
    bool played = false, between = false;
    for (int bar = 0; bar < 4; ++bar)
        for (int step = 0; step < 16; ++step)
            (step % 2 == 0 ? played : between) |= slow.followed.accent(bar, step) > 0.0f;
    check(slow.feel == TempoFeel::HalfTime && played && !between, "At half time the accents go to the steps that are played");
    engine->setParameter(PARAM_TEMPO_FEEL, 0.0f);

    engine->setParameter(PARAM_FOLLOW_ENABLED, 0.0f);
    check(kicksInView(*engine, 8) == own && !engine->getSessionRegionPlan(0).followed.knows(0), "Switched off, the part is the drummer's own again");
    engine->setParameter(PARAM_FOLLOW_ENABLED, 1.0f);
    const auto firstBar = [&] {
        Steps kicks;
        const auto bar = engine->getDisplayBarSnapshot();
        for (int i = 0; i < bar.count; ++i)
            if (const auto& ev = bar.events[static_cast<size_t>(i)]; bar.barIndex == 0 && ev.piece == DrumPiece::Kick && !ev.muted)
                kicks.insert(ev.stepIndex);
        return kicks;
    };
    Steps ownBar;
    std::copy_if(own.begin(), own.end(), std::inserter(ownBar, ownBar.end()), [](int step) { return step < 16; });
    host.play(tape, 0.0, 1.0);
    const Steps followedBar = firstBar();
    engine->forgetTrack();
    host.play(tape, 1.0, 1.1);
    check(followedBar != ownBar && firstBar() == ownBar, "Forgetting the track changes the bar that is playing");
    host.stop(0.0);
    check(kicksInView(*engine, 8) == own, "So it is after forgetting the track");
}

// A bar that has only just ended is filed a moment later. By then it may not be wanted any more.
void testForgettingIsFinal()
{
    const Tape tape{ perform(times(4, { accents({ 0, 3, 6, 10 }) }), 120.0, kRate), 120.0 };
    auto engine = std::make_unique<DrummerEngine>();
    Host host(*engine);
    const std::string blank = engine->serializeWorkstationStateJson();
    host.play(tape, 0.0, 4.05);
    check(engine->heardTrack().barsHeard() == 1, "A bar is known as soon as it has ended");
    engine->forgetTrack();
    host.play(tape, 4.05, 6.0);
    host.stop(6.0);
    check(engine->heardTrack().barsHeard() == 0, "What is forgotten does not come back");
    host.play(tape, 0.0, 4.05);
    check(engine->applyWorkstationStateJson(blank), "Another project opens");
    host.stop(4.05);
    check(engine->heardTrack().barsHeard() == 0, "What was played before belongs to the last project");
    host.play(tape, 4.0, 8.0);
    host.stop(8.0);
    check(engine->heardTrack().barsHeard() == 1 && plays(engine->heardTrack(), 1, accents({ 0, 3, 6, 10 })), "And listening goes on");
}

void testFollowingIsSaved()
{
    const Part part = times(2, { accents({ 0, 3, 6, 10 }), accents({ 0, 5, 9 }) });
    const Tape tape{ perform(part, 120.0, kRate), 120.0 };
    auto engine = std::make_unique<DrummerEngine>();
    Host host(*engine);
    const std::string blank = engine->serializeWorkstationStateJson();
    check(blank.find("\"heard\"") == std::string::npos, "Nothing heard, nothing saved");
    host.play(tape, 0.0, 16.0);
    host.stop(0.0);
    const std::string saved = engine->serializeWorkstationStateJson();
    check(saved.find("\"heard\"") != std::string::npos, "What was heard is saved");

    auto other = std::make_unique<DrummerEngine>();
    Host second(*other);
    check(other->applyWorkstationStateJson(saved) && other->serializeWorkstationStateJson() == saved, "And restored to the last bit");
    second.stop(0.0);
    check(kicksInView(*other, 4) == kicksInView(*engine, 4), "The song plays the same after loading it");
    check(other->applyWorkstationStateJson(blank) && other->heardTrack().barsHeard() == 0, "A project without a track has none");

    // Damaged data changes nothing.
    check(other->applyWorkstationStateJson(saved), "Restore again");
    const auto at = saved.find("\"on\":\"") + 6;
    for (const std::string& hits : { std::string("zz"), std::string("00c"), std::string("60c8"), std::string("0000"), std::string("06c806c8"), std::string("06c800c8"),
                                     std::string(4 * 97, 'a') })
    {
        std::string bad = saved;
        bad.replace(at, bad.find('"', at) - at, hits);
        check(!other->applyWorkstationStateJson(bad) && other->serializeWorkstationStateJson() == saved, "Broken onsets are refused: " + hits.substr(0, 8));
    }
    for (const auto& [from, to] : { std::pair<std::string, std::string>{ "{\"bar\":1,", "{\"bar\":0," }, { "{\"bar\":1,", "{\"bar\":1024," },
                                    { "{\"bar\":0,", "{\"bar\":-1," }, { "{\"bar\":0,", "{" }, { "\"heard\":[", "\"heard\":[7," } })
    {
        std::string bad = saved;
        bad.replace(bad.find(from), from.size(), to);
        check(!other->applyWorkstationStateJson(bad) && other->serializeWorkstationStateJson() == saved, "Broken bars are refused: " + to);
    }
}

// Cycling, moving about and stopping leave the bars of the song where they belong.
void testEngineKeepsItsPlace()
{
    const Part part = { accents({ 0, 3, 6, 10 }), accents({ 0, 5, 9 }), accents({ 0, 6, 7, 14 }), accents({ 0, 2, 8, 11 }) };
    const Tape tape{ perform(part, 140.0, kRate), 140.0 };
    auto engine = std::make_unique<DrummerEngine>();
    Host host(*engine);
    for (int turn = 0; turn < 3; ++turn)
        host.play(tape, 4.0, 12.0);
    host.play(tape, 1.0, 3.0);
    host.play(tape, 12.0, 16.2);
    host.stop(2.0);
    const auto& track = engine->heardTrack();
    check(!track.heard(0) && track.barsHeard() >= 3, "Only what was played from end to end is known");
    for (int bar = 1; bar < 4; ++bar)
        check(plays(track, bar, part[static_cast<size_t>(bar)]), "Bar " + std::to_string(bar + 1) + " is in its place:" + text(ticksOf(track.bar(bar))));

    // The preview transport has no song to listen to.
    engine->setParameter(PARAM_INTERNAL_PLAY, 1.0f);
    const uint32_t before = track.generation();
    host.stop(0.0, 400);
    check(track.generation() == before, "The preview does not listen");
}
} // namespace

int main()
{
    testOnsetsAreFoundAtAnyRate();
    testOnsetsDoNotDependOnBlocks();
    testLevelsAreRelative();
    testSteadySoundsHaveNoOnsets();
    testBarsBelongToTheSong();
    testOnlyWholeBarsCount();
    testCyclesSettle();
    testTheLastNoteCounts();
    testADownbeatCanGo();
    testSilenceIsARestOnlyInMusic();
    testSilenceBeforeAJump();
    testKickGoesWithTheAccents();
    testOnlyTheKickFollows();
    testPulseStays();
    testPushTakesTheDownbeat();
    testAlikeBarsStayAlike();
    testExpectsWhatItKnows();
    testOtherGrids();
    testFollowingIsPlayable();
    testFreeDrummerFollows();
    testEngineFollows();
    testForgettingIsFinal();
    testFollowingIsSaved();
    testEngineKeepsItsPlace();

    if (gFailures > 0)
    {
        std::cerr << gFailures << " check(s) failed\n";
        return 1;
    }
    std::cout << "TrackFollowerTest: all tests passed\n";
    return 0;
}
