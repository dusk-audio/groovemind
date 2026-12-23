// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// SessionDrummerTest.cpp — Region-aware session player: kick & snare patterns,
// timekeeper, brushes, fill placement, landings, swing, manual steps, state and export.

#include "CycleTracker.hpp"
#include "DrummerEngine.hpp"
#include "MidiFileReader.hpp"
#include "MiniJson.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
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

constexpr int kRock = 0;

using Steps  = std::set<int>;
using Groove = std::vector<std::pair<int, DrumPiece>>;

CompositionContext playing(int style = kRock, int drummer = 0)
{
    CompositionContext ctx{};
    ctx.styleIndex      = style;
    ctx.drummerIndex    = drummer;
    ctx.fillLengthBeats = 0; // Fill Length "Auto"
    ctx.session.enabled = true;
    ctx.bpm             = std::min(120.0, static_cast<double>(kStyles.get(style).tempoMaxBpm)); // a tempo the style knows
    return ctx;
}

CompositionContext atBar(CompositionContext ctx, int bar, const SongArranger* arranger = nullptr)
{
    const CompositionContext globals = ctx;
    ctx.barIndex = bar;
    if (arranger != nullptr)
        applyArrangerDecision(ctx, arranger->evaluateBar(bar));
    resolveSessionBar(ctx, globals, arranger, kStyles, kDrummers);
    return ctx;
}

// What the session player asks for, before limbs and feel get involved.
ComposedBar wanted(const CompositionContext& ctx, int bar)
{
    const auto& style = kStyles.get(ctx.styleIndex);
    ComposedBar out{};
    out.subdivisions = style.subdivisions;
    out.clear();
    SessionDrummer::compose(atBar(ctx, bar), style, kDrummers.get(ctx.drummerIndex), out);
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

Steps stepsOf(const ComposedBar& bar, DrumPiece piece)
{
    return stepsWhere(bar, [&](const DrumEvent& ev) { return ev.piece == piece; });
}

Steps mainSnares(const ComposedBar& bar)
{
    return stepsWhere(bar, [](const DrumEvent& ev) {
        return pieceToFamily(ev.piece) == DrumFamily::Snare && ev.layer == EventLayer::Groove && ev.velocity > 0.55f;
    });
}

std::set<DrumPiece> piecesOf(const ComposedBar& bar, DrumFamily family)
{
    std::set<DrumPiece> pieces;
    for (int i = 0; i < bar.count; ++i)
        if (pieceToFamily(bar.events[static_cast<size_t>(i)].piece) == family)
            pieces.insert(bar.events[static_cast<size_t>(i)].piece);
    return pieces;
}

Groove grooveOf(const ComposedBar& bar)
{
    Groove groove;
    for (int i = 0; i < bar.count; ++i)
        if (bar.events[static_cast<size_t>(i)].layer == EventLayer::Groove)
            groove.emplace_back(bar.events[static_cast<size_t>(i)].stepIndex, bar.events[static_cast<size_t>(i)].piece);
    std::sort(groove.begin(), groove.end());
    return groove;
}

bool contains(const Steps& all, const Steps& some)
{
    return std::includes(all.begin(), all.end(), some.begin(), some.end());
}

std::string at(int style, int a = 0, int b = 0)
{
    return " (" + kStyles.get(style).name + ", " + std::to_string(a) + ", " + std::to_string(b) + ")";
}

// Kicks of the first four bars, as steps counted from the first downbeat.
Steps kicksOfPhrase(const CompositionContext& ctx)
{
    Steps kicks;
    for (int bar = 0; bar < 4; ++bar)
        for (int step : stepsOf(wanted(ctx, bar), DrumPiece::Kick))
            kicks.insert(bar * 16 + step);
    return kicks;
}

// Share of steps two parts have in common [0..1].
float alike(const Steps& a, const Steps& b)
{
    Steps both, either;
    std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::inserter(both, both.end()));
    std::set_union(a.begin(), a.end(), b.begin(), b.end(), std::inserter(either, either.end()));
    return either.empty() ? 1.0f : static_cast<float>(both.size()) / static_cast<float>(either.size());
}

// Plays bars one after the other the way the engine does, limbs and feel included.
struct Player
{
    ComposedBar play(const CompositionContext& ctx, int bar, const SongArranger* arranger = nullptr)
    {
        ComposedBar out{};
        before = started ? boundary : LimbBoundaryState{};
        composer.composeBar(atBar(ctx, bar, arranger), kStyles, kDrummers, feel, nullptr, out, started ? &before : nullptr);
        boundary = LimbSimulator::extractTerminalState(out, kDrummers.get(ctx.drummerIndex), ctx.bpm, true);
        started  = true;
        return out;
    }

    GrooveComposer    composer;
    FeelEngine        feel;
    LimbBoundaryState boundary{}, before{};
    bool              started = false;
};

// ---------------------------------------------------------------------------
// Groove
// ---------------------------------------------------------------------------
void testRegionHoldsOneGroove()
{
    for (int s = 0; s < kStyles.count(); ++s)
    {
        auto ctx = playing(s);
        ctx.session.fillAmount = 0.0f;
        ctx.accentAmount       = 0.0f;
        for (const auto& pair : { std::pair{ 0, 2 }, std::pair{ 0, 4 }, std::pair{ 1, 5 }, std::pair{ 3, 7 } })
            check(grooveOf(wanted(ctx, pair.first)) == grooveOf(wanted(ctx, pair.second)),
                  "Two-bar phrase repeats through the region" + at(s, pair.first, pair.second));
    }
}

void testTakesAreRepeatableAndRegenerate()
{
    auto ctx = playing();
    ctx.session.fillAmount = 0.8f;
    Player a, b;
    for (int bar = 0; bar < 8; ++bar)
    {
        const auto first = a.play(ctx, bar), second = b.play(ctx, bar);
        bool same = first.count == second.count;
        for (int i = 0; same && i < first.count; ++i)
        {
            const auto& x = first.events[static_cast<size_t>(i)];
            const auto& y = second.events[static_cast<size_t>(i)];
            same = x.piece == y.piece && x.limb == y.limb && x.playedBeat == y.playedBeat && x.velocity == y.velocity;
        }
        check(same, "Same seeds give the same bar, to the velocity and the millisecond");
    }

    // Regenerate varies a part, it does not replace it.
    ctx.session.fillAmount = 0.0f;
    const auto kicks = kicksOfPhrase(ctx);
    auto previous = kicks;
    int changed = 0;
    float kept = 0.0f;
    for (uint32_t seed = 2; seed < 22; ++seed)
    {
        ctx.session.grooveSeed = seed;
        const auto take = kicksOfPhrase(ctx);
        changed += take != kicks ? 1 : 0;
        kept    += alike(take, previous) / 20.0f;
        previous = take;
        check(mainSnares(wanted(ctx, 0)) == Steps{ 4, 12 }, "A new take keeps the backbeat");
    }
    check(changed >= 8, "New takes change the kick (" + std::to_string(changed) + " of 20)");
    check(kept >= 0.70f, "New takes keep most of the kicks (" + std::to_string(kept) + ")");
}

void testStylesAndDrummersHaveTheirOwnGroove()
{
    std::set<Steps> styles;
    for (int s = 0; s < kStyles.count(); ++s)
    {
        auto ctx = playing(s);
        ctx.session.fillAmount = 0.0f;
        std::set<Steps> players;
        for (int d = 0; d < kDrummers.count(); ++d)
        {
            Steps habits;
            for (int pattern = 0; pattern < 5; ++pattern)
            {
                ctx.drummerIndex             = d;
                ctx.session.kickSnarePattern = pattern;
                for (int step : kicksOfPhrase(ctx))
                    habits.insert(step + pattern * 100);
            }
            players.insert(habits);
            if (d == 0)
                styles.insert(habits);
        }
        check(players.size() >= 5, "Drummers play the style their own way" + at(s, static_cast<int>(players.size())));
    }
    check(styles.size() == static_cast<size_t>(kStyles.count()), "No two styles share their kicks");

    // Rock and pop think in eighths, funk and R&B in sixteenths.
    auto between = [](const char* style) {
        auto ctx = playing(kStyles.findById(style));
        ctx.session.fillAmount = 0.0f;
        int odd = 0, all = 0;
        for (int pattern = 0; pattern < 5; ++pattern)
        {
            ctx.session.kickSnarePattern = pattern;
            for (int step : kicksOfPhrase(ctx))
            {
                odd += step & 1;
                ++all;
            }
        }
        return static_cast<float>(odd) / static_cast<float>(all);
    };
    check(between("pop") < 0.05f, "Pop kicks stay on the eighths");
    check(between("rock") < 0.20f, "Rock kicks mostly stay on the eighths");
    check(between("funk") > 0.20f && between("rnb") > 0.20f, "Funk and R&B kicks use the sixteenths");

    // A player who loves the ride takes it where others stay on the hat.
    auto ctx = playing();
    ctx.energy = 0.8f;
    check(SessionDrummer::resolveTimekeeper(ctx, kStyles.get(kRock), kDrummers.get(0)) == TimekeeperFocus::HiHat,
          "Alex keeps time on the hat");
    check(SessionDrummer::resolveTimekeeper(ctx, kStyles.get(kRock), kDrummers.get(kDrummers.findById("morgan"))) == TimekeeperFocus::Cymbals,
          "Morgan keeps time on the ride");
    ctx.session.timekeeper = TimekeeperFocus::HiHat;
    check(SessionDrummer::resolveTimekeeper(ctx, kStyles.get(kRock), kDrummers.get(kDrummers.findById("morgan"))) == TimekeeperFocus::HiHat,
          "Timekeeper setting overrules the drummer's taste");
}

void testHatsKeepARegularGrid()
{
    for (const char* id : { "rock", "pop", "funk", "soul", "hiphop", "rnb", "country", "punk" })
    {
        const int s = kStyles.findById(id);
        const bool neverBusy = kStyles.get(s).session.busyHats > 1.0f;
        for (int d = 0; d < kDrummers.count(); ++d)
        {
            auto ctx = playing(s, d);
            ctx.accentAmount       = 0.0f;
            ctx.session.fillAmount = 0.0f;
            ctx.session.timekeeper = TimekeeperFocus::HiHat;
            for (int c = 0; c <= 10; ++c)
            {
                ctx.complexity = static_cast<float>(c) * 0.1f;
                for (int bar = 0; bar < 2; ++bar)
                {
                    const auto hats = stepsWhere(wanted(ctx, bar), [](const DrumEvent& ev) { return pieceToFamily(ev.piece) == DrumFamily::HiHat; });
                    int between = 0, eighths = 0;
                    for (int step : hats)
                        ++((step & 1) != 0 ? between : eighths);
                    check(eighths == 8 || (eighths == 6 && between >= 5), "Hats never skip an eighth" + at(s, d, c));
                    check(between <= 1 || (between >= 6 && !neverBusy), "Hats run in eighths or, where the style allows it, in sixteenths" + at(s, d, c));
                }
            }
        }
    }
}

void testComplexityOnlyAddsKicks()
{
    for (int s = 0; s < kStyles.count(); ++s)
    {
        for (int pattern = 0; pattern < kNumKickSnarePatterns; ++pattern)
        {
            auto ctx = playing(s);
            ctx.session.kickSnarePattern = pattern;
            ctx.session.fillAmount       = 0.0f;
            for (int bar = 0; bar < 4; ++bar)
            {
                Steps simpler;
                for (int c = 0; c <= 10; ++c)
                {
                    ctx.complexity = static_cast<float>(c) * 0.1f;
                    const auto kicks = stepsOf(wanted(ctx, bar), DrumPiece::Kick);
                    check(contains(kicks, simpler), "Complexity keeps the simpler kick pattern" + at(s, pattern, bar));
                    check(kicks.count(0) == 1, "Every bar starts with a kick" + at(s, pattern, bar));
                    simpler = kicks;
                }
            }
        }
    }
}

void testPatternRoles()
{
    auto ctx = playing();
    ctx.complexity         = 0.7f;
    ctx.session.ghostNotes = 0.0f;
    std::set<std::vector<Steps>> phrases;
    for (int pattern = 0; pattern < kNumKickSnarePatterns; ++pattern)
    {
        ctx.session.kickSnarePattern = pattern;
        const Steps expected = pattern == 5 ? Steps{ 0, 4, 8, 12 } : pattern == 6 ? Steps{ 8 }
                             : pattern == 7 ? Steps{ 2, 6, 10, 14 } : Steps{ 4, 12 };
        check(mainSnares(wanted(ctx, 0)) == expected, "Snare role of pattern " + std::to_string(pattern));
        phrases.insert({ stepsOf(wanted(ctx, 0), DrumPiece::Kick), stepsOf(wanted(ctx, 1), DrumPiece::Kick), expected });
    }
    check(phrases.size() == static_cast<size_t>(kNumKickSnarePatterns), "Eight patterns are eight different grooves");
}

void testTempoFeel()
{
    auto ctx = playing();
    ctx.session.ghostNotes = 0.0f;
    const double limit = SessionDrummer::autoHalfTimeBpm(kStyles.get(kRock));
    ctx.bpm = limit - 1.0;
    check(mainSnares(wanted(ctx, 0)) == Steps{ 4, 12 }, "Auto feel is normal below the limit");
    ctx.bpm = limit + 1.0;
    check(mainSnares(wanted(ctx, 0)) == Steps{ 8 }, "Auto feel drops to half-time above the limit");
    ctx.session.tempoFeel = TempoFeel::Normal;
    check(mainSnares(wanted(ctx, 0)) == Steps{ 4, 12 }, "Normal overrules Auto");
    ctx.bpm = 80.0;
    ctx.session.tempoFeel = TempoFeel::DoubleTime;
    check(mainSnares(wanted(ctx, 0)) == Steps{ 2, 6, 10, 14 }, "Double-time puts the backbeat on the offbeats");

    // Hip-hop belongs to slow tempos and gets there earlier than the others.
    auto hiphop = playing(kStyles.findById("hiphop"));
    hiphop.session.ghostNotes = 0.0f;
    hiphop.bpm = 92.0;
    check(mainSnares(wanted(hiphop, 0)) == Steps{ 4, 12 }, "Hip-hop has its backbeat at 92 BPM");
    hiphop.bpm = 140.0;
    check(mainSnares(wanted(hiphop, 0)) == Steps{ 8 }, "Hip-hop goes half-time at 140 BPM");
}

void testTimekeeper()
{
    using P = DrumPiece;
    struct Case { TimekeeperFocus focus; DrumFamily family; int sound; std::set<P> pieces; };
    const Case cases[] = {
        { TimekeeperFocus::HiHat,   DrumFamily::HiHat,  1, { P::HiHatClosed } },
        { TimekeeperFocus::HiHat,   DrumFamily::HiHat,  2, { P::HiHatOpen } },
        { TimekeeperFocus::HiHat,   DrumFamily::HiHat,  3, { P::HiHatClosed, P::HiHatOpen } },
        { TimekeeperFocus::HiHat,   DrumFamily::HiHat,  4, { P::HiHatPedal } },
        { TimekeeperFocus::Toms,    DrumFamily::Tom,    1, { P::TomFloor } },
        { TimekeeperFocus::Toms,    DrumFamily::Tom,    2, { P::TomLow } },
        { TimekeeperFocus::Toms,    DrumFamily::Tom,    3, { P::TomMid } },
        { TimekeeperFocus::Toms,    DrumFamily::Tom,    4, { P::TomMid, P::TomFloor } },
        { TimekeeperFocus::Cymbals, DrumFamily::Cymbal, 1, { P::Ride } },
        { TimekeeperFocus::Cymbals, DrumFamily::Cymbal, 2, { P::RideBell } },
        { TimekeeperFocus::Cymbals, DrumFamily::Cymbal, 3, { P::Crash1 } },
        { TimekeeperFocus::Cymbals, DrumFamily::Cymbal, 4, { P::Crash2 } },
    };
    auto ctx = playing();
    ctx.accentAmount              = 0.0f;
    ctx.session.timekeeperPattern = 2; // eighths
    for (const auto& c : cases)
    {
        ctx.session.timekeeper             = c.focus;
        ctx.session.timekeeperArticulation = c.sound;
        const auto bar = wanted(ctx, 0);
        const std::string name = "Timekeeper focus " + std::to_string(static_cast<int>(c.focus)) + " sound " + std::to_string(c.sound);
        check(piecesOf(bar, c.family) == c.pieces, name + " plays its own pieces");
        if (c.focus != TimekeeperFocus::HiHat)
            check(stepsOf(bar, P::HiHatPedal) == Steps{ 4, 12 }, name + " keeps the hi-hat foot on 2 and 4");
    }

    ctx.session.timekeeper             = TimekeeperFocus::HiHat;
    ctx.session.timekeeperArticulation = 1;
    auto hat = [&](int pattern) {
        ctx.session.timekeeperPattern = pattern;
        return stepsOf(wanted(ctx, 0), P::HiHatClosed);
    };
    check(hat(1) == Steps{ 0, 4, 8, 12 }, "Quarters");
    check(hat(2) == Steps{ 0, 2, 4, 6, 8, 10, 12, 14 }, "Eighths");
    check(hat(8) == Steps{ 2, 6, 10, 14 }, "Off-beats");
    check(hat(5).size() == 14 && hat(5).count(4) == 0, "Fast sixteenths leave the backbeat to the snare hand");
    ctx.bpm = 80.0;
    check(hat(5).size() == 16, "Slow sixteenths are played with one hand");
}

void testGhostNotesAndSnareSound()
{
    auto ctx = playing();
    auto ghosts = [&](float amount) {
        ctx.session.ghostNotes = amount;
        return stepsWhere(wanted(ctx, 0), [](const DrumEvent& ev) {
            return pieceToFamily(ev.piece) == DrumFamily::Snare && ev.velocity < 0.35f;
        });
    };
    check(ghosts(0.0f).empty(), "No ghost notes at 0%");
    const auto some = ghosts(0.4f), many = ghosts(1.0f);
    check(!some.empty() && many.size() > some.size() && contains(many, some), "Ghost notes add up with the amount");
    for (const int st : { 3, 4, 5, 11, 12, 13 })
        check(many.count(st) == 0, "Ghost notes stay clear of the backbeat");

    const std::pair<SnareArticulation, DrumPiece> sounds[] = {
        { SnareArticulation::Center, DrumPiece::Snare },            { SnareArticulation::Rimshot, DrumPiece::SnareRimshot },
        { SnareArticulation::Sidestick, DrumPiece::SnareSidestick }, { SnareArticulation::Tom, DrumPiece::TomHigh },
    };
    for (const auto& [articulation, piece] : sounds)
    {
        ctx.session.snareArticulation = articulation;
        const auto bar = wanted(ctx, 0);
        check(contains(stepsOf(bar, piece), { 4, 12 }), "Snare sound is used for the backbeat");
    }
    ctx.familyEnabled[3] = false;
    const auto noToms = wanted(ctx, 0);
    check(piecesOf(noToms, DrumFamily::Tom).empty() && contains(stepsOf(noToms, DrumPiece::Snare), { 4, 12 }),
          "A tom cannot stand in for the snare while the toms are off");
}

void testDynamics()
{
    auto ctx = playing();
    auto spread = [&](float dynamics) {
        ctx.feel.dynamics = dynamics;
        const auto bar = wanted(ctx, 0);
        float loud = 0.0f, soft = 1.0f;
        for (int i = 0; i < bar.count; ++i)
        {
            const auto& ev = bar.events[static_cast<size_t>(i)];
            if (pieceToFamily(ev.piece) == DrumFamily::HiHat) soft = std::min(soft, ev.velocity);
            if (pieceToFamily(ev.piece) == DrumFamily::Snare) loud = std::max(loud, ev.velocity);
        }
        return loud - soft;
    };
    check(spread(0.0f) < 0.02f, "Dynamics 0% levels the groove");
    check(spread(1.0f) > spread(0.0f) + 0.1f && spread(2.0f) > spread(1.0f) + 0.05f, "Dynamics widens the contrast");
}

void testManualPattern()
{
    auto ctx = playing();
    ctx.session.fillAmount    = 0.0f;
    ctx.session.ghostNotes    = 1.0f;
    ctx.session.manualPattern = true;
    ctx.session.manual.bars   = 2;
    ctx.session.manual.kick   = (uint64_t{ 1 } << 0) | (uint64_t{ 1 } << 7) | (uint64_t{ 1 } << (16 + 10));
    ctx.session.manual.snare  = (uint64_t{ 1 } << 5) | (uint64_t{ 1 } << (16 + 12));
    for (int bar = 0; bar < 8; ++bar)
    {
        const auto played = wanted(ctx, bar);
        check(stepsOf(played, DrumPiece::Kick) == (bar % 2 == 0 ? Steps{ 0, 7 } : Steps{ 10 }), "Manual kick steps loop over two bars");
        check(mainSnares(played) == (bar % 2 == 0 ? Steps{ 5 } : Steps{ 12 }), "Manual snare steps loop over two bars");
    }

    ctx.session.manual = ManualPattern{};
    const auto silent = wanted(ctx, 0);
    check(stepsOf(silent, DrumPiece::Kick).empty() && mainSnares(silent).empty() && !stepsOf(silent, DrumPiece::HiHatClosed).empty(),
          "An empty manual pattern leaves the timekeeper playing");
}

void testPercussionNeedsNoLimb()
{
    for (int s = 0; s < kStyles.count(); ++s)
    {
        auto ctx = playing(s);
        ctx.session.fillAmount = 0.6f;
        Player alone, together;
        for (int bar = 0; bar < 8; ++bar)
        {
            ctx.session.percussion = PercussionPattern::Off;
            const auto without = alone.play(ctx, bar);
            ctx.session.percussion = PercussionPattern::Sixteenths;
            const auto with = together.play(ctx, bar);

            Groove kitWithout, kitWith;
            int percussion = 0;
            for (int i = 0; i < without.count; ++i)
                kitWithout.emplace_back(without.events[static_cast<size_t>(i)].stepIndex, without.events[static_cast<size_t>(i)].piece);
            for (int i = 0; i < with.count; ++i)
            {
                const auto& ev = with.events[static_cast<size_t>(i)];
                if (ev.overdub) ++percussion;
                else            kitWith.emplace_back(ev.stepIndex, ev.piece);
            }
            std::sort(kitWithout.begin(), kitWithout.end());
            std::sort(kitWith.begin(), kitWith.end());
            check(percussion == with.subdivisions, "Percussion plays every step" + at(s, bar));
            check(kitWith == kitWithout, "Percussion takes nothing away from the kit" + at(s, bar));
        }
    }
}

// ---------------------------------------------------------------------------
// Fills
// ---------------------------------------------------------------------------
std::vector<SessionFill> fillsOf(const CompositionContext& ctx, int bars)
{
    std::vector<SessionFill> fills;
    for (int bar = 0; bar < bars; ++bar)
        fills.push_back(atBar(ctx, bar).session.bar.fill);
    return fills;
}

void testFillPlacementFollowsThePhrase()
{
    auto ctx = playing();
    for (const int length : { 4, 8, 16, 32 })
    {
        ctx.session.regionBars = length;
        for (uint32_t seed = 1; seed <= 20; ++seed)
        {
            ctx.session.fillSeed = seed;
            std::vector<SessionFill> fewer(static_cast<size_t>(length));
            for (int a = 0; a <= 20; ++a)
            {
                const float amount = static_cast<float>(a) * 0.05f;
                ctx.session.fillAmount = amount;
                const auto fills = fillsOf(ctx, length);
                for (int bar = 0; bar < length; ++bar)
                {
                    const auto& fill = fills[static_cast<size_t>(bar)];
                    const auto& last = fewer[static_cast<size_t>(bar)];
                    const int n = bar + 1;
                    if (a == 0)
                        check(!fill.active, "Fill amount 0 plays no fills");
                    else if (n == length)
                        check(fill.active, "The region ends with a fill at any amount above 0");
                    else if (n % 2 == 1 && amount < 0.69f)
                        check(!fill.active, "Odd bars wait for a high fill amount");
                    else if (n % 4 != 0 && amount < 0.47f)
                        check(!fill.active, "Every second bar waits for a medium fill amount");
                    if (last.active)
                        check(fill.active && fill.startStep == last.startStep, "Raising the amount keeps the fills already there");
                    check(!fill.active || (fill.startStep >= 0 && fill.startStep < fill.endStep && fill.endStep == 16),
                          "A fill leads up to the bar line");
                }
                if (a == 20)
                    check(std::all_of(fills.begin(), fills.end(), [](const SessionFill& f) { return f.active; }),
                          "Fill amount 100% fills every bar");
                fewer = fills;
            }
        }
    }

    ctx.session.fillAmount = 1.0f;
    ctx.session.autoFills  = false;
    check(!atBar(ctx, 31).session.bar.fill.active, "Manual fill mode plays no fill by itself");
    ctx.fillActive = true;
    check(atBar(ctx, 0).session.bar.fill.active, "A requested fill is played anywhere");
}

void testFillLengthAndDensityFollowComplexity()
{
    auto ctx = playing();
    ctx.session.fillAmount = 0.5f;
    std::array<double, 3> length{}, hits{};
    for (int level = 0; level < 3; ++level)
    {
        ctx.fillIntensity = static_cast<float>(level) * 0.5f;
        for (uint32_t seed = 1; seed <= 60; ++seed)
        {
            ctx.session.fillSeed = seed;
            const auto fill = atBar(ctx, 7).session.bar.fill;
            const auto bar  = wanted(ctx, 7);
            length[static_cast<size_t>(level)] += fill.endStep - fill.startStep;
            hits[static_cast<size_t>(level)]   += static_cast<double>(
                stepsWhere(bar, [](const DrumEvent& ev) { return ev.layer == EventLayer::Fill; }).size());
        }
    }
    check(length[1] > length[0] * 1.3 && length[2] > length[1] * 1.3, "Fill complexity makes fills longer");
    check(hits[1] > hits[0] * 1.5 && hits[2] > hits[1] * 1.5, "Fill complexity makes fills busier");

    ctx.fillLengthBeats = 2;
    check(atBar(ctx, 7).session.bar.fill.startStep == 8, "A chosen fill length is exact");

    ctx.session.enabled = false;
    ctx.fillActive      = true;
    ctx.fillLengthBeats = 0;
    check(Player{}.play(ctx, 7).fillStartStep == 8, "Without the session player an automatic fill takes two beats");
}

void testSeedsAreIndependent()
{
    auto ctx = playing();
    ctx.session.fillAmount = 0.8f;
    const auto fills  = fillsOf(ctx, 8);
    const auto groove = grooveOf(wanted(ctx, 0));

    auto newGroove = ctx;
    newGroove.session.grooveSeed = 77;
    const auto kept = fillsOf(newGroove, 8);
    bool same = true;
    for (size_t i = 0; i < fills.size(); ++i)
        same = same && fills[i].startStep == kept[i].startStep && fills[i].seed == kept[i].seed && fills[i].landing == kept[i].landing;
    check(same, "Fills survive a new groove");

    auto newFills = ctx;
    newFills.session.fillSeed = 77;
    newFills.session.fillAmount = ctx.session.fillAmount = 0.0f;
    check(grooveOf(wanted(newFills, 0)) == grooveOf(wanted(ctx, 0)) && !groove.empty(), "The groove survives new fills");
}

void testMidBarFills()
{
    auto ctx = playing();
    ctx.session.fillAmount = 0.85f;
    int early = 0, late = 0;
    for (uint32_t seed = 1; seed <= 20; ++seed)
    {
        ctx.session.fillSeed = seed;
        for (const float amount : { 0.85f, 1.0f })
        {
            ctx.session.fillAmount = amount;
            for (int bar = 0; bar < 8; ++bar)
            {
                const auto state = atBar(ctx, bar).session.bar;
                if (!state.midFill.active)
                    continue;
                (amount < 0.9f ? early : late) += 1;
                check(bar > 0 && state.midFill.endStep == 8 && state.midFill.startStep >= 2, "Mid-bar fills lead into beat 3");
                check(!state.fill.active || state.fill.startStep >= 12, "Mid-bar fills leave a beat of groove before the closing fill");
            }
        }
    }
    check(early == 0 && late > 10, "Mid-bar fills need a fill amount above 85%");
}

void testArrangerPartsAreRegions()
{
    SongArranger song;
    while (song.partCount() > 0 && song.removePart(0)) {}
    SongPart verse{}, chorus{};
    verse.sectionIndex = 1;  verse.bars = 4;  verse.energyOverride = 0.3f;  verse.repetitionFillEvery = 0;
    chorus.sectionIndex = 3; chorus.bars = 8; chorus.energyOverride = 0.9f; chorus.repetitionFillEvery = 0;
    song.addPart(verse);
    song.addPart(chorus);
    for (int i = song.partCount() - 1; i >= 0 && song.partCount() > 2; --i) // a song always keeps one part
        song.removePart(0);
    check(song.partCount() == 2 && song.part(0).bars == 4, "Test song has a verse and a chorus");

    auto ctx = playing();
    ctx.session.fillAmount = 0.01f;
    const auto lead = atBar(ctx, 3, &song).session.bar;
    check(lead.fill.active && lead.fill.startStep == 8, "A part ends with its transition fill");
    check(lead.glideTarget > SessionDrummer::intensity(atBar(ctx, 0, &song)) + 0.2f, "Intensity moves towards the next part");
    check(atBar(ctx, 0, &song).session.bar.glideTarget < 0.0f, "Intensity holds at the start of a part");
    const auto entry = atBar(ctx, 4, &song).session.bar;
    check(entry.barInRegion == 0 && (entry.landing == FillLanding::Crash || entry.landing == FillLanding::BothCrashes),
          "The next part starts with a crash");

    song.part(0).transitionFill = false;
    check(!atBar(ctx, 3, &song).session.bar.fill.active, "Transition fill off means no fill at the end of the part");
    check(atBar(ctx, 4, &song).session.bar.landing == FillLanding::Crash, "A new chorus announces itself without a fill");

    song.part(0).transitionFill      = true;
    song.part(0).transitionFillBeats = 8;
    const auto first = atBar(ctx, 2, &song).session.bar, second = atBar(ctx, 3, &song).session.bar;
    check(first.fill.active && first.fill.startStep == 0 && first.fill.landing == FillLanding::None
              && second.fill.active && second.fill.startStep == 0 && second.landing == FillLanding::None,
          "A two-bar transition fill runs through both bars");

    song.part(0).transitionFillBeats = 0;
    std::array<int, 2> steps{};
    for (uint32_t seed = 1; seed <= 20; ++seed)
        for (size_t busy = 0; busy < 2; ++busy)
        {
            ctx.session.fillSeed             = seed;
            song.part(0).transitionIntensity = busy != 0 ? 0.9f : 0.2f;
            const auto fill = atBar(ctx, 3, &song).session.bar.fill;
            check(fill.active, "A part with an automatic fill length still ends with a fill");
            steps[busy] += fill.endStep - fill.startStep;
        }
    check(steps[1] > steps[0] * 2, "The fill complexity of the part sets an automatic length");
}

// ---------------------------------------------------------------------------
// Brushes
// ---------------------------------------------------------------------------
CompositionContext brushing(int style, int drummer = 0)
{
    auto ctx = playing(style, drummer);
    ctx.session.brushes    = true;
    ctx.session.fillAmount = 0.0f;
    return ctx;
}

Limb leadHand(int drummer) { return kDrummers.get(drummer).leftHanded ? Limb::LeftHand : Limb::RightHand; }

int countOf(const ComposedBar& bar, DrumPiece piece)
{
    return static_cast<int>(std::count_if(bar.events.begin(), bar.events.begin() + bar.count,
                                          [&](const DrumEvent& ev) { return ev.piece == piece; }));
}

void testOneBrushStirsTheOtherPlays()
{
    const int ballad = kStyles.findById("brush_ballad");
    const Steps backbeats = { 3, 9 }; // of twelve
    for (int d = 0; d < kDrummers.count(); ++d)
        for (const double bpm : { 54.0, 72.0, 100.0, 128.0 })
        {
            auto ctx = brushing(ballad, d);
            ctx.bpm        = bpm;
            ctx.complexity = 0.6f;
            Player player;
            for (int bar = 0; bar < 4; ++bar)
            {
                const auto played = player.play(ctx, bar);
                const auto where  = at(ballad, d, static_cast<int>(bpm));
                check(countOf(played, DrumPiece::BrushSwirl) == 1, "One swirl per bar" + where);
                for (int i = 0; i < played.count; ++i)
                {
                    const auto& ev = played.events[static_cast<size_t>(i)];
                    if (isSustained(ev.piece))
                        check(ev.playedBeat == 0.0 && ev.lengthBeats == 4.0f && ev.limb != leadHand(d),
                              "The hand that does not lead stirs from bar line to bar line" + where);
                    else if (ev.piece == DrumPiece::Snare)
                        check(ev.limb == leadHand(d), "The leading hand taps" + where);
                }
                check(contains(stepsOf(played, DrumPiece::Snare), backbeats) && stepsOf(played, DrumPiece::HiHatPedal) == backbeats
                          && stepsOf(played, DrumPiece::Kick).count(0) == 1, "Taps and foot on two and four, kick on one" + where);
            }
        }
}

// Whatever the part asks for, a hand is either stirring or playing, never both.
void testSwirlsMakeRoom()
{
    int bars = 0, overlaps = 0, outside = 0;
    double stirred = 0.0, stirring = 0.0;
    for (int s = 0; s < kStyles.count(); ++s)
        for (int d = 0; d < kDrummers.count(); ++d)
            for (const double bpm : { static_cast<double>(kStyles.get(s).tempoMinBpm), 120.0, 200.0 })
                for (const float complexity : { 0.1f, 0.5f, 1.0f })
                {
                    auto ctx = brushing(s, d);
                    ctx.bpm                = bpm;
                    ctx.complexity         = ctx.fillIntensity = ctx.session.ghostNotes = complexity;
                    ctx.session.fillAmount = complexity;
                    if (SessionDrummer::swirl(ctx, kStyles.get(s)) <= 0.0f)
                        continue;
                    Player player;
                    for (int bar = 0; bar < 8; ++bar)
                    {
                        const auto played = player.play(ctx, bar);
                        ++bars;
                        double until = 0.0; // events are in playing order
                        for (int i = 0; i < played.count; ++i)
                        {
                            const auto& swirl = played.events[static_cast<size_t>(i)];
                            if (!isSustained(swirl.piece))
                                continue;
                            const double from = swirl.playedBeat, to = from + swirl.lengthBeats;
                            outside += from < until - 1e-6 || to > 4.0 + 1e-6 || to <= from ? 1 : 0;
                            until = to;
                            if (!played.isFillBar)
                                stirred += to - from;
                            for (int k = 0; k < played.count; ++k)
                            {
                                const auto& ev = played.events[static_cast<size_t>(k)];
                                if (!ev.overdub && ev.limb == swirl.limb && !isSustained(ev.piece) && ev.piece != DrumPiece::BrushSweep)
                                    overlaps += ev.playedBeat > from && ev.playedBeat < to ? 1 : 0;
                            }
                        }
                        stirring += played.isFillBar ? 0.0 : 4.0;
                    }
                }
    check(bars > 1000 && overlaps == 0, std::to_string(overlaps) + " strokes by a hand that is stirring");
    check(outside == 0, std::to_string(outside) + " swirls overlap or leave their bar");
    check(stirred > 0.75 * stirring, "Outside fills a swirl hardly ever stops (" + std::to_string(stirred / std::max(1.0, stirring)) + ")");
}

void testSwirlAmountAndSticks()
{
    auto brushStrokes = [](const CompositionContext& ctx, DrumPiece piece) {
        int n = 0;
        for (int bar = 0; bar < 4; ++bar)
            n += countOf(wanted(ctx, bar), piece);
        return n;
    };
    for (int s = 0; s < kStyles.count(); ++s)
    {
        auto ctx = brushing(s);
        const bool stirs = SessionDrummer::swirl(ctx, kStyles.get(s)) > 0.0f;
        check((brushStrokes(ctx, DrumPiece::BrushSwirl) == 4) == stirs, "A style that swirls does so in every bar" + at(s));

        ctx.session.swirl = 0.0f;
        check(brushStrokes(ctx, DrumPiece::BrushSwirl) == 0, "Swirl at zero: nobody stirs" + at(s));

        ctx.session.swirl   = 1.0f;
        ctx.session.brushes = false;
        for (int focus = 0; focus < static_cast<int>(TimekeeperFocus::Count); ++focus)
        {
            ctx.session.timekeeper = static_cast<TimekeeperFocus>(focus);
            for (int articulation = 0; articulation < 5; ++articulation)
            {
                ctx.session.timekeeperArticulation = articulation;
                check(brushStrokes(ctx, DrumPiece::BrushSwirl) == 0 && brushStrokes(ctx, DrumPiece::BrushSweep) == 0,
                      "Sticks neither stir nor sweep" + at(s, focus, articulation));
            }
        }
    }

    auto ctx = brushing(kStyles.findById("brush_ballad"));
    float before = 0.0f;
    for (const float amount : { 0.2f, 0.5f, 1.0f })
    {
        ctx.session.swirl = amount;
        const auto bar = wanted(ctx, 0);
        for (int i = 0; i < bar.count; ++i)
            if (isSustained(bar.events[static_cast<size_t>(i)].piece))
            {
                check(bar.events[static_cast<size_t>(i)].velocity > before * 1.3f, "More Swirl is louder: " + std::to_string(amount));
                before = bar.events[static_cast<size_t>(i)].velocity;
            }
    }

    // Whatever else the leading hand is told to keep time on, it does.
    ctx.session.swirl = 0.5f;
    for (const char* style : { "brush_ballad", "brush_train" })
        for (const auto& [focus, family] : { std::pair{ TimekeeperFocus::HiHat, DrumFamily::HiHat }, std::pair{ TimekeeperFocus::Cymbals, DrumFamily::Cymbal },
                                             std::pair{ TimekeeperFocus::Toms, DrumFamily::Tom }, std::pair{ TimekeeperFocus::Snare, DrumFamily::Snare } })
        {
            ctx.styleIndex         = kStyles.findById(style);
            ctx.session.timekeeper = focus;
            const DrumFamily played = family;
            const auto hits = stepsWhere(wanted(ctx, 0), [&](const DrumEvent& ev) {
                return pieceToFamily(ev.piece) == played && ev.piece != DrumPiece::HiHatPedal && !isSustained(ev.piece);
            });
            check(hits.size() >= (focus == TimekeeperFocus::Snare ? 3u : 6u), "A brush style keeps time anywhere on the kit" + at(ctx.styleIndex, static_cast<int>(focus)));
        }
    ctx.styleIndex         = kStyles.findById("brush_ballad");
    ctx.session.timekeeper = TimekeeperFocus::Auto;
    ctx.session.swirl      = 0.0f;
    check(stepsOf(wanted(ctx, 0), DrumPiece::Snare).size() >= 7, "Without a swirl two brushes tap the time");

    ctx.session.brushes = false;
    ctx.session.swirl   = 0.5f;
    check(SessionDrummer::resolveTimekeeper(ctx, kStyles.get(ctx.styleIndex), kDrummers.get(0)) == TimekeeperFocus::HiHat
              && stepsOf(wanted(ctx, 0), DrumPiece::HiHatClosed).size() >= 8, "With sticks a brush style keeps time on the hi-hat");
}

void testBrushesRollOnBothHands()
{
    const int train = kStyles.findById("brush_train");
    const Steps offbeats = { 2, 6, 10, 14 };
    for (int d = 0; d < kDrummers.count(); ++d)
    {
        auto ctx = brushing(train, d);
        ctx.bpm        = 104.0;
        ctx.complexity = 0.7f;
        Player player;
        for (int bar = 0; bar < 4; ++bar)
        {
            const auto played = player.play(ctx, bar);
            float softest = 1.0f, loudest = 0.0f;
            int   wrongHand = 0;
            for (int i = 0; i < played.count; ++i)
            {
                const auto& ev = played.events[static_cast<size_t>(i)];
                if (ev.piece != DrumPiece::Snare)
                    continue;
                wrongHand += (ev.limb == leadHand(d)) != ((ev.stepIndex & 1) == 0) ? 1 : 0;
                if (offbeats.count(ev.stepIndex) == 1)
                    softest = std::min(softest, ev.velocity);
                else if ((ev.stepIndex & 3) != 3) // these lean in as the part gets busier
                    loudest = std::max(loudest, ev.velocity);
            }
            const auto where = at(train, d, bar);
            check(stepsOf(played, DrumPiece::Snare).size() >= 15 && wrongHand == 0, "Two brushes take turns on sixteenths" + where);
            check(softest > 1.6f * loudest, "The offbeats stand out (" + std::to_string(softest) + " and " + std::to_string(loudest) + ")" + where);
            check(stepsOf(played, DrumPiece::HiHatPedal) == offbeats && countOf(played, DrumPiece::BrushSwirl) == 0,
                  "The foot goes along, nobody stirs" + where);
        }
    }
}

// ---------------------------------------------------------------------------
// Limbs and feel
// ---------------------------------------------------------------------------
void testEverythingIsPlayable()
{
    long bars = 0, landings = 0, kicksUnderCrash = 0, backbeats = 0, keptBackbeats = 0;
    int unplayable = 0, missedCrashes = 0;
    for (int s = 0; s < kStyles.count(); ++s)
    {
        const auto& style = kStyles.get(s);
        for (int d = 0; d < kDrummers.count(); ++d)
        {
            for (const double bpm : { static_cast<double>(style.tempoMinBpm), static_cast<double>(style.tempoMaxBpm), 210.0 })
            {
                for (const auto& [complexity, energy] : { std::pair{ 0.3f, 0.95f }, std::pair{ 0.7f, 0.5f }, std::pair{ 1.0f, 1.0f } })
                {
                    auto ctx = playing(s, d);
                    ctx.bpm                = bpm;
                    ctx.complexity         = complexity;
                    ctx.energy             = energy;
                    ctx.fillIntensity      = complexity;
                    ctx.sectionIndex       = energy > 0.9f ? 3 : 1;
                    ctx.session.fillAmount = energy; // up to every bar, with mid-bar fills
                    ctx.session.ghostNotes = complexity;
                    ctx.session.fillSeed   = ctx.session.grooveSeed = static_cast<uint32_t>(d + 1);
                    Player player;
                    for (int bar = 0; bar < 8; ++bar)
                    {
                        const auto played = player.play(ctx, bar);
                        const auto asked  = wanted(ctx, bar);
                        ++bars;
                        if (!LimbSimulator::verifyPlayablePerformed(played, kDrummers.get(d), bpm, bar > 0 ? &player.before : nullptr))
                            ++unplayable;

                        const auto state = atBar(ctx, bar).session.bar;
                        if (state.landing == FillLanding::Crash || state.landing == FillLanding::BothCrashes)
                        {
                            ++landings;
                            missedCrashes   += stepsOf(played, SessionDrummer::landingCrash(state.landingSeed)).count(0) == 0 ? 1 : 0;
                            kicksUnderCrash += static_cast<long>(stepsOf(played, DrumPiece::Kick).count(0));
                        }
                        const auto isBackbeat = [](const DrumEvent& ev) {
                            return ev.anchor && pieceToFamily(ev.piece) == DrumFamily::Snare;
                        };
                        const auto askedSnares = stepsWhere(asked, isBackbeat), playedSnares = stepsWhere(played, isBackbeat);
                        backbeats     += static_cast<long>(askedSnares.size());
                        keptBackbeats += static_cast<long>(std::count_if(askedSnares.begin(), askedSnares.end(),
                                                                         [&](int st) { return playedSnares.count(st) == 1; }));
                    }
                }
            }
        }
    }
    check(unplayable == 0, std::to_string(unplayable) + " of " + std::to_string(bars) + " bars ask too much of two hands and two feet");
    check(landings > 1000 && missedCrashes == 0, std::to_string(missedCrashes) + " of " + std::to_string(landings) + " fills miss their crash");
    check(kicksUnderCrash >= landings * 99 / 100, "Crashes have a kick under them (" + std::to_string(kicksUnderCrash) + " of " + std::to_string(landings) + ")");
    check(backbeats > 1000 && keptBackbeats == backbeats,
          std::to_string(backbeats - keptBackbeats) + " of " + std::to_string(backbeats) + " backbeats lost");
}

void testSwing()
{
    auto ctx = playing();
    ctx.session.fillAmount        = 0.0f;
    ctx.session.ghostNotes        = 0.0f;
    ctx.session.timekeeperPattern = 5; // sixteenths
    ctx.bpm                       = 80.0;
    ctx.feel.grooveAmount         = 0.0f;
    ctx.feel.timingVariation      = 0.0f;
    auto hat = [&](float swing, SwingGrid grid) {
        ctx.feel.swing     = swing;
        ctx.feel.swingGrid = grid;
        const auto bar = Player{}.play(ctx, 0);
        std::vector<std::pair<int, double>> hits; // step, played position within the beat
        for (int i = 0; i < bar.count; ++i)
        {
            const auto& ev = bar.events[static_cast<size_t>(i)];
            if (pieceToFamily(ev.piece) == DrumFamily::HiHat && ev.beatPosition >= 1.0 && ev.beatPosition < 2.0)
                hits.emplace_back(ev.stepIndex & 3, ev.playedBeat - 1.0);
        }
        std::sort(hits.begin(), hits.end());
        return hits;
    };
    auto lands = [](const std::vector<std::pair<int, double>>& hits, std::vector<std::pair<int, double>> expected) {
        bool ok = hits.size() == expected.size();
        for (size_t i = 0; ok && i < hits.size(); ++i)
            ok = hits[i].first == expected[i].first && std::abs(hits[i].second - expected[i].second) < 0.004;
        return ok;
    };
    check(lands(hat(0.0f, SwingGrid::Eighth), { { 0, 0.0 }, { 1, 0.25 }, { 2, 0.5 }, { 3, 0.75 } }), "Straight");
    check(lands(hat(0.2f, SwingGrid::Eighth), { { 0, 0.0 }, { 1, 0.275 }, { 2, 0.55 }, { 3, 0.775 } }), "Light swing stretches the sixteenths");
    check(lands(hat(2.0f / 3.0f, SwingGrid::Eighth), { { 0, 0.0 }, { 1, 1.0 / 3.0 }, { 2, 2.0 / 3.0 } }), "Two thirds is a triplet feel");
    check(lands(hat(1.0f, SwingGrid::Eighth), { { 0, 0.0 }, { 2, 0.75 } }), "Full swing is dotted and drops what no longer fits");
    check(lands(hat(1.0f, SwingGrid::Sixteenth), { { 0, 0.0 }, { 1, 0.375 }, { 2, 0.5 }, { 3, 0.875 } }), "Sixteenth swing moves only the sixteenths");
}

void testHumanizeDrifts()
{
    auto ctx = playing();
    ctx.session.fillAmount        = 0.0f;
    ctx.session.timekeeperPattern = 2;
    ctx.feel.grooveAmount         = 1.0f;
    ctx.feel.timingVariation      = 1.0f;
    Player player;
    std::vector<double> offset;
    for (int bar = 0; bar < 32; ++bar)
    {
        const auto played = player.play(ctx, bar);
        for (int st = 0; st < 16; st += 4)
            for (int i = 0; i < played.count; ++i)
                if (played.events[static_cast<size_t>(i)].stepIndex == st && pieceToFamily(played.events[static_cast<size_t>(i)].piece) == DrumFamily::HiHat)
                    offset.push_back(played.events[static_cast<size_t>(i)].timingOffsetMs);
    }
    double mean = 0.0, spread = 0.0, step = 0.0, largest = 0.0;
    for (const double o : offset) mean += o / static_cast<double>(offset.size());
    for (size_t i = 0; i < offset.size(); ++i)
    {
        spread += (offset[i] - mean) * (offset[i] - mean) / static_cast<double>(offset.size());
        largest = std::max(largest, std::abs(offset[i] - mean));
        if (i > 0) step += (offset[i] - offset[i - 1]) * (offset[i] - offset[i - 1]) / static_cast<double>(offset.size() - 1);
    }
    // Independent jitter would make neighbours differ by twice the variance.
    check(offset.size() > 100 && spread > 0.25 && step < spread * 1.4, "Timing wanders instead of scattering");
    check(largest < 30.0, "Timing stays within reach of the beat");
}

// ---------------------------------------------------------------------------
// Engine: parameters, state, export
// ---------------------------------------------------------------------------
struct PlayedHit
{
    double beat     = 0.0; // song position [quarter notes]
    int    velocity = 0;
};

// Runs the engine the way a host does and collects the note-ons.
struct Host
{
    explicit Host(DrummerEngine& e, double tempo = 120.0, int size = 512) : engine(e), bpm(tempo), blockSize(size)
    {
        engine.prepare(kRate, blockSize);
        for (size_t b = 0; b < kNumMixerBuses; ++b)
        {
            left[b].assign(static_cast<size_t>(blockSize), 0.0f);
            right[b].assign(static_cast<size_t>(blockSize), 0.0f);
            outL[b] = left[b].data();
            outR[b] = right[b].data();
        }
    }

    double sampleBeats() const { return bpm / (60.0 * kRate); }
    double blockBeats() const { return blockSize * sampleBeats(); }

    std::vector<PlayedHit> block(bool playing, double position, int samples = 0)
    {
        engine.processBlock(nullptr, nullptr, outL, outR, samples > 0 ? samples : blockSize, midi, playing, bpm, position);
        std::vector<PlayedHit> hits;
        for (size_t i = 0; i < midi.size(); ++i)
            if (midi[i].isNoteOn())
                hits.push_back({ position + midi[i].sampleOffset * sampleBeats(), midi[i].getVelocity() });
        return hits;
    }

    // Plays from `from` up to the bar line at `to`. Hosts round positions: `grid` is the smallest step
    // they tell apart. `planned` gets the hits of every bar the engine shows on the way.
    std::vector<PlayedHit> play(double from, double to, double grid = 0.0, std::vector<PlayedHit>* planned = nullptr)
    {
        std::vector<PlayedHit> hits;
        const auto beforeEnd = [&](const PlayedHit& hit) { return hit.beat < to - 0.01; }; // the last block may cross it
        int shown = -1;
        for (int n = 0; from + n * blockBeats() < to; ++n)
        {
            const double exact  = from + n * blockBeats();
            const auto   played = block(true, grid > 0.0 ? std::round(exact / grid) * grid : exact);
            std::copy_if(played.begin(), played.end(), std::back_inserter(hits), beforeEnd);
            const auto bar = engine.getDisplayBarSnapshot();
            if (planned == nullptr || bar.barIndex == shown)
                continue;
            shown = bar.barIndex;
            for (int i = 0; i < bar.count; ++i)
            {
                const auto&     ev = bar.events[static_cast<size_t>(i)];
                const PlayedHit hit{ shown * 4.0 + ev.playedBeat, std::clamp(static_cast<int>(std::lround(ev.velocity * 127.0f)), 1, 127) };
                if (!ev.muted && beforeEnd(hit))
                    planned->push_back(hit);
            }
        }
        return hits;
    }

    static constexpr double kRate = 48000.0;

    DrummerEngine&  engine;
    double          bpm;
    int             blockSize;
    std::array<std::vector<float>, kNumMixerBuses> left, right;
    float*          outL[kNumMixerBuses]{};
    float*          outR[kNumMixerBuses]{};
    MidiEventBuffer midi;
};

std::vector<PatternMidiEvent> notesOf(const std::vector<uint8_t>& smf)
{
    std::vector<PatternMidiEvent> events, notes;
    double last = 0.0;
    check(MidiFileReader::parseBytes(smf.data(), smf.size(), events, last), "Export is a readable MIDI file");
    std::copy_if(events.begin(), events.end(), std::back_inserter(notes), [](const PatternMidiEvent& e) { return e.isNoteOn(); });
    return notes;
}

std::vector<uint32_t> fillSeeds(const DrummerEngine& engine)
{
    std::vector<uint32_t> seeds;
    const auto plan = engine.getSessionRegionPlan(0);
    for (int i = 0; i < plan.bars; ++i)
        seeds.push_back(plan.bar[static_cast<size_t>(i)].fill.seed);
    return seeds;
}

void press(DrummerEngine& engine, uint32_t trigger)
{
    engine.setParameter(trigger, 1.0f);
    engine.setParameter(trigger, 0.0f);
}

void testStylesHaveTheirOwnTouch()
{
    // An electronic part sits on the grid, a band breathes.
    auto wander = [](const char* style) {
        auto ctx = playing(kStyles.findById(style));
        ctx.session.fillAmount = 0.0f;
        Player player;
        double lowest = 1e9, highest = -1e9;
        for (int bar = 0; bar < 16; ++bar)
        {
            const auto played = player.play(ctx, bar);
            for (int i = 0; i < played.count; ++i)
            {
                const auto& ev = played.events[static_cast<size_t>(i)];
                if (ev.piece != DrumPiece::Kick || (ev.stepIndex & 3) != 0)
                    continue;
                lowest  = std::min(lowest, static_cast<double>(ev.timingOffsetMs));
                highest = std::max(highest, static_cast<double>(ev.timingOffsetMs));
            }
        }
        return highest - lowest;
    };
    check(wander("electronic") < 4.0 && wander("rock") > 8.0, "Electronic kicks are tight, rock kicks breathe ("
          + std::to_string(wander("electronic")) + " and " + std::to_string(wander("rock")) + " ms)");

    // Rock crashes out of a fill in the middle of a region, country carries on.
    auto crashes = [](const char* style) {
        auto ctx = playing(kStyles.findById(style));
        ctx.session.fillAmount = 0.5f;
        int fills = 0, crashed = 0;
        for (uint32_t seed = 1; seed <= 60; ++seed)
        {
            ctx.session.fillSeed = seed;
            if (!atBar(ctx, 3).session.bar.fill.active)
                continue;
            ++fills;
            crashed += atBar(ctx, 4).session.bar.landing == FillLanding::Crash ? 1 : 0;
        }
        return fills > 0 ? static_cast<float>(crashed) / static_cast<float>(fills) : 0.0f;
    };
    check(crashes("rock") > 0.70f && crashes("country") < 0.25f, "Styles end their fills differently ("
          + std::to_string(crashes("rock")) + " and " + std::to_string(crashes("country")) + ")");

    // Punk hardly ghosts on its own, but does when asked to.
    auto ghosts = [](const char* style, float amount) {
        auto ctx = playing(kStyles.findById(style));
        ctx.session.fillAmount = 0.0f;
        ctx.session.ghostNotes = amount;
        return stepsWhere(wanted(ctx, 0), [](const DrumEvent& ev) {
            return pieceToFamily(ev.piece) == DrumFamily::Snare && ev.velocity < 0.40f;
        }).size();
    };
    const float usual = playing().session.ghostNotes;
    check(ghosts("punk", usual) <= 1 && ghosts("punk", usual) < ghosts("country", usual), "Punk leaves the ghost notes to others");
    check(ghosts("punk", 1.0f) >= 3, "Ghost Notes at full brings them in any style");
}

void testTimeIsKeptInTheStylesOwnWay()
{
    auto ctxOf = [](const char* style, TimekeeperFocus focus, float energy) {
        auto ctx = playing(kStyles.findById(style));
        ctx.accentAmount       = 0.0f;
        ctx.energy             = energy;
        ctx.complexity         = 0.6f;
        ctx.session.fillAmount = 0.0f;
        ctx.session.timekeeper = focus;
        return ctx;
    };
    // Mean velocity of a family's groove hits on the beats, or between them.
    auto level = [&](const char* style, TimekeeperFocus focus, DrumFamily family, bool onBeat) {
        const auto bar = wanted(ctxOf(style, focus, 0.86f), 0);
        float sum = 0.0f;
        int   n   = 0;
        for (int i = 0; i < bar.count; ++i)
        {
            const auto& ev = bar.events[static_cast<size_t>(i)];
            if (pieceToFamily(ev.piece) != family || ev.piece == DrumPiece::HiHatPedal || (ev.stepIndex & 1) != 0
                || ((ev.stepIndex & 3) == 0) != onBeat)
                continue;
            sum += ev.velocity;
            ++n;
        }
        return n > 0 ? sum / static_cast<float>(n) : 0.0f;
    };
    constexpr auto kHat = TimekeeperFocus::HiHat, kCymbals = TimekeeperFocus::Cymbals;
    check(level("rock", kHat, DrumFamily::HiHat, true) > level("country", kHat, DrumFamily::HiHat, true) + 0.12f, "Rock digs into the hat, country does not");
    check(level("electronic", kHat, DrumFamily::HiHat, false) > level("electronic", kHat, DrumFamily::HiHat, true) + 0.10f,
          "Offbeat hats are what a house beat hangs on (" + std::to_string(level("electronic", kHat, DrumFamily::HiHat, false)) + " and "
              + std::to_string(level("electronic", kHat, DrumFamily::HiHat, true)) + ")");
    check(level("rnb", kCymbals, DrumFamily::Cymbal, true) > level("rnb", kCymbals, DrumFamily::Cymbal, false) + 0.25f, "A soulful ride is only touched between the beats");

    // A ride stays a ride however hard it gets; a crash takes over in styles that open the hat.
    for (int s = 0; s < kStyles.count(); ++s)
    {
        const auto& style = kStyles.get(s);
        if (style.session.brushes || style.subdivisions != 16)
            continue;
        const auto pieces = piecesOf(wanted(ctxOf(style.id.c_str(), kCymbals, 0.80f), 0), DrumFamily::Cymbal);
        const bool bells  = style.primaryOstinatoPiece == DrumPiece::RideBell;
        check(pieces.count(DrumPiece::RideBell) == (bells ? 1u : 0u) && !pieces.empty(), "Cymbals mean the ride" + at(s));
    }
    const auto rock = wanted(ctxOf("rock", kCymbals, 1.0f), 0);
    check(stepsOf(rock, DrumPiece::Crash2) == Steps{ 0, 4, 8, 12 }, "At full tilt rock rides the crash in quarters");
    check(stepsOf(wanted(ctxOf("rnb", kCymbals, 1.0f), 0), DrumPiece::Crash2).empty(), "R&B never does");

    // Boom bap leans on the beats, a half-time hat runs through evenly.
    auto spread = [&](double bpm) {
        auto ctx = ctxOf("hiphop", kHat, 0.86f);
        ctx.bpm  = bpm;
        const auto bar = wanted(ctx, 0);
        float low = 1.0f, high = 0.0f;
        for (int i = 0; i < bar.count; ++i)
        {
            const auto& ev = bar.events[static_cast<size_t>(i)];
            if (ev.piece != DrumPiece::HiHatClosed)
                continue;
            low  = std::min(low, ev.velocity);
            high = std::max(high, ev.velocity);
        }
        return high - low;
    };
    check(spread(88.0) > 0.12f && spread(140.0) < 0.07f, "Half-time hats are even (" + std::to_string(spread(88.0)) + " and " + std::to_string(spread(140.0)) + ")");
}

void testIntensitySetsTheVelocity()
{
    auto ctx = playing();
    ctx.session.fillAmount = 0.0f;
    float last = 0.0f;
    for (int i = 0; i <= 10; ++i)
    {
        ctx.energy = static_cast<float>(i) * 0.1f;
        const auto bar = wanted(ctx, 0);
        float kick = 0.0f;
        for (int e = 0; e < bar.count; ++e)
            if (bar.events[static_cast<size_t>(e)].piece == DrumPiece::Kick && bar.events[static_cast<size_t>(e)].stepIndex == 0)
                kick = bar.events[static_cast<size_t>(e)].velocity;
        check(i == 0 ? (kick > 0.40f && kick < 0.55f) : kick >= last, "Kick gets louder with intensity (" + std::to_string(i) + ")");
        last = kick;
    }
    check(last > 0.90f, "Full intensity hits hard");
}

void testSessionTraitsLoadFromExpansions()
{
    const auto dir = std::filesystem::temp_directory_path() / "groovemind_test_session_traits";
    std::filesystem::create_directories(dir);
    auto load = [&](const char* name, const std::string& session, StyleModel& out) {
        const auto file = dir / (std::string(name) + ".json");
        std::ofstream(file) << "{ \"id\": \"" << name << "\", \"name\": \"" << name << "\", \"tempo_max\": 100, "
                               "\"syncopation_bias\": 0.75, \"kick_weights\": [1, 0, 0, 0.5]" << session << " }";
        StyleLibrary library;
        std::string error;
        const bool ok = library.loadExpansionJson(file, &error);
        out = library.get(library.findById(name));
        return ok;
    };

    StyleModel style;
    check(load("traits", ", \"session\": { \"kick_weights\": [1, 0.2, 0.3], \"sixteenths\": 0.6, \"busy_hats\": 0.7, "
                         "\"open_hats\": 2, \"ghosts\": 1.2, \"phrase_crash\": 0.4, \"fill_toms\": 0.8, "
                         "\"looseness\": 0.3, \"half_time_bpm\": 95, \"force\": 0.9, \"time_levels\": [0.7, 0.5, 0.2], "
                         "\"time_open\": 0.6, \"time_ride\": 0.4 }", style), "A style with session traits loads");
    const auto& t = style.session;
    check(t.kick[1] == 0.2f && t.sixteenths == 0.6f && t.busyHats == 0.7f && t.openHats == 2.0f && t.ghosts == 1.2f
              && t.phraseCrash == 0.4f && t.fillToms == 0.8f && t.looseness == 0.3f && t.halfTimeBpm == 95.0f
              && t.force == 0.9f && t.time == std::array<float, 3>{ 0.7f, 0.5f, 0.2f } && t.timeOpen == 0.6f && t.timeRide == 0.4f,
          "Session traits are taken from the file");

    check(load("plain", "", style), "A style without session traits loads");
    check(style.session.kick == style.kickWeights && style.session.sixteenths > 0.9f && style.session.busyHats >= 0.0f
              && style.session.openHats >= 0.0f && style.session.ghosts > 0.0f && style.session.phraseCrash >= 0.0f
              && style.session.fillToms >= 0.0f && style.session.looseness == 1.0f && style.session.halfTimeBpm == 160.0f
              && style.session.force == 1.0f && style.session.time[0] == 0.80f && style.session.timeOpen == style.session.time[1]
              && style.session.timeRide == style.session.time[1],
          "Missing session traits follow from the rest of the style");

    // Eighths a style is less sure about still belong to its groove, straight or swung.
    auto hatsOf = [&](float complexity) {
        auto ctx = playing();
        ctx.complexity         = complexity;
        ctx.session.fillAmount = 0.0f;
        ComposedBar bar{};
        bar.subdivisions = style.subdivisions;
        bar.clear();
        SessionDrummer::compose(atBar(ctx, 1), style, kDrummers.get(0), bar);
        return stepsWhere(bar, [](const DrumEvent& ev) { return pieceToFamily(ev.piece) == DrumFamily::HiHat; });
    };
    check(load("straight", ", \"ostinato_weights\": [1, 0, 0.6, 0, 1, 0, 0.6, 0, 1, 0, 0.6, 0, 1, 0, 0.6, 0]", style), "A straight style loads");
    check(hatsOf(0.1f) == Steps{ 0, 4, 8, 12 } && hatsOf(0.5f) == Steps{ 0, 2, 4, 6, 8, 10, 12, 14 }, "Weaker eighths join the beats");
    check(load("swung", ", \"subdivisions\": 12, \"ostinato_weights\": [1, 0, 0.6, 1, 0, 0.6, 1, 0, 0.6, 1, 0, 0.6]", style), "A swung style loads");
    check(style.subdivisions == 12 && hatsOf(0.1f) == Steps{ 0, 3, 6, 9 } && hatsOf(0.5f) == Steps{ 0, 2, 3, 5, 6, 8, 9, 11 }, "So do swung ones");
    std::filesystem::remove_all(dir);
}

void testFillsLeaveRoomForTheLanding()
{
    // Fills in every bar, some of them a whole bar long: each has to wait for the last one's crash.
    int landed = 0;
    for (int d = 0; d < kDrummers.count(); ++d)
    {
        for (uint32_t seed = 1; seed <= 20; ++seed)
        {
            auto ctx = playing(kRock, d);
            ctx.bpm                = 190.0;
            ctx.fillIntensity      = 1.0f;
            ctx.session.fillAmount = 1.0f;
            ctx.session.fillSeed   = seed;
            Player player;
            for (int bar = 0; bar < 8; ++bar)
            {
                const auto played = player.play(ctx, bar);
                const auto state  = atBar(ctx, bar).session.bar;
                if (state.landing != FillLanding::Crash && state.landing != FillLanding::BothCrashes)
                    continue;
                ++landed;
                check(!state.fill.active || state.fill.startStep > 0, "A fill waits for the crash of the last one");
                check(stepsOf(played, SessionDrummer::landingCrash(state.landingSeed)).count(0) == 1,
                      "The crash is played" + at(kRock, d, static_cast<int>(seed)));
            }
        }
    }
    check(landed > 200, "Enough crashes to judge (" + std::to_string(landed) + ")");
}

void testRegenerateAndFillLock()
{
    auto engine = std::make_unique<DrummerEngine>();
    const auto fills  = fillSeeds(*engine);
    const auto region = engine->exportRegionMidi(0);
    check(engine->exportRegionMidi(0) == region, "Exporting twice gives the same region");

    engine->setParameter(PARAM_FILL_LOCK, 1.0f);
    bool changed = false;
    for (int i = 0; i < 4; ++i)
    {
        press(*engine, PARAM_REGENERATE);
        changed = changed || engine->exportRegionMidi(0) != region;
        check(fillSeeds(*engine) == fills, "Lock Fills keeps the fills");
    }
    check(changed, "Regenerate plays another take");

    engine->setParameter(PARAM_FILL_LOCK, 0.0f);
    engine->midiMap().assign(20, MidiControlTarget::Regenerate);
    engine->handleIncomingMidiCc(20, 127);
    check(fillSeeds(*engine) != fills, "Regenerate over MIDI replaces unlocked fills");
}

void testRegionPlanAndExport()
{
    auto engine = std::make_unique<DrummerEngine>();
    Host host(*engine);
    engine->setParameter(PARAM_REGION_LENGTH, 0.0f); // 4 bars
    engine->setParameter(PARAM_FILL_AMOUNT, 0.5f);
    host.play(0.0, 4.0 * 5.0 + 0.5); // into the second region

    const auto plan = engine->getSessionRegionPlan(engine->getTelemetry().currentBar);
    check(plan.firstBar == 4 && plan.bars == 4 && plan.bar[3].fill.active, "The plan covers the region being played");
    const auto notes = notesOf(engine->exportRegionMidi(5));
    check(notes.size() > 40 && notes.back().timeSeconds < 8.05, "Region export has the four bars of the region");

    // The bar being heard and the exported one are the same music.
    const auto heard = engine->getDisplayBarSnapshot();
    int found = 0, hits = 0;
    for (int i = 0; i < heard.count; ++i)
    {
        const auto& ev = heard.events[static_cast<size_t>(i)];
        if (ev.stepIndex == 0) // hits next to the bar line may differ: the export has no bar before the region
            continue;
        ++hits;
        found += std::any_of(notes.begin(), notes.end(), [&](const PatternMidiEvent& n) {
            return n.note == pieceToMidiNote(ev.piece) && std::abs(n.timeSeconds - (4.0 + ev.playedBeat) * 0.5) < 0.004;
        }) ? 1 : 0;
    }
    check(heard.barIndex == 5 && hits > 8 && found == hits, "Region export matches playback (" + std::to_string(found) + " of " + std::to_string(hits) + ")");

    EngineCommand cmd;
    cmd.kind          = EngineCommandKind::UpsertLimbEdit;
    cmd.limbEdit.step = 5;
    cmd.limbEdit.limb = Limb::LeftHand;
    cmd.limbEdit.piece  = DrumPiece::AuxPerc;
    cmd.limbEdit.addHit = true;
    engine->postCommand(cmd);
    host.block(true, 4.0 * 5.0 + 0.5);
    const auto edited = notesOf(engine->exportRegionMidi(5));
    check(std::count_if(edited.begin(), edited.end(), [](const PatternMidiEvent& n) { return n.note == pieceToMidiNote(DrumPiece::AuxPerc); }) == 4,
          "Region export carries the limb edits");

    engine->setParameter(PARAM_SESSION_MODE, 0.0f);
    const auto off = engine->getSessionRegionPlan(0);
    check(std::none_of(off.bar.begin(), off.bar.end(), [](const SessionBarState& b) { return b.fill.active; }),
          "No fill plan while the session player is off");
}

// What the editor draws is the region that is exported, and the dots in its pattern lists are what
// the drummer plays once the pattern is chosen.
void testEditorShowsWhatIsPlayed()
{
    auto engine = std::make_unique<DrummerEngine>();
    const auto hitsOf = [](const ComposedBar& bar) {
        std::vector<std::tuple<int, DrumPiece, float>> hits;
        for (int i = 0; i < bar.count; ++i)
            if (const auto& ev = bar.events[static_cast<size_t>(i)]; !ev.muted)
                hits.emplace_back(ev.stepIndex, ev.piece, ev.velocity);
        return hits;
    };
    for (const bool song : { false, true })
    {
        const std::string where = song ? " (song)" : " (region)";
        engine->setParameter(PARAM_ARRANGER_ENABLED, song ? 1.0f : 0.0f);
        const auto plan = engine->getSessionRegionPlan(0);
        const auto bars = engine->composeRegion(plan);
        size_t hits = 0;
        for (const auto& bar : bars)
            hits += hitsOf(bar).size();
        check(static_cast<int>(bars.size()) == plan.bars && bars.front().barIndex == plan.firstBar
                  && bars.back().isFillBar == plan.bar[static_cast<size_t>(plan.bars - 1)].fill.active,
              "The editor gets every bar of the region" + where);
        check(hits > 10 && notesOf(engine->exportRegionMidi(0)).size() == hits, "Region export has the hits on screen" + where);

        for (const uint32_t param : { uint32_t{ PARAM_KICK_SNARE_PATTERN }, uint32_t{ PARAM_TIMEKEEPER_PATTERN }, uint32_t{ PARAM_PERCUSSION } })
        {
            const int before = static_cast<int>(engine->getParameter(param));
            for (int choice = 0; choice < static_cast<int>(kParamSpecs[param].choiceCount); ++choice)
            {
                const auto shown = hitsOf(engine->previewPattern(0, param, choice));
                check(static_cast<int>(engine->getParameter(param)) == before, "Looking at a pattern does not choose it");
                engine->setParameter(param, static_cast<float>(choice));
                check(shown == hitsOf(engine->composeRegion(engine->getSessionRegionPlan(0)).front()),
                      std::string("Preview matches ") + kParamSpecs[param].name + " " + std::to_string(choice) + where);
                engine->setParameter(param, static_cast<float>(before));
            }
        }
    }
}

// Without the session player the region in view has the same bars as playback, fills and crashes included.
void testRegionWithoutSession()
{
    for (const float fillMode : { 0.0f, 2.0f }) // auto, off
    {
        auto engine = std::make_unique<DrummerEngine>();
        engine->setParameter(PARAM_SESSION_MODE, 0.0f);
        engine->setParameter(PARAM_FILL_MODE, fillMode);
        Host host(*engine);
        int fills = 0, crashes = 0, same = 0, bars = 0;
        const auto region = engine->composeRegion(engine->getSessionRegionPlan(0));
        for (const auto& bar : region)
        {
            host.play(4.0 * bar.barIndex, 4.0 * bar.barIndex + 1.0);
            const auto heard = engine->getDisplayBarSnapshot();
            std::set<std::pair<int, DrumPiece>> inView, played;
            for (int i = 0; i < bar.count; ++i)
                inView.emplace(bar.events[static_cast<size_t>(i)].stepIndex, bar.events[static_cast<size_t>(i)].piece);
            for (int i = 0; i < heard.count; ++i)
                played.emplace(heard.events[static_cast<size_t>(i)].stepIndex, heard.events[static_cast<size_t>(i)].piece);
            ++bars;
            same    += heard.barIndex == bar.barIndex && inView == played ? 1 : 0;
            fills   += bar.isFillBar ? 1 : 0;
            crashes += std::any_of(played.begin(), played.end(), [](const auto& hit) { return hit.first == 0 && getPieceInfo(hit.second).family == DrumFamily::Cymbal; }) ? 1 : 0;
            host.play(4.0 * bar.barIndex + 1.0, 4.0 * bar.barIndex + 4.0);
        }
        check(bars >= 8 && same == bars, "The region without a session player is what plays: " + std::to_string(same) + " of " + std::to_string(bars));
        // After a fill down to the floor tom no hand is back in time for the crash.
        check(fills == (fillMode == 0.0f ? bars / 4 : 0) && (fills > 0 || crashes > 0), "... with a fill in every fourth bar, if there are any: " + std::to_string(fills) + " and " + std::to_string(crashes) + " crashes");
    }
}

// Same hits, each once, no further apart than `tolerance` beats.
bool sameHits(std::vector<PlayedHit> a, std::vector<PlayedHit> b, double tolerance)
{
    if (a.size() != b.size())
        return false;
    const auto earlier = [](const PlayedHit& x, const PlayedHit& y) { return x.beat < y.beat; };
    std::sort(a.begin(), a.end(), earlier);
    std::sort(b.begin(), b.end(), earlier);
    std::vector<bool> taken(b.size(), false);
    for (const auto& hit : a)
    {
        bool found = false;
        for (size_t i = 0; i < b.size() && !found; ++i)
            if (!taken[i] && hit.velocity == b[i].velocity && std::abs(hit.beat - b[i].beat) <= tolerance)
                taken[i] = found = true;
        if (!found)
            return false;
    }
    return true;
}

void testEveryHitPlaysOnce()
{
    for (const bool session : { true, false })
        for (const double bpm : { 90.0, 120.0, 133.7, 174.0 })
            for (const int blockSize : { 64, 480, 512, 1024 })
                for (const double grid : { 0.0, 1.0 / 960.0 })
                {
                    auto engine = std::make_unique<DrummerEngine>();
                    engine->setParameter(PARAM_SESSION_MODE, session ? 1.0f : 0.0f);
                    Host host(*engine, bpm, blockSize);
                    std::vector<PlayedHit> planned;
                    const auto   played = host.play(0.0, 16.0, grid, &planned);
                    check(planned.size() > 40 && sameHits(played, planned, grid + 1.01 * host.sampleBeats()),
                          "Every hit plays once, where it was planned (session " + std::to_string(session) + ", "
                              + std::to_string(bpm) + " BPM, blocks of " + std::to_string(blockSize) + ", grid "
                              + std::to_string(grid) + "): " + std::to_string(played.size()) + " of " + std::to_string(planned.size()));
                }
}

void testDownbeatsSurviveRounding()
{
    for (const double bpm : { 90.0, 120.0, 133.7, 174.0 })
        for (const double start : { 0.0, 16.0 })
        {
            auto exact = std::make_unique<DrummerEngine>();
            const auto expected = Host(*exact, bpm).play(start, start + 4.0);
            check(!expected.empty() && expected.front().beat < start + 0.03, "A bar starts with a hit");
            for (const double samples : { 1.0e-7, -1.0e-7, 0.45, -0.45 })
            {
                auto engine = std::make_unique<DrummerEngine>();
                Host host(*engine, bpm);
                const auto played = host.play(start + samples * host.sampleBeats(), start + 4.0);
                check(sameHits(played, expected, 1.51 * host.sampleBeats()),
                      "Playback that starts " + std::to_string(samples) + " samples behind beat " + std::to_string(start) + " at "
                          + std::to_string(bpm) + " BPM keeps every hit: " + std::to_string(played.size()) + " of " + std::to_string(expected.size()));
            }
        }

    // A loop of two bars whose end falls between two samples, from a host that ends a block there.
    for (const double bpm : { 91.3, 100.1, 120.0, 133.7, 171.9 })
    {
        auto straight = std::make_unique<DrummerEngine>();
        auto engine   = std::make_unique<DrummerEngine>();
        const size_t expected = Host(*straight, bpm, 512).play(0.0, 8.0).size();
        Host host(*engine, bpm, 512);
        const int length = static_cast<int>(std::lround(8.0 / host.sampleBeats()));
        std::vector<size_t> passes;
        for (int pass = 0; pass < 4; ++pass)
        {
            size_t hits = 0;
            for (int at = 0; at < length; at += 512)
                hits += host.block(true, at * host.sampleBeats(), std::min(512, length - at)).size();
            passes.push_back(hits);
        }
        check(expected > 20 && std::count(passes.begin(), passes.end(), expected) == 4, "Every pass of a loop at " + std::to_string(bpm)
              + " BPM plays each hit once: " + std::to_string(passes[0]) + " and " + std::to_string(passes[1]) + " of " + std::to_string(expected));
    }
}

// A host whose blocks run past the end of its cycle and that rounds positions, as Logic does.
void testCycleTurnsBackInsideABlock()
{
    struct Cycle { double from, to; };
    struct Setup { double bpm; int blockSize; double grid; };
    for (const Setup& setup : { Setup{ 120.0, 2048, 1.0 / 15360.0 }, Setup{ 97.3, 1024, 1.0 / 960.0 }, Setup{ 168.0, 256, 1.0 / 15360.0 } })
        for (const Cycle cycle : { Cycle{ 0.0, 16.0 }, Cycle{ 16.0, 24.0 }, Cycle{ 2.0, 6.0 } })
        {
            const double      bpm       = setup.bpm;
            const int         blockSize = setup.blockSize;
            const std::string where     = " (beats " + std::to_string(cycle.from) + " to " + std::to_string(cycle.to) + " at "
                                        + std::to_string(bpm) + " BPM, blocks of " + std::to_string(blockSize) + ")";
            auto straight = std::make_unique<DrummerEngine>();
            auto engine   = std::make_unique<DrummerEngine>();
            Host host(*engine, bpm, blockSize);
            const double sample = host.sampleBeats(), length = cycle.to - cycle.from;
            CycleTracker tracker;
            std::vector<PlayedHit> played; // in beats since the start
            for (double passed = 0.0; passed < length * 5.5; passed += host.blockBeats())
            {
                const double position = cycle.from + passed - std::floor(passed / length + 1.0e-9) * length;
                tracker.beginBlock(true, std::round(position / setup.grid) * setup.grid, blockSize, sample);
                for (int offset = 0; offset < blockSize;)
                {
                    const auto slice = tracker.slice(offset, blockSize - offset);
                    for (const auto& hit : host.block(true, slice.ppq, slice.frames))
                        played.push_back({ passed + offset * sample + hit.beat - slice.ppq, hit.velocity });
                    offset += slice.frames;
                }
            }
            const auto expected = Host(*straight, bpm, blockSize).play(cycle.from, cycle.to);
            for (int pass = 1; pass < 5; ++pass) // the first turn is the one that shows where the cycle is
            {
                std::vector<PlayedHit> hits, wanted;
                for (const auto& hit : played)
                    if (hit.beat > pass * length + 0.1 && hit.beat < (pass + 1) * length + 0.1)
                        hits.push_back(hit);
                for (const auto& hit : expected)
                    for (const int turn : { pass, pass + 1 })
                        if (const double beat = hit.beat - cycle.from + turn * length; beat > pass * length + 0.1 && beat < (pass + 1) * length + 0.1)
                            wanted.push_back({ beat, hit.velocity });
                check(wanted.size() > 10 && sameHits(hits, wanted, setup.grid + 2.0 * sample), "Pass " + std::to_string(pass + 1) + " of a cycle has each hit once"
                      + where + ": " + std::to_string(hits.size()) + " of " + std::to_string(wanted.size()));
            }
        }

    // Without a cycle, and after somebody moved the playhead, every slice is a whole block.
    CycleTracker tracker;
    bool whole = true;
    const auto block = [&](bool playing, double ppq) {
        tracker.beginBlock(playing, ppq, 512, 0.0001);
        const auto slice = tracker.slice(0, 512);
        whole = whole && slice.frames == 512 && slice.ppq == ppq;
    };
    for (const double start : { 0.0, 7.3, 3.02 })
        for (int n = 0; n < 200; ++n)
            block(true, start + n * 0.0512);
    check(whole, "A jump of any other length is no cycle");
    // A cycle is forgotten when playback stops: a bounce afterwards must not turn back.
    for (const double start : { 0.0, 0.04 })
        for (int n = 0; start + n * 0.0512 < 8.0; ++n)
            block(true, start + n * 0.0512);
    whole = true;
    block(false, 0.0);
    for (int n = 0; n < 400; ++n)
        block(true, n * 0.0512);
    check(whole, "Starting again starts without a cycle");
}

// A block longer than a sixteenth does not tell where in it the host turned back. The next turns do.
void testCycleIsFoundWithLargeBlocks()
{
    struct Cycle { double from, to; };
    for (const double bpm : { 97.3, 120.0, 168.0 })
        for (const int blockSize : { 8192, 16384 })
            for (const Cycle cycle : { Cycle{ 0.0, 16.0 }, Cycle{ 2.25, 8.5 }, Cycle{ 7.75, 11.75 }, Cycle{ 5.5, 9.0 } })
            {
                const double sample = bpm / (60.0 * Host::kRate), length = cycle.to - cycle.from;
                CycleTracker tracker;
                int turns = 0, wrong = 0, wrongLately = 0;
                for (double passed = 0.0; turns < 60; passed += blockSize * sample)
                {
                    const double position = cycle.from + passed - std::floor(passed / length + 1.0e-9) * length;
                    tracker.beginBlock(true, std::round(position * 960.0) / 960.0, blockSize, sample);
                    const double turn    = (cycle.to - position) / sample; // samples to the end of the cycle
                    const bool   crosses = turn < blockSize - 100.0;
                    if (!crosses && turn < blockSize + 100.0)
                        continue; // too close to call with positions rounded like that
                    const int  frames = tracker.slice(0, blockSize).frames;
                    const bool right  = crosses ? std::abs(frames - turn) < 100.0 : frames == blockSize;
                    turns       += crosses ? 1 : 0;
                    wrong       += right ? 0 : 1;
                    wrongLately += right || turns < 40 ? 0 : 1;
                }
                check(wrong <= 8 && wrongLately == 0, "The cycle from " + std::to_string(cycle.from) + " to " + std::to_string(cycle.to) + " at "
                      + std::to_string(bpm) + " BPM is found with blocks of " + std::to_string(blockSize) + ": " + std::to_string(wrong) + " and "
                      + std::to_string(wrongLately) + " wrong");
            }
}

void testNothingPlaysBeforeTheSong()
{
    for (const bool session : { true, false })
        for (const int blockSize : { 64, 480, 512, 1024 })
            for (const double lead : { 4.0, 0.01, 3.0 }) // a count-in; plug-ins started just ahead of a bounce
            {
                const std::string where = " (session " + std::to_string(session) + ", blocks of " + std::to_string(blockSize)
                                        + ", " + std::to_string(lead) + " beats ahead)";
                auto straight = std::make_unique<DrummerEngine>();
                auto counted  = std::make_unique<DrummerEngine>();
                for (auto* engine : { straight.get(), counted.get() })
                    engine->setParameter(PARAM_SESSION_MODE, session ? 1.0f : 0.0f);
                Host         host(*counted, 120.0, blockSize);
                const auto   played   = host.play(-lead, 8.0);
                const auto   expected = Host(*straight, 120.0, blockSize).play(0.0, 8.0);
                const double sample   = host.sampleBeats();
                check(std::none_of(played.begin(), played.end(), [&](const PlayedHit& hit) { return hit.beat < -1.01 * sample; }),
                      "Nothing plays before bar 1" + where);
                check(!expected.empty() && expected.front().beat < 0.05 && sameHits(played, expected, 1.01 * sample),
                      "The song starts the same after a count-in" + where);
            }
}

void testPositionStandsStill()
{
    auto engine = std::make_unique<DrummerEngine>();
    Host host(*engine, 120.0, 512);
    size_t hits = 0;
    for (int n = 0; n < 200; ++n)
        hits += host.block(true, 0.0).size();
    check(hits <= 3, "A host that keeps reporting the same position does not repeat the beat: " + std::to_string(hits));

    // The same position for every part of a block that the host split.
    auto whole = std::make_unique<DrummerEngine>();
    auto split = std::make_unique<DrummerEngine>();
    const auto expected = Host(*whole, 120.0, 512).play(0.0, 8.0);
    Host parts(*split, 120.0, 256);
    size_t played = 0;
    for (double beat = 0.0; beat < 8.0; beat += 2.0 * parts.blockBeats())
        for (int part = 0; part < 2; ++part)
            for (const auto& hit : parts.block(true, beat))
                played += hit.beat < 7.99 ? 1 : 0;
    check(played == expected.size(), "Split blocks play every hit once: " + std::to_string(played) + " of " + std::to_string(expected.size()));
}

void testStoppedPlayheadChoosesTheBar()
{
    auto engine = std::make_unique<DrummerEngine>();
    Host host(*engine);
    const auto shows = [&](int bar) {
        return engine->getTelemetry().currentBar == bar && engine->getDisplayBarSnapshot().barIndex == bar;
    };
    host.play(0.0, 34.0);
    host.block(false, 34.0);
    check(shows(8), "Stopping keeps the bar");
    host.block(false, 0.0);
    check(shows(0), "Back to the start shows bar 1");
    host.block(false, 37.5);
    host.block(false, 37.5);
    check(shows(9) && std::abs(engine->getTelemetry().beatInBar - 1.5) < 1e-6, "The bar under the playhead shows while stopped");
    host.block(false, -3.0);
    check(shows(0), "A playhead before bar 1 shows bar 1");

    engine->setParameter(PARAM_INTERNAL_PLAY, 1.0f);
    for (int n = 0; n * host.blockBeats() < 9.0; ++n)
        host.block(false, -3.0);
    check(shows(2), "The preview runs from bar 1");
    engine->setParameter(PARAM_INTERNAL_PLAY, 0.0f);
    host.block(false, -3.0);
    check(shows(2), "Stopping the preview keeps its bar");
    host.block(false, 16.0);
    check(shows(4), "The playhead takes over again");

    // LiveLoop freezes the bars that played, wherever the playhead went after them.
    std::vector<uint8_t> loops[2];
    for (const bool moved : { false, true })
    {
        auto looping = std::make_unique<DrummerEngine>();
        Host player(*looping);
        player.play(0.0, 34.0);
        player.block(false, 34.0);
        for (const double beat : { 0.0, 80.0, 44.0 })
            player.block(false, moved ? beat : 34.0);
        looping->setParameter(PARAM_LIVELOOP_ENABLED, 1.0f);
        player.block(false, 34.0);
        loops[moved ? 1 : 0] = looping->exportLiveLoopMidi();
    }
    check(notesOf(loops[0]).size() > 20 && loops[0] == loops[1], "Moving the playhead leaves the captured loop alone");
}

// Follows the notes of one drum the way a host records them.
struct NoteWatch
{
    explicit NoteWatch(DrumPiece p) : note(pieceToMidiNote(p)) {}

    void read(const Host& host, double position)
    {
        for (const auto& ev : host.midi)
        {
            if (ev.data[1] != note)
                continue;
            const double beat = position + ev.sampleOffset * host.sampleBeats();
            clean = clean && ev.isNoteOn() != sounding;
            sounding = ev.isNoteOn();
            (sounding ? on : off).push_back(beat);
        }
    }

    uint8_t             note;
    bool                sounding = false;
    bool                clean    = true; // every note ends before the next one starts
    std::vector<double> on, off;
};

void testSwirlNotesFollowTheSong()
{
    for (const int blockSize : { 64, 480, 1024 })
    {
        auto engine = std::make_unique<DrummerEngine>();
        engine->setParameter(PARAM_STYLE, static_cast<float>(kStyles.findById("brush_ballad")));
        engine->setParameter(PARAM_FILL_AMOUNT, 0.0f);
        Host      host(*engine, 60.0, blockSize);
        NoteWatch swirl(DrumPiece::BrushSwirl);
        double    position = 0.0;
        const auto run = [&](double from, double to, auto tempoAt) {
            for (position = from; position < to; position += host.blockBeats())
            {
                host.bpm = tempoAt(position);
                host.block(true, position);
                swirl.read(host, position);
            }
        };
        const auto where = " (blocks of " + std::to_string(blockSize) + ")";

        // The tempo more than doubles on the way.
        run(0.0, 31.9, [](double beat) { return 60.0 + 2.5 * beat; });
        bool onTime = swirl.on.size() == 8 && swirl.off.size() == 7;
        for (size_t i = 0; onTime && i < swirl.off.size(); ++i)
            onTime = std::abs(swirl.on[i] - 4.0 * static_cast<double>(i)) < 2.0 * host.sampleBeats()
                  && std::abs(swirl.off[i] - (4.0 * static_cast<double>(i) + 4.0 - kNoteGapBeats)) < 2.0 * host.sampleBeats();
        check(onTime && swirl.clean, "Swirls run from bar line to bar line through a changing tempo" + where);

        // Back into the middle of a bar: the old note ends, the swirl that is under way is heard.
        const size_t before = swirl.on.size();
        run(6.0, 9.0, [](double) { return 90.0; });
        check(swirl.clean && swirl.on.size() == before + 2 && std::abs(swirl.on[before] - 6.0) < 2.0 * host.sampleBeats()
                  && std::abs(swirl.on[before + 1] - 8.0) < 2.0 * host.sampleBeats(), "A jump picks up the swirl where it is" + where);

        host.block(false, position);
        swirl.read(host, position);
        check(swirl.clean && !swirl.sounding && swirl.on.size() == swirl.off.size(), "Stopping ends the swirl" + where);
    }
}

// Sweeps can overlap on the drum. As MIDI they share a pitch, so each has to end before the next begins.
void testSweepsAreSeparateNotes()
{
    ComposedBar bar{};
    bar.clear();
    for (const double beat : { 0.0, 0.5, 0.5, 1.0 })
    {
        DrumEvent sweep{};
        sweep.piece        = DrumPiece::BrushSweep;
        sweep.beatPosition = sweep.playedBeat = beat;
        sweep.velocity     = 0.5f;
        sweep.lengthBeats  = 0.65f;
        bar.add(sweep);
    }
    const auto smf = MidiFileWriter::buildSmfFromBars({ bar }, 120.0);
    std::vector<PatternMidiEvent> events;
    double end = 0.0;
    check(MidiFileReader::parseBytes(smf.data(), smf.size(), events, end), "Sweeps export");
    std::vector<double> off; // in beats
    for (const auto& ev : events)
        if (ev.isNoteOff())
            off.push_back(2.0 * ev.timeSeconds);
    const double expected[] = { 0.5, 1.0, 1.0, 1.63 };
    check(off.size() == 4 && std::equal(off.begin(), off.end(), expected, [](double a, double b) { return std::abs(a - b) < 0.005; }),
          "A sweep in a file ends where the next one begins, and the last one in its own time");

    int sweeps = 0;
    for (const char* style : { "brush_ballad", "brush_train" })
        for (const int timekeeper : { 1, 4 })
            for (const int blockSize : { 64, 1024, 8192 })
            {
                auto engine = std::make_unique<DrummerEngine>();
                engine->setParameter(PARAM_STYLE, static_cast<float>(kStyles.findById(style)));
                engine->setParameter(PARAM_TIMEKEEPER, static_cast<float>(timekeeper));
                engine->setParameter(PARAM_COMPLEXITY, 0.9f);
                for (const int step : { 4, 5, 6, 7 }) // half a beat long each
                {
                    EngineCommand cmd{};
                    cmd.kind            = EngineCommandKind::UpsertLimbEdit;
                    cmd.limbEdit.step   = static_cast<uint8_t>(step);
                    cmd.limbEdit.limb   = Limb::LeftHand;
                    cmd.limbEdit.piece  = DrumPiece::BrushSweep;
                    cmd.limbEdit.addHit = true;
                    engine->postCommand(cmd);
                }
                Host host(*engine, 180.0, blockSize);
                std::array<int, 128> sounding{};
                bool clean = true;
                for (double position = 0.0; position < 64.0; position += host.blockBeats())
                {
                    host.block(true, position);
                    for (size_t i = 0; i < host.midi.size(); ++i)
                    {
                        const auto& ev = host.midi[i];
                        int& on = sounding[ev.data[1]];
                        on += ev.isNoteOn() ? 1 : -1;
                        clean  = clean && (on == 0 || on == 1);
                        sweeps += ev.isNoteOn() && ev.data[1] == pieceToMidiNote(DrumPiece::BrushSweep) ? 1 : 0;
                    }
                }
                host.block(false, 64.0);
                for (size_t i = 0; i < host.midi.size(); ++i)
                    sounding[host.midi[i].data[1]] += host.midi[i].isNoteOn() ? 1 : -1;
                check(clean && std::count(sounding.begin(), sounding.end(), 0) == 128, std::string("Every note ends before the same drum sounds again: ") + style
                      + ", timekeeper " + std::to_string(timekeeper) + ", blocks of " + std::to_string(blockSize));
            }
    check(sweeps > 12 * 16 * 3, "Sweeps are played: " + std::to_string(sweeps));
}

double loudness(const Host& host)
{
    double sum = 0.0;
    for (const float x : host.left[BUS_MAIN])
        sum += static_cast<double>(x) * static_cast<double>(x);
    return std::sqrt(sum / static_cast<double>(host.left[BUS_MAIN].size()));
}

void testHeldSwirlNote()
{
    auto engine = std::make_unique<DrummerEngine>();
    Host host(*engine);
    const auto run = [&](int blocks) {
        double last = 0.0;
        for (int n = 0; n < blocks; ++n)
        {
            host.block(false, 0.0);
            last = loudness(host);
        }
        return last;
    };
    const uint8_t note = pieceToMidiNote(DrumPiece::BrushSwirl);
    check(run(10) < 1e-6, "Nothing sounds before a note comes in");
    engine->handleIncomingMidiNote(note, 100, 0);
    const double held = run(40), later = run(400);
    check(held > 1e-4 && later > 0.4 * held && later < 2.5 * held, "A held swirl goes on at the same level");
    engine->handleIncomingMidiNote(note, 0, 0);
    check(run(200) < 0.01 * held, "Letting go ends it");

    // Let go and struck again within one block.
    constexpr int kLarge = 8192;
    auto twice = std::make_unique<DrummerEngine>();
    Host large(*twice, 120.0, kLarge);
    const auto level = [&](int from, int to) {
        double sum = 0.0;
        for (int n = from; n < to; ++n)
            sum += static_cast<double>(large.left[BUS_MAIN][static_cast<size_t>(n)]) * static_cast<double>(large.left[BUS_MAIN][static_cast<size_t>(n)]);
        return std::sqrt(sum / (to - from));
    };
    twice->handleIncomingMidiNote(note, 100, 0);
    for (int n = 0; n < 6; ++n)
        large.block(false, 0.0);
    twice->handleIncomingMidiNote(note, 0, 1000);
    twice->handleIncomingMidiNote(note, 100, 7000);
    large.block(false, 0.0);
    check(level(0, 1000) > 1e-4 && level(6000, 7000) < 0.2 * level(0, 1000), "There is a gap between two swirls in one block");
    large.block(false, 0.0);
    large.block(false, 0.0);
    check(level(0, kLarge) > 1e-4, "... and the second one goes on");
}

// A step silenced in the Bar Editor takes the stirring brush off the head, in the part and in a loop.
void testSilencedStepsLiftTheBrush()
{
    auto engine = std::make_unique<DrummerEngine>();
    engine->setParameter(PARAM_STYLE, static_cast<float>(kStyles.findById("brush_ballad")));
    engine->setParameter(PARAM_FILL_AMOUNT, 0.0f);
    Host host(*engine, 100.0);
    host.play(0.0, 8.0);

    const auto stirred = [&] { // which twelfths of the bar on display have a swirl in their middle
        const auto bar = engine->getDisplayBarSnapshot();
        Steps steps;
        for (int i = 0; i < bar.count; ++i)
        {
            const auto& ev = bar.events[static_cast<size_t>(i)];
            for (int st = 0; st < 12 && ev.piece == DrumPiece::BrushSwirl; ++st)
                if (const double middle = (st + 0.5) / 3.0; middle > ev.playedBeat && middle < ev.playedBeat + ev.lengthBeats)
                    steps.insert(st);
        }
        return steps;
    };
    Steps all;
    for (int st = 0; st < 12; ++st)
        all.insert(st);
    check(stirred() == all, "The brush stirs all the time");

    const auto bar  = engine->getDisplayBarSnapshot();
    const auto swirl = std::find_if(bar.events.begin(), bar.events.begin() + bar.count,
                                    [](const DrumEvent& ev) { return ev.piece == DrumPiece::BrushSwirl; });
    const auto silence = [&](int step) {
        EngineCommand cmd{};
        cmd.kind = EngineCommandKind::UpsertLimbEdit;
        cmd.limbEdit.step           = static_cast<uint8_t>(step);
        cmd.limbEdit.limb           = swirl->limb;
        cmd.limbEdit.muteProcedural = true;
        cmd.limbEdit.active         = true;
        engine->postCommand(cmd);
    };
    Steps left = all;
    for (const int step : { 4, 5, 9 })
    {
        silence(step);
        left.erase(step);
    }
    host.play(8.0, 16.0);
    check(stirred() == left, "Silenced steps have no swirl, the others keep it");

    EngineCommand capture{};
    capture.kind = EngineCommandKind::CaptureLiveLoop;
    engine->postCommand(capture);
    host.play(16.0, 20.0);
    check(stirred() == left, "A loop keeps the gaps");
    silence(0);
    left.erase(0);
    host.play(20.0, 24.0);
    check(stirred() == left, "And takes more of them");
}

void testWhoPlaysWithBrushes()
{
    const auto stirs = [](std::initializer_list<std::pair<uint32_t, float>> settings) {
        auto engine = std::make_unique<DrummerEngine>();
        for (const auto& [param, value] : settings)
            engine->setParameter(param, value);
        const auto notes = notesOf(engine->exportRegionMidi(0));
        const bool swirls = std::any_of(notes.begin(), notes.end(), [](const PatternMidiEvent& e) { return e.note == pieceToMidiNote(DrumPiece::BrushSwirl); });
        const auto plan = engine->getSessionRegionPlan(0);
        check(plan.brushes == (swirls || engine->getParameter(PARAM_SWIRL) <= 0.0f), "The editor knows what is in the drummer's hands");
        return swirls;
    };
    const auto ballad = static_cast<float>(kStyles.findById("brush_ballad"));
    const auto robin  = static_cast<float>(kDrummers.findById("robin"));
    float brushKit = 0.0f;
    check(paramValueFromName(PARAM_KIT, "Soft Brushes", brushKit), "There is a brush kit to choose");
    check(!stirs({}), "Rock is played with sticks");
    check(stirs({ { PARAM_BRUSHES, 2.0f } }), "Any style can be played with brushes");
    check(stirs({ { PARAM_STYLE, ballad } }) && stirs({ { PARAM_DRUMMER, robin } }) && stirs({ { PARAM_KIT, brushKit } }),
          "A brush style, a brush player or a brush kit brings them along");
    check(!stirs({ { PARAM_STYLE, ballad }, { PARAM_DRUMMER, robin }, { PARAM_KIT, brushKit }, { PARAM_BRUSHES, 1.0f } }),
          "Unless sticks are asked for");
    check(!stirs({ { PARAM_STYLE, ballad }, { PARAM_SWIRL, 0.0f } }), "Or no swirl");
}

void testSwirlLengthsAreKept()
{
    auto engine = std::make_unique<DrummerEngine>();
    engine->setParameter(PARAM_STYLE, static_cast<float>(kStyles.findById("brush_ballad")));
    engine->setParameter(PARAM_FILL_AMOUNT, 0.0f);

    // Beats between the first note-on and note-off of a drum in a MIDI file. The first two swirls,
    // a bar apart, tell how long a beat is.
    const auto lengthOf = [](const std::vector<uint8_t>& smf, DrumPiece piece) {
        std::vector<PatternMidiEvent> events;
        double end = 0.0;
        check(MidiFileReader::parseBytes(smf.data(), smf.size(), events, end), "Export is a readable MIDI file");
        const auto timesOf = [&](DrumPiece p, bool on) {
            std::vector<double> times;
            for (const auto& e : events)
                if (e.note == pieceToMidiNote(p) && e.isNoteOn() == on)
                    times.push_back(e.timeSeconds);
            return times;
        };
        const auto bars = timesOf(DrumPiece::BrushSwirl, true), from = timesOf(piece, true), to = timesOf(piece, false);
        return bars.size() < 2 || from.empty() || to.empty() ? -1.0 : 4.0 * (to[0] - from[0]) / (bars[1] - bars[0]);
    };
    check(std::abs(lengthOf(engine->exportRegionMidi(0), DrumPiece::BrushSwirl) - (4.0 - kNoteGapBeats)) < 0.01,
          "An exported swirl is as long as it sounds");
    check(lengthOf(engine->exportRegionMidi(0), DrumPiece::Snare) < 0.3, "A tap is short");

    // A captured loop keeps them through a saved project.
    Host host(*engine, 100.0);
    host.play(0.0, 12.0);
    EngineCommand capture{};
    capture.kind = EngineCommandKind::CaptureLiveLoop;
    engine->postCommand(capture);
    host.play(12.0, 16.0);
    const auto loop = engine->exportLiveLoopMidi();
    check(std::abs(lengthOf(loop, DrumPiece::BrushSwirl) - (4.0 - kNoteGapBeats)) < 0.01, "A captured swirl keeps its length");
    auto restored = std::make_unique<DrummerEngine>();
    restored->setParameter(PARAM_LIVELOOP_ENABLED, 1.0f); // the host restores this
    check(restored->applyWorkstationStateJson(engine->serializeWorkstationStateJson()), "A project with a captured swirl loads");
    Host(*restored, 100.0).block(false, 0.0); // the file names the tempo it was made at
    check(restored->exportLiveLoopMidi() == loop, "A captured swirl survives a saved project");
}

void testStateRoundTrip()
{
    auto engine = std::make_unique<DrummerEngine>();
    engine->setParameter(PARAM_MANUAL_PATTERN, 1.0f);
    engine->setParameter(PARAM_FILL_LOCK, 1.0f);
    for (int i = 0; i < 3; ++i)
        press(*engine, PARAM_REGENERATE);
    engine->setManualBars(4);
    for (const int slot : { 0, 6, 33, 63 })
        engine->setManualStep(false, slot, true);
    engine->setManualStep(true, 60, true);
    engine->setManualStep(true, 61, true);
    engine->setManualStep(true, 61, false);
    engine->setManualStep(true, 64, true); // out of range
    const auto json = engine->serializeWorkstationStateJson();

    auto restored = std::make_unique<DrummerEngine>();
    for (uint32_t p = 0; p < PARAM_COUNT; ++p) // the host restores these
        if (kParamSpecs[p].kind != ParamKind::Trigger)
            restored->setParameter(p, engine->getParameter(p));
    check(restored->applyWorkstationStateJson(json), "State with a session loads");
    const auto manual = restored->manualPattern();
    check(manual.bars == 4 && manual.kick == ((uint64_t{ 1 } << 0) | (uint64_t{ 1 } << 6) | (uint64_t{ 1 } << 33) | (uint64_t{ 1 } << 63))
              && manual.snare == (uint64_t{ 1 } << 60), "Manual steps survive a reload");
    check(fillSeeds(*restored) == fillSeeds(*engine) && restored->exportRegionMidi(0) == engine->exportRegionMidi(0),
          "A reloaded project plays the same take");

    auto incomplete  = json;
    const auto begin = incomplete.find(",\"session\":{");
    const auto end   = incomplete.find('}', begin);
    check(begin != std::string::npos && end != std::string::npos, "State has a session object");
    incomplete.replace(begin, end - begin + 1, ",\"session\":7");
    check(!restored->applyWorkstationStateJson(incomplete) && restored->manualPattern().bars == 4, "State with a damaged session is refused");

    auto broken = json;
    const auto mask = broken.find("\"manual_kick\":\"") + 15;
    broken[mask] = 'z';
    check(!restored->applyWorkstationStateJson(broken), "A damaged step mask is refused");
}

// What 0.2.0 saved has to mean the same today: hosts know parameters by index and symbol, and projects keep
// the entries of menus and the targets of controllers as numbers.
void testReleasedNumbersStay()
{
    static constexpr const char* kSymbols[] = {
        "style", "drummer", "kit", "section", "complexity", "loudness", "energy", "groove", "push_pull", "swing",
        "accent_amount", "fill_mode", "fill_intensity", "fill_length", "kick_enabled", "snare_enabled", "hihat_enabled",
        "toms_enabled", "cymbals_enabled", "follow_enabled", "follow_amount", "follow_sensitivity", "arranger_enabled",
        "liveloop_enabled", "dynamic_scaling", "accumulation", "main_gain_db", "delay_mix", "fill_trigger", "internal_play"
    };
    for (uint32_t i = 0; i < std::size(kSymbols); ++i)
        check(std::string(kParamSpecs[i].symbol) == kSymbols[i], std::string("Released parameters keep their places: ") + kSymbols[i]);

    const int beats[] = { 1, 2, 4, 8 };
    for (int i = 0; i < 4; ++i)
    {
        check(fillLengthIndexToBeats(i) == beats[i], "Fill lengths keep their numbers");
        check(stockKit(i).builtInTone == i, "Kits take the numbers of the tones they stand for");
    }
    check(fillLengthIndexToBeats(static_cast<int>(kParamSpecs[PARAM_FILL_LENGTH].def)) == 0, "Fills have no set length unless one is chosen");
    check(std::set<int>(kStockKitsInOrder.begin(), kStockKitsInOrder.end()).size() == static_cast<size_t>(kNumKits), "Every kit is listed");

    check(static_cast<int>(MidiControlTarget::FillComplexity) == 11 && static_cast<int>(MidiControlTarget::TriggerFill) == 13
              && static_cast<int>(MidiControlTarget::LiveLoopToggle) == 14 && static_cast<int>(MidiControlTarget::FollowAmount) == 16
              && static_cast<int>(MidiControlTarget::MixerDelayFeedback) == 26
              && std::string(kMidiTargetNames[13]) == "Trigger Fill" && std::string(kMidiTargetNames[26]) == "Mix: Delay Feedback"
              && std::string(kMidiTargetNames[static_cast<int>(MidiControlTarget::Regenerate)]) == "Regenerate", "Controller targets keep their numbers");
}

void testProjectsOfOtherVersions()
{
    auto engine = std::make_unique<DrummerEngine>();
    Host host(*engine);
    engine->setManualStep(false, 3, true);
    press(*engine, PARAM_REGENERATE);
    engine->midiMap().assign(20, MidiControlTarget::Regenerate);
    engine->midiMap().assign(21, MidiControlTarget::TriggerFill);
    for (const int length : { 0, 4 })
    {
        EngineCommand part{};
        part.kind = EngineCommandKind::AddArrangerPart;
        part.songPart.transitionFill      = true;
        part.songPart.transitionFillBeats = length;
        engine->postCommand(part);
    }
    host.block(false, 0.0);
    const auto json = engine->serializeWorkstationStateJson();
    const auto partsOf = [](const DrummerEngine& e) {
        std::vector<int> lengths;
        const auto arranger = e.getArrangerSnapshot();
        for (int i = std::max(0, arranger.partCount() - 2); i < arranger.partCount(); ++i)
            lengths.push_back(arranger.part(i).transitionFillBeats);
        return lengths;
    };

    // 0.2.0 refuses a whole project for one number it does not know.
    JsonValue root;
    check(MiniJsonParser::parse(json, root), "State is JSON");
    for (const auto& cc : root.get("midi_map").asArray())
        check(cc.get("t").asInt(99) < 27, "0.2.0 knows the targets it is told of");
    for (const auto& part : root.get("arranger").get("parts").asArray())
        check(part.get("tfb").asInt(0) >= 1, "0.2.0 is given a length for every fill");

    auto restored = std::make_unique<DrummerEngine>();
    check(restored->applyWorkstationStateJson(json) && restored->serializeWorkstationStateJson() == json, "This version has it all");
    check(partsOf(*restored) == std::vector<int>{ 0, 4 } && restored->midiMap().targetForCc(20) == MidiControlTarget::Regenerate, "... automatic lengths and new targets included");

    // The same project as 0.2.0 would have saved it.
    auto old = json;
    const auto cut = [&](const std::string& from, char to) {
        const auto begin = old.find(from);
        check(begin != std::string::npos, "State has " + from);
        if (begin != std::string::npos)
            old.erase(begin, old.find(to, begin) - begin + 1);
    };
    cut(",\"session\":{", '}');
    cut(",\"midi_map_more\":[", ']');
    cut(",\"tfa\":tru", 'e');
    auto opened = std::make_unique<DrummerEngine>();
    opened->setManualStep(true, 7, true);
    check(opened->applyWorkstationStateJson(old), "A project of 0.2.0 opens");
    const auto manual = opened->manualPattern();
    check(partsOf(*opened) == std::vector<int>{ 1, 4 } && opened->midiMap().targetForCc(21) == MidiControlTarget::TriggerFill
              && manual.kick == 0u && manual.snare == 0u && fillSeeds(*opened) == fillSeeds(*std::make_unique<DrummerEngine>()),
          "... with its arrangement and controllers, and the first take of the session player");
}

void testHumanizeIsAParameter()
{
    const auto& spec = kParamSpecs[PARAM_HUMANIZE];
    check(spec.kind == ParamKind::Float && spec.min == 0.0f && spec.max == 1.0f && spec.def == 0.5f && std::string(spec.symbol) == "humanize",
          "Hosts see Humanize as a number from 0 to 1");

    // How far the hats on the beat stray from where they are on average.
    const auto strays = [](const DrummerEngine& engine) {
        std::vector<double> offset;
        for (const auto& bar : engine.composeRegion(engine.getSessionRegionPlan(0)))
            for (int i = 0; i < bar.count; ++i)
                if (const auto& ev = bar.events[static_cast<size_t>(i)]; ev.stepIndex % 4 == 0 && !ev.muted && pieceToFamily(ev.piece) == DrumFamily::HiHat)
                    offset.push_back(ev.timingOffsetMs);
        double mean = 0.0, spread = 0.0;
        for (const double o : offset) mean += o / static_cast<double>(offset.size());
        for (const double o : offset) spread += std::abs(o - mean) / static_cast<double>(offset.size());
        return offset.size() > 8 ? spread : -1.0;
    };
    auto engine = std::make_unique<DrummerEngine>();
    engine->prepare(48000.0, 512);
    engine->setParameter(PARAM_FILL_AMOUNT, 0.0f);
    engine->setParameter(PARAM_TIMEKEEPER, static_cast<float>(TimekeeperFocus::HiHat));
    engine->setParameter(PARAM_HUMANIZE, 0.0f);
    const double machine = strays(*engine);
    engine->setParameter(PARAM_HUMANIZE, 0.5f);
    const double usual = strays(*engine);
    engine->setParameter(PARAM_HUMANIZE, 1.0f);
    const double loose = strays(*engine);
    // Less than twice as loose at the top: past 14 ms the drift is held back.
    check(machine >= 0.0 && machine < 1.0e-3 && usual > 1.0 && loose > usual + 1.0, "It sets how loosely the drummer keeps time");

    // A project from before it was a parameter has it in its state only.
    engine->setParameter(PARAM_HUMANIZE, 0.8f);
    const auto json = engine->serializeWorkstationStateJson();
    auto old = std::make_unique<DrummerEngine>();
    check(old->applyWorkstationStateJson(json) && std::abs(old->getParameter(PARAM_HUMANIZE) - 0.8f) < 1.0e-5f, "An older project keeps its Humanize");
    // Hosts restore the state first, then the parameters: both say the same.
    old->setParameter(PARAM_HUMANIZE, engine->getParameter(PARAM_HUMANIZE));
    check(old->serializeWorkstationStateJson() == json, "And saves it as it was");
}

void testPackChoicesSurviveReopening()
{
    constexpr float kStyleBelow = 3.0f, kDrummerBelow = 2.0f; // the built-in ones under the pack's
    constexpr int   kPackStyle = 5, kPackDrummer = 4;         // any others in the catalogs do

    const auto play = [](DrummerEngine& engine) {
        std::array<std::array<float, 64>, kNumMixerBuses> l{}, r{};
        float* outL[kNumMixerBuses];
        float* outR[kNumMixerBuses];
        for (size_t b = 0; b < l.size(); ++b)
        {
            outL[b] = l[b].data();
            outR[b] = r[b].data();
        }
        MidiEventBuffer midi;
        engine.processBlock(nullptr, nullptr, outL, outR, 64, midi, false, 120.0, 0.0);
    };
    const auto choose = [&](DrummerEngine& engine, EngineCommandKind kind, int index) {
        EngineCommand command{};
        command.kind = kind;
        command.a    = index;
        engine.postCommand(command);
        play(engine);
    };
    const auto plays = [](const DrummerEngine& engine, int style, int drummer) {
        return engine.getTelemetry().styleIndex == style && engine.getTelemetry().drummerIndex == drummer;
    };
    // Audio Units, VST3 and CLAP: the state, then every parameter. LV2: the state, then the ones that moved.
    const auto reopen = [](DrummerEngine& engine, const std::string& state, const DrummerEngine& saved, bool all) {
        const bool ok = engine.applyWorkstationStateJson(state);
        for (uint32_t i = 0; i < PARAM_COUNT; ++i)
            if (all || saved.getParameter(i) != kParamSpecs[i].def)
                engine.setParameter(i, saved.getParameter(i));
        return ok;
    };
    // Projects from before the parameters' values were noted beside the pack's choice.
    const auto olderState = [](std::string state) {
        for (const std::string key : { ",\"style_param\":", ",\"drummer_param\":" })
            if (const size_t at = state.find(key); at != std::string::npos)
                state.erase(at, state.find_first_of(",}", at + 1) - at);
        return state;
    };

    for (const bool atDefaults : { false, true })
    {
        const float style = atDefaults ? 0.0f : kStyleBelow, drummer = atDefaults ? 0.0f : kDrummerBelow;
        auto saved = std::make_unique<DrummerEngine>();
        saved->prepare(48000.0, 512);
        saved->setParameter(PARAM_STYLE, style);
        saved->setParameter(PARAM_DRUMMER, drummer);
        choose(*saved, EngineCommandKind::SetExpansionStyleIndex, kPackStyle);
        choose(*saved, EngineCommandKind::SetExpansionDrummerIndex, kPackDrummer);
        check(plays(*saved, kPackStyle, kPackDrummer), "A pack's style and drummer play");
        const auto state = saved->serializeWorkstationStateJson();
        check(olderState(state).size() < state.size(), "The state notes what lies under them");

        for (const bool older : { false, true })
            for (const bool all : { true, false })
            {
                const std::string how = std::string(older ? " (older project, " : " (") + (all ? "all parameters" : "moved parameters")
                                        + (atDefaults ? ", at their defaults)" : ")");
                auto engine = std::make_unique<DrummerEngine>();
                engine->prepare(48000.0, 512);
                check(reopen(*engine, older ? olderState(state) : state, *saved, all) && plays(*engine, kPackStyle, kPackDrummer),
                      "They are still chosen after reopening" + how);
                check(engine->getParameter(PARAM_STYLE) == style && engine->getParameter(PARAM_DRUMMER) == drummer,
                      "With the same parameters under them" + how);
                check(engine->serializeWorkstationStateJson() == state, "Saving again keeps them" + how);

                play(*engine);
                if (all) // and otherwise the very next value has to count
                {
                    engine->setParameter(PARAM_STYLE, style);
                    engine->setParameter(PARAM_DRUMMER, drummer);
                }
                check(plays(*engine, kPackStyle, kPackDrummer), "A host repeating a value chooses nothing" + how);
                engine->setParameter(PARAM_STYLE, 7.0f);
                check(plays(*engine, 7, kPackDrummer), "A new Style replaces the pack's, not the drummer" + how);
                engine->setParameter(PARAM_DRUMMER, 6.0f);
                check(plays(*engine, 7, 6), "A new Drummer replaces the pack's" + how);
            }

        // Opened over a project that has other choices from the pack, or none after it.
        auto engine = std::make_unique<DrummerEngine>();
        engine->prepare(48000.0, 512);
        engine->setParameter(PARAM_STYLE, 9.0f);
        choose(*engine, EngineCommandKind::SetExpansionStyleIndex, 11);
        check(reopen(*engine, state, *saved, true) && plays(*engine, kPackStyle, kPackDrummer), "A project opens over another");
        const auto plain = std::make_unique<DrummerEngine>();
        check(reopen(*engine, plain->serializeWorkstationStateJson(), *plain, true) && plays(*engine, 0, 0),
              "A project without a pack's choices has none");
    }

    // On a controller, the value that lies underneath is a choice like any other.
    auto engine = std::make_unique<DrummerEngine>();
    engine->prepare(48000.0, 512);
    choose(*engine, EngineCommandKind::SetExpansionStyleIndex, kPackStyle);
    choose(*engine, EngineCommandKind::SetExpansionDrummerIndex, kPackDrummer);
    engine->handleIncomingMidiCc(70, 0); // Style by default
    check(plays(*engine, 0, kPackDrummer), "A controller picks the built-in Style again");
    engine->handleIncomingMidiCc(71, 0); // Drummer by default
    check(plays(*engine, 0, 0), "And the built-in Drummer");

    const auto state = engine->serializeWorkstationStateJson();
    std::string broken = state;
    broken.insert(broken.find(",\"layers\""), ",\"style_param\":99");
    check(!engine->applyWorkstationStateJson(broken) && engine->serializeWorkstationStateJson() == state, "A style that does not exist is refused");
}

void testParameterTable()
{
    for (uint32_t i = 0; i < PARAM_COUNT; ++i)
    {
        const auto& spec = kParamSpecs[i];
        const std::string name = spec.name;
        check(spec.index == i, name + " is at its own index");
        if (spec.kind == ParamKind::Enum)
            check(spec.choices != nullptr && static_cast<int>(spec.max) == spec.choiceCount - 1, name + " has a name for every choice");
        check(normalizeParamValue(i, spec.def) == spec.def, name + " has a valid default");

        check((paramValueName(i, spec.def) != nullptr) == (spec.kind != ParamKind::Float), name + " reads as a name unless it is a number");
        for (int choice = 0; spec.kind != ParamKind::Float && choice <= static_cast<int>(spec.max); ++choice)
        {
            float byName = -1.0f, byNumber = -1.0f;
            check(paramValueFromName(i, paramValueName(i, static_cast<float>(choice)), byName) && byName == static_cast<float>(choice)
                      && paramValueFromName(i, std::to_string(choice).c_str(), byNumber) && byNumber == static_cast<float>(choice),
                  name + " can be typed in as a name or a number");
        }
    }
    float value = -1.0f;
    check(paramValueFromName(PARAM_KICK_SNARE_PATTERN, "half-time", value) && value == 6.0f, "Names can be typed in any case");
    for (const char* wrong : { "", "Half", "Half-Time feel", "8", "-1", "1x", "99999999999999999999" })
        check(!paramValueFromName(PARAM_KICK_SNARE_PATTERN, wrong, value), std::string("Not a pattern: ") + wrong);
    check(!paramValueFromName(PARAM_COMPLEXITY, "1", value) && !paramValueFromName(PARAM_COUNT, "On", value)
              && !paramValueFromName(PARAM_STYLE, nullptr, value), "Only menus and switches have names");
    check(kNumKickSnarePatternNames == kNumKickSnarePatterns && kNumTimekeeperPatternNames == kNumTimekeeperPatterns
              && kNumTimekeeperNames == static_cast<int>(TimekeeperFocus::Count) && kNumSnareArticulationNames == static_cast<int>(SnareArticulation::Count)
              && kNumPercussionNames == static_cast<int>(PercussionPattern::Count) && kNumTempoFeelNames == static_cast<int>(TempoFeel::Count)
              && kNumSwingGridNames == static_cast<int>(SwingGrid::Count)
              && kNumFillEndNames == static_cast<int>(FillEndPreset::Count), "Choice names match the player's options");
}

// ---------------------------------------------------------------------------
// Recorded fills (core/RecordedFills.hpp)
// ---------------------------------------------------------------------------
std::string playedFill(float beats, float bpm, const char* notes)
{
    return "{ \"beats\": " + std::to_string(beats) + ", \"bpm\": " + std::to_string(bpm) + ", \"notes\": " + notes + " }";
}

// A pack on disk whose fills folder holds `pool.json`.
struct PoolPack
{
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "groovemind_test_recorded_pack";

    explicit PoolPack(const std::string& fills, const char* name = nullptr)
    {
        if (name != nullptr)
            dir = std::filesystem::temp_directory_path() / name;
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir / "styles");
        std::filesystem::create_directories(dir / "fills");
        write("fills/pool.json", "{ \"schema\": \"groovemind.fills/1\", \"fills\": [" + fills + "] }");
    }
    ~PoolPack() { std::filesystem::remove_all(dir); }

    void write(const std::string& name, const std::string& text) const { std::ofstream(dir / name) << text; }

    RecordedFillPool pool() const
    {
        RecordedFillPool out;
        out.load(dir / "fills" / "pool.json");
        return out;
    }
};

void testRecordedFillPools()
{
    const char* sixteenths = "[0, 38, 100, 0.25, 38, 50, 0.5, 38, 60, 0.75, 43, 127]";
    const char* triplets   = "[0, 38, 100, 0.34, 38, 50, 0.66, 45, 60]";
    const PoolPack pack(playedFill(1, 120, sixteenths)
        + "," + playedFill(1, 120, triplets)
        + "," + playedFill(2, 100, "[1, 36, 90, 1.01, 38, 90, 0, 44, 30]")
        + "," + playedFill(5, 120, sixteenths)          // longer than a bar
        + "," + playedFill(1, 0, sixteenths)
        + "," + playedFill(1, 120, "[1.5, 38, 100]")    // plays after its end
        + "," + playedFill(1, 120, "[0, 38, 0]")        // plays nothing
        + "," + playedFill(1, 120, "[]"));
    const RecordedFillPool pool = pack.pool();
    check(pool.fills.size() == 3 && pool.notes.size() == 10, "Fills that make no sense are left out, notes and all");
    if (pool.fills.size() != 3)
        return;

    const auto& calm = pool.fills[0];
    const auto& busy = pool.fills[2];
    check(calm.beats == 2.0f && calm.strokes == 1.0f && calm.busy == 0.0f, "Notes that sound together are one stroke");
    check(calm.triplets < 0.0f, "Nothing between the beats is neither straight nor in triplets");
    check(calm.hatFoot && !busy.hatFoot, "A fill knows whether it was recorded with the foot on the hi-hat");
    check(busy.strokes == 4.0f && busy.busy == 1.0f && busy.triplets == 0.0f && busy.loudest == 1.0f, "Sixteenths are straight and busiest here");
    check(pool.fills[1].triplets == 1.0f, "Triplets are told from sixteenths");
    check(pool.notes[calm.firstNote].piece == DrumPiece::HiHatPedal, "The notes of a fill are in playing order");

    // What a pack adds does not depend on which one was read first.
    const PoolPack other(playedFill(1, 90, "[0, 36, 100, 0.5, 38, 90]"));
    RecordedFillPool ab = pool, ba = other.pool();
    ab.add(other.pool());
    ba.add(pool);
    bool same = ab.fills.size() == 4 && ba.fills.size() == 4;
    for (size_t i = 0; same && i < ab.fills.size(); ++i)
    {
        same = ab.fills[i].beats == ba.fills[i].beats && ab.fills[i].bpm == ba.fills[i].bpm && ab.fills[i].busy == ba.fills[i].busy
            && ab.fills[i].noteCount == ba.fills[i].noteCount;
        for (uint32_t n = 0; same && n < ab.fills[i].noteCount; ++n)
        {
            const auto& a = ab.notes[ab.fills[i].firstNote + n];
            const auto& b = ba.notes[ba.fills[i].firstNote + n];
            same = a.beat == b.beat && a.piece == b.piece && a.velocity == b.velocity;
        }
    }
    check(same, "Pools add up to the same fills in any order");

    // ... even if two of them only differ in the middle.
    const PoolPack snare(playedFill(1, 120, "[0, 38, 100, 0.25, 38, 50, 0.5, 38, 60]"));
    const RecordedFillPool onSnare = snare.pool();
    const PoolPack tom(playedFill(1, 120, "[0, 38, 100, 0.25, 45, 50, 0.5, 38, 60]"));
    RecordedFillPool one = onSnare, two = tom.pool();
    one.add(tom.pool());
    two.add(onSnare);
    check(one.fills.size() == 2 && two.fills.size() == 2
              && one.notes[one.fills[0].firstNote + 1].piece == two.notes[two.fills[0].firstNote + 1].piece, "Fills that are nearly the same have their order, too");

    const RecordedFillPool early = PoolPack(playedFill(1, 120, "[-0.5, 36, 127, 0, 38, 100, 0.5, 38, 90]")).pool();
    check(early.fills.size() == 1 && early.notes.size() == 2 && early.notes[0].piece == DrumPiece::Snare && early.fills[0].loudest < 0.8f,
          "Nothing is played before a fill begins");

    // The audio thread looks through a pool, so there is an end to it.
    std::string many = playedFill(1, 120, "[0, 38, 100]"), endless = "[0, 38, 100";
    for (size_t i = 0; i < RecordedFillPool::kMaxFills; ++i)
        many += "," + playedFill(1, 120, "[0, 38, 100]");
    for (uint32_t i = 0; i < RecordedFill::kMaxNotes; ++i)
        endless += ", 0.5, 38, 90";
    RecordedFillPool full = PoolPack(many).pool();
    full.add(onSnare);
    check(full.fills.size() == RecordedFillPool::kMaxFills && full.notes.size() == full.fills.size(), "A pool takes so many fills and no more");
    check(PoolPack(playedFill(1, 120, (endless + "]").c_str())).pool().fills.empty(), "Nobody plays that many notes in a fill");

    for (const char* name : { "", ".hidden", "../pool.json", "/etc/passwd", "a\\b.json", "c:pool.json" })
        check(fillPoolPath(pack.dir, name).empty(), std::string("A pool is a file of the pack's fills folder: ") + name);
}

void testRecordedFillChoice()
{
    const char* two   = "[0, 38, 100, 0.5, 38, 90]";
    const char* four  = "[0, 38, 100, 0.25, 38, 90, 0.5, 38, 90, 0.75, 38, 90]";
    const char* three = "[0, 38, 100, 0.33, 38, 90, 0.67, 38, 90]";
    const RecordedFillPool pool = PoolPack(playedFill(1, 120, two) + "," + playedFill(1, 120, four) + "," + playedFill(1, 120, three)
        + "," + playedFill(3, 120, two) + "," + playedFill(1, 60, four)).pool();
    check(pool.fills.size() == 5, "All of the fills are read");

    // How often each is taken over many draws.
    auto often = [&](const RecordedFillRequest& request) {
        std::map<int, int> out;
        for (int i = 0; i < 1000; ++i)
            ++out[chooseRecordedFill(pool, request, static_cast<float>(i) / 1000.0f).fill];
        return out;
    };
    auto isFill = [&](int index, float beats, float bpm, uint32_t notes) {
        return index >= 0 && pool.fills[static_cast<size_t>(index)].beats == beats && pool.fills[static_cast<size_t>(index)].bpm == bpm
            && pool.fills[static_cast<size_t>(index)].noteCount == notes;
    };

    RecordedFillRequest request;
    request.busy = 0.25f;
    for (const auto& [index, count] : often(request))
        check(index >= 0 && pool.fills[static_cast<size_t>(index)].triplets != 1.0f && pool.fills[static_cast<size_t>(index)].beats == 1.0f,
              "Straight fills of about that length");
    request.triplets = true;
    request.busy     = 0.5f;
    for (const auto& [index, count] : often(request))
        check(isFill(index, 1.0f, 120.0f, 3), "Triplets where the bar is in triplets");

    request          = {};
    request.busy     = 1.0f;
    int busiest = 0, calmest = 0;
    for (const auto& [index, count] : often(request))
        (isFill(index, 1.0f, 120.0f, 4) ? busiest : calmest) += count;
    check(busiest > 4 * calmest, "The closer a fill is to what was asked for, the more likely");

    request.beats = 3.0f;
    request.busy  = 0.0f;
    check(isFill(chooseRecordedFill(pool, request, 0.5f).fill, 3.0f, 120.0f, 2), "A longer one where there is time");
    request.room  = 2.0f;
    check(chooseRecordedFill(pool, request, 0.5f).fill < 0, "Nothing is longer than the room there is");
    request = {};
    request.beats = 1.4f;
    request.busy  = 0.25f;
    check(chooseRecordedFill(pool, request, 0.5f).fill >= 0, "A little shorter will do");
    request.exact = true;
    check(chooseRecordedFill(pool, request, 0.5f).fill < 0, "... but not for a length chosen by hand");
    request = {};
    request.bpm = 300.0;
    check(chooseRecordedFill(pool, request, 0.5f).fill < 0, "Nobody plays a fill at more than twice its tempo");

    // A long fill can be joined where something is hit on a beat: here on its third beat, not the second.
    const RecordedFillPool late = PoolPack(playedFill(3, 120, "[0, 38, 100, 0.5, 38, 90, 1.5, 38, 90, 2.02, 45, 90, 2.5, 43, 90]")).pool();
    request = {};
    const auto joined = chooseRecordedFill(late, request, 0.5f);
    check(joined.fill == 0 && joined.beats == 1.0f, "The end of a longer fill will do as well");
    request.beats = 2.0f;
    request.exact = true;
    check(chooseRecordedFill(late, request, 0.5f).fill < 0, "... but nobody comes in where nothing is hit");
    request.beats = 3.0f;
    check(chooseRecordedFill(late, request, 0.5f).beats == 3.0f, "... and with the time for it, all of it is played");
}

// How a fill gets from a pack into a bar: a style of the pack's own, or built-in styles.
// What is known about a captured hit decides what the hands and feet do with it when it is played again.
void testCapturedFillsAreSaved()
{
    const PoolPack pack(playedFill(1, 120, "[0, 38, 127, 0.26, 38, 32, 0.5, 45, 100, 0.74, 43, 127]"));
    auto engine = std::make_unique<DrummerEngine>();
    check(engine->styles().addFills("rock", pack.pool()), "Rock takes the fill");
    engine->setParameter(PARAM_STYLE, static_cast<float>(kRock));
    engine->setParameter(PARAM_REGION_LENGTH, 0.0f);
    engine->setParameter(PARAM_FILL_LENGTH, 0.0f); // one beat
    engine->setParameter(PARAM_FILL_AMOUNT, 1.0f);
    Host host(*engine);
    host.play(0.0, 16.0);
    EngineCommand capture{};
    capture.kind = EngineCommandKind::CaptureLiveLoop;
    engine->postCommand(capture);
    host.play(16.0, 17.0);
    const auto json = engine->serializeWorkstationStateJson();
    for (const char* flag : { "\"an\":true", "\"ap\":true" })
        check(json.find(flag) != std::string::npos, std::string("The loop has hits with ") + flag);
    auto restored = std::make_unique<DrummerEngine>();
    check(restored->applyWorkstationStateJson(json) && restored->serializeWorkstationStateJson() == json, "A captured loop is saved with all that is known about its hits");
}

void testRecordedFillsOfPacks()
{
    const PoolPack pack(playedFill(1, 120, "[0, 38, 127, 0.26, 38, 32, 0.5, 45, 100, 0.74, 43, 127]"));
    pack.write("styles/own.json",
        "{ \"id\": \"own\", \"name\": \"Own\", \"kick_weights\": [1,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0],"
        "  \"snare_weights\": [0,0,0,0,1,0,0,0,0,0,0,0,1,0,0,0], \"ostinato_weights\": [1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0],"
        "  \"session\": { \"recorded_fills\": \"pool.json\" } }");
    // One that lies deeper still means the fills of its pack, and a link is no way out of it.
    std::filesystem::create_directories(pack.dir / "styles" / "more");
    pack.write("styles/more/deep.json", "{ \"id\": \"deep\", \"name\": \"Deep\", \"session\": { \"recorded_fills\": \"pool.json\" } }");
    const PoolPack elsewhere(playedFill(1, 120, "[0, 38, 127]"), "groovemind_test_recorded_elsewhere");
    std::error_code noLink;
    std::filesystem::create_symlink(elsewhere.dir / "fills" / "pool.json", pack.dir / "fills" / "link.json", noLink);
    pack.write("styles/lost.json", "{ \"id\": \"lost\", \"name\": \"Lost\", \"session\": { \"recorded_fills\": \"none.json\" } }");
    pack.write("manifest.json",
        "{ \"id\": \"test.fills\", \"name\": \"Fills\", \"styles\": [\"styles/own.json\", \"styles/lost.json\", \"styles/more/deep.json\"],"
        "  \"fills\": [ { \"pool\": \"pool.json\", \"styles\": [\"rock\", \"nobody\"] }, { \"pool\": \"../pool.json\", \"styles\": [\"pop\"] },"
        "  { \"pool\": \"link.json\", \"styles\": [\"pop\"] } ] }");
    StyleLibrary styles;
    DrummerLibrary drummers;
    ExpansionManager packs;
    check(packs.loadMiniPak(pack.dir, styles, drummers) && packs.loadedPaks().front().fillsAdded == 1, "The pack brings a fill");
    const StyleModel& own  = styles.get(std::max(0, styles.findById("own")));
    const StyleModel& rock = styles.get(kRock);
    check(own.recordedFills && rock.recordedFills && !styles.get(styles.findById("pop")).recordedFills
              && !styles.get(styles.findById("lost")).recordedFills, "The styles named have it, the others make up their own");
    check(styles.get(std::max(0, styles.findById("deep"))).recordedFills != nullptr, "A style finds the fills of its pack from any folder");
    if (!own.recordedFills || !rock.recordedFills)
        return;

    auto resolved = [&](CompositionContext ctx, int bar) {
        const CompositionContext globals = ctx;
        ctx.barIndex = bar;
        resolveSessionBar(ctx, globals, nullptr, styles, kDrummers);
        return ctx;
    };
    auto fillOf = [&](const CompositionContext& ctx) {
        ComposedBar out{};
        out.subdivisions = 16;
        out.clear();
        SessionDrummer::compose(ctx, styles.get(ctx.styleIndex), kDrummers.get(0), out);
        std::vector<DrumEvent> fill;
        for (int i = 0; i < out.count; ++i)
            if (out.events[static_cast<size_t>(i)].layer == EventLayer::Fill)
                fill.push_back(out.events[static_cast<size_t>(i)]);
        return fill;
    };

    for (const int style : { kRock, styles.findById("own") })
    {
        CompositionContext ctx = playing(kRock);
        ctx.styleIndex      = style;
        ctx.fillLengthBeats = 1;
        ctx = resolved(ctx, 7);
        const SessionFill& planned = ctx.session.bar.fill;
        check(planned.active && planned.recording == 0 && planned.startStep == 12 && planned.endStep == 16, "The region ends with the recorded fill");
        const auto played = fillOf(ctx);
        check(played.size() == 4, "All of it is played");
        if (played.size() != 4)
            continue;
        check(std::abs(played[1].beatPosition - 3.26) < 1e-4 && std::abs(played[3].beatPosition - 3.74) < 1e-4, "... with the timing it was played with");
        check(played[1].velocity < 0.6f * played[0].velocity && std::abs(played[0].velocity - played[3].velocity) < 0.12f,
              "... and its ghost notes stay below its accents");
        ctx.energy = 0.2f;
        const auto soft = fillOf(ctx);
        check(soft.size() == 4 && soft[0].velocity < played[0].velocity, "Less intensity plays it more softly");
    }

    CompositionContext ctx = playing(kRock);
    ctx.fillLengthBeats = 4;
    check(resolved(ctx, 7).session.bar.fill.recording < 0 && !fillOf(resolved(ctx, 7)).empty(), "Where none fits, the fill is made up");
    ctx.fillLengthBeats = 1;
    ctx.session.brushes = true;
    check(resolved(ctx, 7).session.bar.fill.active && resolved(ctx, 7).session.bar.fill.recording < 0, "Nobody recorded these with brushes");
}

// The GrooveMind Fills pack (Expansions/GrooveMind Fills.gmpak, built from the Groove MIDI
// Dataset by tools/make_gmd_fills.py, CC-BY 4.0) gives the built-in styles played with sticks
// their fills: at tempos they were recorded near, most regions end with one of them.
void testGmdFillsPack()
{
    namespace fs = std::filesystem;
    const fs::path pack = fs::path(__FILE__).parent_path().parent_path() / "Expansions" / "GrooveMind Fills.gmpak";
    if (!fs::is_regular_file(pack / "manifest.json"))
    {
        std::printf("  (GMD fills pack not built; run tools/make_gmd_fills.py)\n");
        return;
    }
    StyleLibrary styles;
    DrummerLibrary drummers;
    ExpansionManager packs;
    check(packs.loadMiniPak(pack, styles, drummers) && packs.loadedPaks().front().fillsAdded == 901, "The pack has its 901 fills");
    check(styles.count() == kStyles.count(), "... and no styles of its own");

    for (int s = 0; s < styles.count(); ++s)
    {
        const StyleModel& style = styles.get(s);
        const bool sticks = style.id != "electronic" && !style.session.brushes;
        check((style.recordedFills != nullptr) == sticks, "Every style played with sticks has recorded fills: " + style.id);
        if (!style.recordedFills)
            continue;
        std::set<int> different;
        int recorded = 0;
        for (uint32_t take = 0; take < 40; ++take)
        {
            CompositionContext ctx = playing(s);
            ctx.session.fillSeed   = take;
            ctx.fillIntensity      = 0.7f;
            const CompositionContext globals = ctx;
            ctx.barIndex = 7;
            resolveSessionBar(ctx, globals, nullptr, styles, kDrummers);
            const SessionFill& fill = ctx.session.bar.fill;
            check(fill.active && fill.startStep >= 0 && fill.startStep < fill.endStep, "A region ends with a fill");
            if (fill.recording < 0)
                continue;
            ++recorded;
            different.insert(fill.recording);
            const float triplets = style.recordedFills->fills[static_cast<size_t>(fill.recording)].triplets;
            check(triplets < 0.0f || (style.subdivisions == 12 ? triplets > 0.25f : triplets < 0.75f), "It goes with the feel of the style: " + style.id);
        }
        check(recorded >= 20 && different.size() >= 5, "Recordings are heard, and not always the same: " + style.id + " "
                                                           + std::to_string(recorded) + "/" + std::to_string(different.size()));
    }
}

void testFillEndPresets()
{
    using P = FillEndPreset;
    using L = FillLanding;
    check(SessionDrummer::fillLandingFor(P::Nothing, L::Crash) == L::None
              && SessionDrummer::fillLandingFor(P::LoudTimekeeper, L::None) == L::LoudTimekeeper
              && SessionDrummer::fillLandingFor(P::Ride, L::None) == L::Ride
              && SessionDrummer::fillLandingFor(P::Crash, L::None) == L::Crash
              && SessionDrummer::fillLandingFor(P::BothCrashes, L::None) == L::BothCrashes
              && SessionDrummer::fillLandingFor(P::Automatic, L::Ride) == L::Ride, "Every choice has its landing");

    auto ctx = playing();
    ctx.session.fillAmount = 1.0f;
    ctx.fillIntensity      = 0.5f;

    // Bar 7 ends the region, so a fill always leads out of it.
    ctx.session.fillEnd = P::BothCrashes;
    check(atBar(ctx, 7).session.bar.fill.landing == L::BothCrashes, "A fill ends as it was told to");
    const auto both = wanted(ctx, 8);
    check(contains(stepsOf(both, DrumPiece::Crash1), { 0 }) && contains(stepsOf(both, DrumPiece::Crash2), { 0 }),
          "Both crashes land on the downbeat after the fill");
    ctx.session.fillEnd = P::Nothing;
    const auto quiet = wanted(ctx, 8);
    check(stepsOf(quiet, DrumPiece::Crash1).count(0) == 0 && stepsOf(quiet, DrumPiece::Crash2).count(0) == 0,
          "And without a crash if it should");

    // Left to the drummer, it differs from fill to fill.
    ctx.session.fillEnd = P::Automatic;
    std::set<FillLanding> seen;
    for (uint32_t seed = 1; seed <= 30; ++seed)
    {
        ctx.session.fillSeed = seed;
        for (int bar = 1; bar < 7; ++bar)
        {
            const auto fill = atBar(ctx, bar).session.bar.fill;
            if (fill.active)
                seen.insert(fill.landing);
        }
    }
    check(seen.size() > 1, "Automatic lets every fill find its own end");

    // The plug-in's parameter reaches the player.
    auto engine = std::make_unique<DrummerEngine>();
    engine->setParameter(PARAM_REGION_LENGTH, 1.0f); // 8 bars
    engine->setParameter(PARAM_FILL_AMOUNT, 1.0f);
    for (const auto& [choice, landing] : { std::pair{ P::BothCrashes, L::BothCrashes }, std::pair{ P::Nothing, L::None } })
    {
        engine->setParameter(PARAM_FILL_END, static_cast<float>(choice));
        const auto plan = engine->getSessionRegionPlan(0);
        int fills = 0, asTold = 0;
        for (int i = 0; i < plan.bars; ++i)
        {
            const auto& fill = plan.bar[static_cast<size_t>(i)].fill;
            fills  += fill.active ? 1 : 0;
            asTold += fill.active && fill.landing == landing ? 1 : 0;
        }
        check(fills > 0 && asTold == fills, std::string("All fills of a region end like that: ") + kFillEndNames[static_cast<size_t>(choice)]);
    }
}
} // namespace

int main()
{
    testRegionHoldsOneGroove();
    testTakesAreRepeatableAndRegenerate();
    testStylesAndDrummersHaveTheirOwnGroove();
    testHatsKeepARegularGrid();
    testComplexityOnlyAddsKicks();
    testPatternRoles();
    testTempoFeel();
    testTimekeeper();
    testGhostNotesAndSnareSound();
    testDynamics();
    testManualPattern();
    testPercussionNeedsNoLimb();
    testFillPlacementFollowsThePhrase();
    testFillLengthAndDensityFollowComplexity();
    testSeedsAreIndependent();
    testMidBarFills();
    testArrangerPartsAreRegions();
    testOneBrushStirsTheOtherPlays();
    testSwirlsMakeRoom();
    testSwirlAmountAndSticks();
    testBrushesRollOnBothHands();
    testEverythingIsPlayable();
    testSwing();
    testHumanizeDrifts();
    testStylesHaveTheirOwnTouch();
    testTimeIsKeptInTheStylesOwnWay();
    testIntensitySetsTheVelocity();
    testSessionTraitsLoadFromExpansions();
    testRecordedFillPools();
    testRecordedFillChoice();
    testRecordedFillsOfPacks();
    testCapturedFillsAreSaved();
    testGmdFillsPack();
    testFillEndPresets();
    testFillsLeaveRoomForTheLanding();
    testRegenerateAndFillLock();
    testRegionPlanAndExport();
    testRegionWithoutSession();
    testEditorShowsWhatIsPlayed();
    testEveryHitPlaysOnce();
    testDownbeatsSurviveRounding();
    testCycleTurnsBackInsideABlock();
    testCycleIsFoundWithLargeBlocks();
    testNothingPlaysBeforeTheSong();
    testPositionStandsStill();
    testStoppedPlayheadChoosesTheBar();
    testSwirlNotesFollowTheSong();
    testSweepsAreSeparateNotes();
    testHeldSwirlNote();
    testSilencedStepsLiftTheBrush();
    testWhoPlaysWithBrushes();
    testSwirlLengthsAreKept();
    testStateRoundTrip();
    testReleasedNumbersStay();
    testProjectsOfOtherVersions();
    testHumanizeIsAParameter();
    testPackChoicesSurviveReopening();
    testParameterTable();

    if (gFailures == 0)
    {
        std::cout << "SessionDrummerTest: all tests passed\n";
        return 0;
    }
    std::cerr << "SessionDrummerTest: " << gFailures << " FAILURE(S)\n";
    return 1;
}
