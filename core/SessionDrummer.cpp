// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "SessionDrummer.hpp"
#include "GrooveComposer.hpp"
#include "LimbSimulator.hpp"

#include <algorithm>
#include <cmath>

namespace groovemind
{

namespace
{
constexpr int kMaxSteps = StyleModel::kMaxSteps;

float unit(float v) noexcept { return std::clamp(v, 0.0f, 1.0f); }
float mix(float a, float b, float t) noexcept { return a + (b - a) * t; }
float ramp(float v, float lo, float hi) noexcept { return unit((v - lo) / (hi - lo)); }

float seeded(uint32_t seed, int a, int b, uint32_t salt) noexcept
{
    return hashToUnitFloat(proceduralHash(seed * 40503u + 11u, static_cast<uint32_t>(a),
                                          static_cast<uint32_t>(b), salt));
}

// ---------------------------------------------------------------------------
// Grid helpers. Pattern data is written for 16 slots per bar; triplet styles
// use 12 steps, where the third step of a beat is the swung eighth.
// ---------------------------------------------------------------------------
struct Grid
{
    int steps   = 16;
    int perBeat = 4;

    explicit Grid(int subdivisions) noexcept
        : steps(subdivisions == 12 ? 12 : 16), perBeat(steps / 4) {}

    int  sub(int step) const noexcept       { return step % perBeat; }
    int  slot(int step) const noexcept      { return (step / perBeat) * 4 + sub(step); }
    bool onBeat(int step) const noexcept    { return sub(step) == 0; }
    bool onEighth(int step) const noexcept  { return sub(step) == 2; }
    bool isTriplet() const noexcept         { return steps == 12; }
    bool adjacent(int a, int b) const noexcept
    {
        const int d = std::abs(a - b);
        return d == 1 || d == steps - 1;
    }
};

// ---------------------------------------------------------------------------
// Kick & snare pattern roles
// ---------------------------------------------------------------------------
enum class SnareRole : uint8_t { Backbeat, EveryBeat, HalfTime, OffBeats };

// `eighths` and `sixteenths` weigh how much the role wants a kick on each slot of its two-bar
// phrase, for styles that think in eighths and in sixteenths: 9 = always there, 1..8 = joins as
// complexity rises, '.' = left to the style.
struct PatternRole
{
    const char* eighths;
    const char* sixteenths;
    SnareRole   snare;
    float       styleShare;     // how strongly the style's own kick weights colour the role
    bool        styleAnchors;   // keep the style's fixed kicks (e.g. four on the floor)
    bool        kickUnderSnare; // kick and main snare may land together
    float       sixteenthLean;  // how much more this role thinks in sixteenths than its style
    std::array<bool, 2> extraPickup; // bars of the phrase with one more pickup around fixed kicks
};

constexpr std::array<PatternRole, kNumKickSnarePatterns> kPatternRoles = {{
    { "9...1.5.8.7...3." "9...1.7.8.5...4.",
      "9..7..3.5.8....2" "9..3..4.7.8..4..", SnareRole::Backbeat,  0.55f, true,  false, 0.00f, {{ false, false }} }, // Classic
    { "9.5...2.8.7...4." "9.3...6.8.7...5.",
      "9.3....58.7...2." "9......78.6..3..", SnareRole::Backbeat,  0.18f, true,  false, 0.00f, {{ false, true }} }, // Driving
    { "9.8...7...5...3." "9.6...8...7...4.",
      "9..7..5...8..3.." "9..7..4..68...3.", SnareRole::Backbeat,  0.18f, true,  false, 0.20f, {{ true, false }} }, // Syncopated
    { "9.....5...7...8." "9.2...7...5...8.",
      "9......8..6....7" "9..4...8..7....6", SnareRole::Backbeat,  0.18f, false, false, 0.42f, {{ false, false }} }, // Pushed
    { "9.7...5.6.8...4." "9.6...7.8.5...6.",
      "9.6....7.58..4.." "9..6...8.55..4..", SnareRole::Backbeat,  0.18f, true,  false, 0.34f, {{ true, true }} }, // Busy
    { "9...3...8.6...5." "9...3.5.8.....7.",
      "9.....4.8.6..5.." "9..4..5.8......6", SnareRole::EveryBeat, 0.15f, false, true,  0.10f, {{ false, false }} }, // Every beat
    { "9.....8.....3.4." "9.4...8.......6.",
      "9..5..8......4.." "9..6..8....3...5", SnareRole::HalfTime,  0.18f, false, false, 0.25f, {{ false, false }} }, // Half-time
    { "9...9...9...9..3" "9...9..49...9...",
      "9...9...9...9..3" "9...9..49...9...", SnareRole::OffBeats,  0.10f, false, false, 0.00f, {{ false, false }} }, // Double-time
}};

// A style weight at or above this is a kick the style is built on.
constexpr float kKickAnchor = 0.90f;

// How far a take may move the weight of a kick up or down.
constexpr float kTakeSpread = 0.14f;

// `sixteenths` = how far the player thinks in sixteenths rather than eighths [0..1].
float roleKickWeight(const PatternRole& role, const Grid& grid, int phraseBar, int step, float sixteenths) noexcept
{
    auto read = [&](const char* row, int slot) noexcept {
        const char c = row[(phraseBar & 1) * 16 + slot];
        return (c >= '1' && c <= '9') ? static_cast<float>(c - '0') / 9.0f : 0.0f;
    };
    auto at = [&](int slot) noexcept { return mix(read(role.eighths, slot), read(role.sixteenths, slot), sixteenths); };
    const int slot = grid.slot(step);
    const float w = at(slot);
    // A triplet grid has no fourth sixteenth, so it folds into the swung eighth.
    return (grid.isTriplet() && grid.onEighth(step)) ? std::max(w, at(slot + 1) * 0.9f) : w;
}

// ---------------------------------------------------------------------------
// One bar of the pattern, before half-/double-time mapping onto the real bar
// ---------------------------------------------------------------------------
struct KeeperHit
{
    float     level = 0.0f; // 0 = no hit
    DrumPiece piece = DrumPiece::HiHatClosed;
    float     beats = 0.0f; // how long a sweep takes
};

struct PatternBar
{
    std::array<float, kMaxSteps>     kick{};
    std::array<float, kMaxSteps>     snare{};
    std::array<bool, kMaxSteps>      mainSnare{};
    std::array<float, kMaxSteps>     ghost{};
    std::array<KeeperHit, kMaxSteps> keeper{};
    std::array<float, kMaxSteps>     foot{};
    std::array<float, kMaxSteps>     push{}; // the stirring hand leans into its swirl
    bool                             early = false; // the kick of the downbeat came in the bar before
};

struct Performance
{
    const CompositionContext& ctx;
    const StyleModel&         style;
    const DrummerModel&       drummer;
    Grid                      grid;
    float                     complexity;
    float                     intensity; // at the start of the bar, before any glide
    double                    feltBpm;   // tempo after half-/double-time
    TempoFeel                 feel;
    TimekeeperFocus           focus;
    bool                      brushes;
    float                     swirl;     // see SessionDrummer::swirl()
    Limb                      lead;      // the hand that keeps time ...
    Limb                      other;     // ... and the one that stirs, if any does
    FollowedRegion            heard;     // what another track accents in this region ...
    float                     follow;    // ... and how closely the kick follows that [0..1]

    bool onSnare() const noexcept { return focus == TimekeeperFocus::Snare; }
    // Both hands take turns on the snare, nobody stirs.
    bool rolls() const noexcept { return onSnare() && swirl <= 0.0f; }

    // Which hand strikes the snare at `step`, if it matters.
    bool snareHand(int step, Limb& hand) const noexcept
    {
        if (swirl > 0.0f)
            hand = onSnare() ? lead : other;
        else if (onSnare())
            hand = (grid.isTriplet() ? grid.sub(step) == 1 : (step & 1) != 0) ? other : lead;
        else
            return false;
        return true;
    }

    // Where a step of the pattern falls in the region, counted in steps from its start: the pattern
    // runs at another speed than the song in half- and double-time.
    int inSong(int patternBar, int step) const noexcept
    {
        const int at = patternBar * grid.steps + step;
        return feel == TempoFeel::HalfTime ? at * 2 : feel == TempoFeel::DoubleTime ? at / 2 : at;
    }

    // How clearly the followed track accents a step of the pattern [0..1].
    float accentAt(int patternBar, int step) const noexcept
    {
        if (patternBar < 0 || (feel == TempoFeel::DoubleTime && (step & 1) != 0))
            return 0.0f;
        const int at = inSong(patternBar, step);
        return heard.accent(at / grid.steps, at % grid.steps);
    }

    // The band sometimes comes in right before a bar and holds on. The step in the last eighth of
    // `patternBar` that takes the place of the downbeat after it, or -1. What comes after the
    // region is likely to go on like its last bar.
    int pushIn(int patternBar) const noexcept
    {
        const int  next = inSong(patternBar + 1, 0) / grid.steps;
        const bool last = next >= heard.bars();
        if (follow < 0.5f || patternBar < 0 || (!last && !heard.knows(next))
            || accentAt(last ? patternBar : patternBar + 1, 0) > 0.0f)
            return -1;
        const int latest = grid.steps - 1;
        const int eighth = grid.isTriplet() ? latest : latest - 1;
        const int step   = accentAt(patternBar, latest) > accentAt(patternBar, eighth) ? latest : eighth;
        return accentAt(patternBar, step) > 0.0f ? step : -1;
    }
};

bool familyOn(const CompositionContext& ctx, DrumFamily family) noexcept
{
    switch (family)
    {
        case DrumFamily::Kick:   return ctx.familyEnabled[0];
        case DrumFamily::Snare:  return ctx.familyEnabled[1];
        case DrumFamily::HiHat:  return ctx.familyEnabled[2];
        case DrumFamily::Tom:    return ctx.familyEnabled[3];
        case DrumFamily::Cymbal: return ctx.familyEnabled[4];
        default:                 return true;
    }
}

// Where a drummer leans away from an even-handed player [-1..1].
float syncopationLean(const DrummerModel& d) noexcept { return std::clamp((d.fillSyncopation - 0.45f) / 0.45f, -1.0f, 1.0f); }
float busyLean(const DrummerModel& d) noexcept        { return std::clamp((d.fillBusyness - 0.56f) / 0.36f, -1.0f, 1.0f); }

// How far a player thinks in sixteenths rather than eighths [0..1]: the style decides, the
// pattern and the drummer's taste lean one way or the other. A style that hardly knows them keeps
// the pattern's lean small. Complexity stays out of it, so that a busier part only adds kicks.
float sixteenthFeel(const StyleModel& style, const PatternRole& role, const DrummerModel& drummer) noexcept
{
    const float own = style.session.sixteenths;
    return unit(own + role.sixteenthLean * ramp(own, 0.0f, 0.15f) + 0.25f * syncopationLean(drummer));
}

// Complexity from which the hat runs in sixteenths: a busy player gets there sooner, but not in a
// style that never does.
float busyHatsFrom(const StyleModel& style, const DrummerModel& drummer) noexcept
{
    const float usual = style.session.busyHats;
    return usual > 1.0f ? usual : usual - 0.15f * busyLean(drummer);
}

// Intensity from which the hat stays open: a player who likes accents gets there sooner.
float opensAt(const StyleModel& style, const DrummerModel& drummer) noexcept
{
    const float usual = style.session.openHats;
    return usual > 1.0f ? usual : usual - 0.10f * ramp(drummer.accentTendency, 0.60f, 0.95f);
}

Limb leadHand(const DrummerModel& drummer) noexcept
{
    return drummer.leftHanded ? Limb::LeftHand : Limb::RightHand;
}

// What the lead hand strikes when a fill lands on a cymbal.
DrumPiece landingCymbal(FillLanding landing, uint32_t seed) noexcept
{
    return landing == FillLanding::Ride  ? DrumPiece::Ride
         : landing == FillLanding::Crash ? SessionDrummer::landingCrash(seed) : DrumPiece::Crash2;
}

bool styleHasBackbeat(const StyleModel& style, const Grid& grid) noexcept
{
    for (int st = 0; st < grid.steps; ++st)
        if (style.snareWeights[static_cast<size_t>(st)] >= 0.85f)
            return true;
    return false;
}

// Take the best-scoring steps one by one until `budget` is reached. `room(step)` scales a score
// by how well the step fits what is already taken (0 = not at all). The order does not depend on
// `budget`, so a larger budget always contains the smaller one's steps.
template <typename Room>
int takeStrongest(const std::array<float, kMaxSteps>& score, int steps, int budget, float floorScore,
                  std::array<bool, kMaxSteps>& taken, int count, Room&& room) noexcept
{
    while (count < budget)
    {
        int best = -1;
        float bestScore = 0.0f;
        for (int st = 0; st < steps; ++st)
        {
            const auto i = static_cast<size_t>(st);
            if (taken[i] || score[i] < floorScore)
                continue;
            const float s = score[i] * room(st);
            if (s > bestScore)
            {
                bestScore = s;
                best = st;
            }
        }
        if (best < 0)
            break;
        taken[static_cast<size_t>(best)] = true;
        ++count;
    }
    return count;
}

constexpr auto kAnywhere = [](int) noexcept { return 1.0f; };

void buildManual(const Performance& p, int patternBar, PatternBar& out) noexcept
{
    const auto& manual = p.ctx.session.manual;
    const int bar = patternBar % ManualPattern::sanitizeBars(manual.bars);
    for (int st = 0; st < p.grid.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        const uint64_t bit = uint64_t{ 1 } << (bar * ManualPattern::kSlotsPerBar + p.grid.slot(st));
        if ((manual.kick & bit) != 0u)
            out.kick[i] = p.grid.onBeat(st) ? 0.92f : 0.82f;
        if ((manual.snare & bit) != 0u)
        {
            out.snare[i]     = p.grid.onBeat(st) ? 0.96f : 0.84f;
            out.mainSnare[i] = true;
        }
    }
}

void buildSnare(const Performance& p, const PatternRole& role, int patternBar, PatternBar& out) noexcept
{
    const Grid& g = p.grid;
    const auto& weights = p.style.snareWeights;

    if (role.snare != SnareRole::Backbeat)
    {
        for (int st = 0; st < g.steps; ++st)
        {
            const bool hit = role.snare == SnareRole::EveryBeat ? g.onBeat(st)
                           : role.snare == SnareRole::HalfTime  ? st == g.steps / 2
                                                                : g.onEighth(st);
            if (hit)
            {
                out.snare[static_cast<size_t>(st)]     = 0.98f;
                out.mainSnare[static_cast<size_t>(st)] = true;
            }
        }
        return;
    }

    if (styleHasBackbeat(p.style, g))
    {
        for (int st = 0; st < g.steps; ++st)
        {
            if (weights[static_cast<size_t>(st)] >= 0.85f)
            {
                out.snare[static_cast<size_t>(st)]     = 1.00f;
                out.mainSnare[static_cast<size_t>(st)] = true;
            }
        }
        return;
    }

    // No backbeat in this style (jazz, clave-based): the snare comps. Strong slots are the
    // style's identity and stay, the others join with complexity.
    std::array<float, kMaxSteps> score{};
    std::array<bool, kMaxSteps> taken{};
    int count = 0;
    for (int st = 0; st < g.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        score[i] = weights[i] * mix(0.70f, 1.30f, seeded(p.ctx.session.grooveSeed, patternBar % 4, st, 0x5A11u));
        if (weights[i] >= 0.60f)
        {
            taken[i] = true;
            ++count;
        }
    }
    const int budget = std::max(count, static_cast<int>(std::lround(5.0f * p.complexity)));
    takeStrongest(score, g.steps, budget, 0.10f, taken, count, kAnywhere);
    for (int st = 0; st < g.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        if (taken[i])
            out.snare[i] = 0.32f + 0.55f * weights[i];
    }
}

// The kicks of a bar in the making: the ones it stands on, and how much each other step is wanted.
struct KickPlan
{
    std::array<bool, kMaxSteps>  open{};  // steps a kick may land on
    std::array<bool, kMaxSteps>  taken{};
    std::array<float, kMaxSteps> score{};
    std::array<float, kMaxSteps> taste{}; // the same without the turns of phrase and take
    int  count  = 0;                      // of those taken
    int  usual  = 1;                      // kicks in a bar of this complexity ...
    int  budget = 1;                      // ... and in this one
    bool pulse  = false;                  // it stands on more than the downbeat, like four on the floor
};

// Takes the kick to the accents of the followed track. The part's own kicks give way: right next to
// an accent they would only blur it, and anywhere else they come second. A pulse goes on whatever
// the track does, and the accents come on top. A bar without an accent for the kick stays as it is.
void followWithKick(const Performance& p, int patternBar, KickPlan& plan) noexcept
{
    const Grid& g = p.grid;
    std::array<float, kMaxSteps> accent{};
    int accents = 0;
    for (int st = 1; st < g.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        if (plan.open[i] && !plan.taken[i])
            accent[i] = p.accentAt(patternBar, st);
        accents += accent[i] > 0.0f ? 1 : 0;
    }
    if (accents == 0 || p.follow <= 0.0f)
        return;

    // The more the track plays, the more it is up to the drummer what of it matters.
    const float taste = mix(0.10f, 0.60f, ramp(static_cast<float>(accents), 3.0f, 7.0f));
    const int   near  = p.complexity < 0.50f ? 2 : 1;
    for (int st = 1; st < g.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        if (!plan.open[i])
            continue;
        bool beside = false;
        for (int o = std::max(1, st - near); o <= std::min(g.steps - 1, st + near); ++o)
            beside = beside || accent[static_cast<size_t>(o)] > 0.0f;
        plan.score[i] *= mix(1.0f, beside ? 0.0f : 0.60f, p.follow);
        if (accent[i] <= 0.0f)
            continue;
        const float place = g.onEighth(st) ? 1.0f : g.onBeat(st) ? 0.92f : 0.85f;
        const float luck  = mix(0.95f, 1.05f, seeded(p.ctx.session.grooveSeed, 0, st, 0xF0110u)); // between equals
        plan.score[i] = std::max(plan.score[i], p.follow * luck * (1.0f + place * accent[i] + taste * plan.taste[i]));
    }

    if (plan.pulse)
    {
        const int onTop = static_cast<int>(std::lround(4.0f * p.follow * ramp(p.complexity, 0.10f, 1.0f)));
        plan.budget = std::max(plan.budget, plan.count + std::min(accents, onTop));
        return;
    }
    plan.budget = static_cast<int>(std::lround(mix(static_cast<float>(plan.budget), static_cast<float>(plan.usual), p.follow)));
    const int push = p.pushIn(patternBar);
    if (push >= 0 && plan.open[static_cast<size_t>(push)])
    {
        plan.taken[static_cast<size_t>(push)] = true;
        ++plan.count;
    }
}

// Whether the foot has time for a kick at `st` between the ones taken, counting the downbeat of the
// next bar.
bool footReaches(const Performance& p, const std::array<bool, kMaxSteps>& taken, int st) noexcept
{
    const Grid& g = p.grid;
    const double stepSec   = 60.0 / (p.feltBpm * g.perBeat);
    const double strokeSec = LimbSimulator::requiredLimbIntervalSec(DrumPiece::Kick, DrumPiece::Kick,
                                                                    Limb::RightFoot, p.drummer) + 0.004;
    for (int o = 0; o < g.steps; ++o)
    {
        const int apart = std::abs(o - st);
        if (taken[static_cast<size_t>(o)] && std::min(apart, g.steps - apart) * stepSec < strokeSec)
            return false;
    }
    return true;
}

void writeKicks(const Performance& p, int patternBar, const std::array<bool, kMaxSteps>& taken,
                float presenceScale, PatternBar& out) noexcept
{
    const Grid& g = p.grid;
    for (int st = 0; st < g.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        if (!taken[i])
            continue;
        // A sixteenth the band plays, too, is no pickup.
        const float between = p.accentAt(patternBar, st) > 0.0f ? mix(0.72f, 0.90f, p.follow) : 0.72f;
        float level = g.onBeat(st) ? 1.00f : g.onEighth(st) ? 0.94f : between;
        if (p.swirl > 0.0f && !g.onBeat(st))
            level *= 0.72f;
        const bool leadsDouble = !g.isTriplet() && st + 1 < g.steps && taken[i + 1];
        if (leadsDouble)
            level *= 0.78f;
        out.kick[i] = level * presenceScale;
    }
}

void buildKick(const Performance& p, const PatternRole& role, int patternBar, PatternBar& out) noexcept
{
    const Grid& g = p.grid;
    const auto& session = p.ctx.session;
    const auto& weights = p.style.session.kick;
    const int phraseBar = patternBar & 1;

    // The closing bar of every four gets its own turn; the rest repeat the phrase exactly.
    const bool closing = patternBar % 4 == 3;

    float presence = 0.0f, loosest = 0.20f; // loosest = strongest kick the style does not insist on
    for (int st = 0; st < g.steps; ++st)
    {
        const float w = weights[static_cast<size_t>(st)];
        presence = std::max(presence, w);
        if (w < kKickAnchor)
            loosest = std::max(loosest, w);
    }

    const float sixteenths = sixteenthFeel(p.style, role, p.drummer);
    // Every drummer has favourite spots. An even-handed one plays the style as it is.
    const float habit = std::min(0.40f, 0.42f * std::abs(syncopationLean(p.drummer)) + 0.32f * std::abs(busyLean(p.drummer)));

    // Role, style and drummer make the groove.
    auto wanted = [&](int st, int phrase) noexcept {
        float s = mix(roleKickWeight(role, g, phrase, st, sixteenths),
                      std::min(1.0f, weights[static_cast<size_t>(st)] / loosest), role.styleShare);
        if (!g.isTriplet() && (st & 1) != 0)
            s *= std::clamp(0.35f + sixteenths, 0.35f, 1.10f);
        return s * mix(1.0f - habit, 1.0f + habit, seeded(static_cast<uint32_t>(p.ctx.drummerIndex) + 71u, st, phrase, 0xD0D0u));
    };
    // A take only swaps steps that matter about the same, so Regenerate varies a part without
    // turning it into another one.
    auto drawn = [&](float weight, int step) noexcept {
        if (weight < 0.05f)
            return 0.0f;
        const float u = seeded(session.grooveSeed, phraseBar + (closing ? 2 : 0), step, 0xC1C0u);
        return weight * mix(1.0f - kTakeSpread, 1.0f + kTakeSpread, u);
    };

    KickPlan plan;
    for (int st = 0; st < g.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        const bool styleAnchor = role.styleAnchors && weights[i] >= kKickAnchor;
        plan.open[i] = !out.mainSnare[i] || role.kickUnderSnare || styleAnchor;
        if (!plan.open[i])
            continue;
        const bool leansOn = closing && st >= g.steps - g.perBeat; // into the next phrase
        plan.score[i] = drawn(wanted(st, phraseBar) * (leansOn ? 1.35f : 1.0f), st);
        plan.taste[i] = 0.5f * (wanted(st, 0) + wanted(st, 1));
        if (st == 0 || styleAnchor || roleKickWeight(role, g, phraseBar, st, sixteenths) >= 0.999f)
        {
            plan.taken[i] = true;
            ++plan.count;
        }
    }
    plan.pulse = plan.count > 1;

    // Under a swirl the kick only hints at the pulse: one more after the downbeat is plenty until
    // the part gets really busy.
    const float extra = p.swirl > 0.0f ? 3.2f * std::pow(p.complexity, 2.5f) : 5.2f * std::pow(p.complexity, 1.1f);
    const int   turn  = closing && p.complexity > 0.35f ? 1 : 0;
    // A style that stands on fixed kicks still gets its pickups as the part grows. They are what
    // tells its patterns apart, so some bring one more: in the first bar, the second, or both.
    int pickups = 0;
    if (plan.count > 2)
        pickups = static_cast<int>(std::lround(1.8f * ramp(p.complexity, 0.35f, 1.0f)))
                + (role.extraPickup[static_cast<size_t>(phraseBar)] && p.complexity > 0.25f ? 1 : 0);
    plan.usual  = 1 + static_cast<int>(std::lround(extra + 0.8f * busyLean(p.drummer)));
    plan.budget = std::max(plan.count + pickups, plan.usual + turn);

    // Another track may have come in right before this bar, and the kick of the downbeat with it.
    const int push = plan.pulse ? -1 : p.pushIn(patternBar - 1);
    out.early = push >= 0 && plan.open[static_cast<size_t>(push)];
    if (out.early)
    {
        plan.open[0] = plan.taken[0] = false;
        plan.score[0] = 0.0f;
        --plan.count;
        --plan.budget;
    }
    followWithKick(p, patternBar, plan);
    auto& taken = plan.taken;

    // Two sixteenths in a row need a stronger reason, three never happen.
    auto at = [&](int st) noexcept { return st >= 0 && st < g.steps && taken[static_cast<size_t>(st)]; };
    auto room = [&](int st) noexcept {
        if (!footReaches(p, taken, st))
            return 0.0f;
        if (g.isTriplet())
            return g.sub(st) == 1 ? 0.35f : 1.0f;
        const bool before = at(st - 1), after = at(st + 1);
        if ((before && after) || (before && at(st - 2)) || (after && at(st + 2)))
            return 0.0f;
        return before || after ? 0.55f : 1.0f;
    };
    takeStrongest(plan.score, g.steps, plan.budget, 0.0f, taken, plan.count, room);

    writeKicks(p, patternBar, taken, std::clamp(presence, 0.45f, 1.0f), out);
}

// Syncopated snare hits between the backbeats at higher complexity.
void addSnareSyncopation(const Performance& p, int patternBar, PatternBar& out) noexcept
{
    const Grid& g = p.grid;
    const int budget = static_cast<int>(std::lround(
        1.9f * ramp(p.complexity, 0.50f, 0.95f) * (0.5f + p.style.syncopationBias)));
    if (budget <= 0)
        return;

    std::array<float, kMaxSteps> score{};
    std::array<bool, kMaxSteps> taken{};
    for (int st = 0; st < g.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        bool nextToMain = out.snare[i] > 0.0f || out.kick[i] > 0.0f;
        for (int o = 0; o < g.steps && !nextToMain; ++o)
            nextToMain = out.mainSnare[static_cast<size_t>(o)] && g.adjacent(o, st);
        if (nextToMain)
            continue;
        score[i] = p.style.snareWeights[i]
                 * mix(0.75f, 1.25f, seeded(p.ctx.session.grooveSeed, patternBar & 1, st, 0x5ADDu));
        const float accent = p.follow * p.accentAt(patternBar, st);
        if (accent > 0.0f) // the band is there, and the foot cannot be everywhere
            score[i] = std::max(score[i], 1.0f + accent);
    }
    takeStrongest(score, g.steps, budget, 0.06f, taken, 0, kAnywhere);
    for (int st = 0; st < g.steps; ++st)
        if (taken[static_cast<size_t>(st)])
            out.snare[static_cast<size_t>(st)] = g.onEighth(st) ? 0.74f : 0.54f;
}

void buildGhosts(const Performance& p, int patternBar, PatternBar& out) noexcept
{
    if (p.swirl > 0.0f && !p.onSnare())
        return; // the hand that would play them is stirring
    const Grid& g = p.grid;
    const float amount = unit(p.ctx.session.ghostNotes);
    const float touch  = std::clamp(0.45f + 0.65f * p.drummer.ghostNoteTendency, 0.45f, 1.30f);
    // The style sets the scale, but asking for a lot of ghost notes gets them in any style.
    const float usual  = mix(p.style.session.ghosts, 1.0f, ramp(amount, 0.50f, 1.0f));
    const int budget   = static_cast<int>(std::lround(7.0f * std::pow(amount, 0.9f) * touch * usual));
    if (budget <= 0)
        return;

    float peak = 0.0f;
    for (int st = 0; st < g.steps; ++st)
        peak = std::max(peak, p.style.ghostWeights[static_cast<size_t>(st)]);

    std::array<float, kMaxSteps> score{};
    std::array<bool, kMaxSteps> taken{};
    for (int st = 0; st < g.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        // Leave the backbeat and its neighbours clear so the ghosts stay underneath it.
        bool clear = out.snare[i] <= 0.0f;
        for (int o = 0; o < g.steps && clear; ++o)
            clear = !(out.mainSnare[static_cast<size_t>(o)] && g.adjacent(o, st));
        if (!clear)
            continue;
        const float fallback = g.sub(st) == 3 ? 0.9f : g.sub(st) == 1 ? 0.7f : 0.2f;
        const float w = peak > 0.02f ? p.style.ghostWeights[i] / peak : fallback;
        score[i] = w * mix(0.75f, 1.25f, seeded(p.ctx.session.grooveSeed, patternBar & 1, st, 0x6057u));
    }
    auto spaced = [&](int st) noexcept {
        for (int o = 0; o < g.steps; ++o)
            if (taken[static_cast<size_t>(o)] && g.adjacent(o, st))
                return 0.0f;
        return 1.0f;
    };
    takeStrongest(score, g.steps, budget, 0.12f, taken, 0, spaced);
    // Wires whisper where a stick still speaks.
    const float softest = p.brushes ? 0.01f : 0.09f, firmest = p.brushes ? 0.09f : 0.22f;
    for (int st = 0; st < g.steps; ++st)
        if (taken[static_cast<size_t>(st)])
            out.ghost[static_cast<size_t>(st)] =
                mix(softest, firmest, seeded(p.ctx.session.grooveSeed, patternBar, st, 0x6058u));
}

// ---------------------------------------------------------------------------
// Timekeeper hand
// ---------------------------------------------------------------------------
enum KeeperPattern
{
    KeeperStyle = 0, KeeperQuarters, KeeperEighths, KeeperEighthsOnBeat, KeeperEighthsOffBeat,
    KeeperSixteenths, KeeperSixteenthsAccented, KeeperGallop, KeeperOffBeats, KeeperBroken
};

float keeperPatternLevel(int pattern, const Grid& g, int step) noexcept
{
    const bool beat   = g.onBeat(step);
    const bool eighth = g.onEighth(step);
    switch (pattern)
    {
        case KeeperQuarters:           return beat ? 0.80f : 0.0f;
        case KeeperEighths:            return beat ? 0.70f : eighth ? 0.63f : 0.0f;
        case KeeperEighthsOnBeat:      return beat ? 0.84f : eighth ? 0.45f : 0.0f;
        case KeeperEighthsOffBeat:     return beat ? 0.48f : eighth ? 0.83f : 0.0f;
        case KeeperSixteenths:         return beat ? 0.70f : eighth ? 0.56f : 0.40f;
        case KeeperSixteenthsAccented: return beat ? 0.84f : eighth ? 0.52f : 0.24f;
        case KeeperGallop:
            if (g.isTriplet()) // skip-note ride figure
                return beat ? 0.76f : (eighth && ((step / g.perBeat) & 1) == 1) ? 0.62f : 0.0f;
            return beat ? 0.78f : eighth ? 0.52f : g.sub(step) == 3 ? 0.58f : 0.0f;
        case KeeperOffBeats:           return eighth ? 0.82f : 0.0f;
        case KeeperBroken:
        {
            if (g.isTriplet())
                return eighth ? 0.70f : (beat && ((step / g.perBeat) & 1) == 0) ? 0.78f : 0.0f;
            const int s = step & 15;
            return (s == 0 || s == 8) ? 0.80f : (s == 3 || s == 6 || s == 11 || s == 14) ? 0.66f : 0.0f;
        }
        default: return 0.0f;
    }
}

void buildKeeperRhythm(const Performance& p, int patternBar, PatternBar& out) noexcept
{
    const Grid& g = p.grid;
    const auto& session = p.ctx.session;
    int pattern = std::clamp(session.timekeeperPattern, 0, kNumTimekeeperPatterns - 1);
    // A style that leaves the time to a swirl or a roll says nothing about other ways to keep it.
    const bool unsaid = pattern == KeeperStyle && p.style.session.brushes
                     && (!p.onSnare() || (p.style.session.swirl > 0.0f && p.swirl <= 0.0f));
    if (unsaid)
        pattern = p.focus == TimekeeperFocus::Cymbals && g.isTriplet() ? KeeperGallop : KeeperEighths;

    std::array<float, kMaxSteps> score{};
    std::array<bool, kMaxSteps> taken{};
    int count = 0, optional = 0;
    // Programmed hats at half-time run through at one strength.
    const bool even = p.feel == TempoFeel::HalfTime && p.style.session.looseness <= 0.5f;
    const auto time = even ? std::array<float, 3>{ 0.94f, 0.94f, 0.94f } : p.style.session.time;
    int budget = 0;

    if (pattern == KeeperStyle)
    {
        // Players keep to eighths or go to sixteenths, they do not sprinkle them. Near the change
        // a single pickup may show up, and past it a take leaves out one or two. Programmed parts
        // that hang on the offbeats have more holes: the beats join first, then the sixteenths.
        const float busyFrom  = busyHatsFrom(p.style, p.drummer);
        const bool  busy      = p.complexity >= busyFrom;
        const bool  beatsLead = p.style.ostinatoWeights[0] >= 0.85f;
        for (int st = 0; st < g.steps; ++st)
        {
            const auto i = static_cast<size_t>(st);
            const float w = p.style.ostinatoWeights[i];
            // Beats and eighths the style is less sure about join once the part is not bare any more.
            const bool joins = w >= 0.50f && p.complexity >= 0.30f
                            && (g.onEighth(st) || (g.onBeat(st) && (beatsLead || !out.mainSnare[i])));
            if (w >= 0.85f || joins)
            {
                taken[i] = true;
                ++count;
            }
            else if (w > 0.05f)
            {
                if (busy)
                    score[i] = mix(0.50f, 1.0f, seeded(session.grooveSeed, patternBar & 1, st, 0x7EE7u));
                else if (!g.onBeat(st))
                    score[i] = w * mix(0.90f, 1.10f, seeded(session.grooveSeed, 0, st, 0x7EE7u));
                if (w >= 0.25f)
                    ++optional;
            }
        }
        const int left = static_cast<int>(std::lround((beatsLead ? 2.0f : 6.0f) * (1.0f - ramp(p.complexity, busyFrom, busyFrom + 0.35f))));
        const int extra = busy ? std::max(0, optional - left)
                        : (optional > 0 && !g.isTriplet() && p.complexity >= busyFrom - 0.15f) ? 1 : 0;
        budget = count + extra;
    }
    else
    {
        for (int st = 0; st < g.steps; ++st)
        {
            const auto i = static_cast<size_t>(st);
            if (keeperPatternLevel(pattern, g, st) > 0.0f)
            {
                taken[i] = true;
                ++count;
            }
            else if (!g.onBeat(st) && pattern != KeeperQuarters && pattern != KeeperOffBeats)
            {
                score[i] = mix(0.40f, 1.0f, seeded(session.grooveSeed, patternBar & 1, st, 0x7EE8u))
                         * (g.sub(st) == 3 ? 1.0f : 0.8f);
            }
        }
        // Tom grooves fill up with sixteenths as they get busier; hats and cymbals barely do.
        const float extra = p.focus == TimekeeperFocus::Toms ? 6.0f * ramp(p.complexity, 0.40f, 1.0f)
                                                             : 3.0f * ramp(p.complexity, 0.70f, 1.0f);
        budget = count + static_cast<int>(std::lround(extra));
    }
    takeStrongest(score, g.steps, budget, 0.05f, taken, count, kAnywhere);

    int hits = 0;
    for (int st = 0; st < g.steps; ++st)
        hits += taken[static_cast<size_t>(st)] ? 1 : 0;
    // Dense sixteenths at speed are played with both hands, so the snare hand leaves the hat.
    const bool twoHanded = !g.isTriplet() && hits >= 12 && p.feltBpm > 96.0;
    const bool backbeat  = styleHasBackbeat(p.style, g);

    for (int st = 0; st < g.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        if (!taken[i] || (twoHanded && out.mainSnare[i]))
            continue;
        if (p.onSnare())
        {
            // Time on the snare itself: the taps stay under the backbeat, but where there is none
            // they are the groove. Another stroke at the same moment takes their place.
            if (out.snare[i] > 0.0f)
                continue;
            if (pattern != KeeperStyle && !unsaid)
                out.keeper[i].level = 0.80f * std::max(keeperPatternLevel(pattern, g, st), 0.08f);
            else if (!backbeat)
                out.keeper[i].level = !g.onBeat(st) ? 0.36f : ((st / g.perBeat) & 1) == 1 ? 0.58f : 0.46f;
            else
                out.keeper[i].level = g.onBeat(st) ? 0.17f : g.onEighth(st) ? 0.14f : g.sub(st) == 3 ? 0.13f : 0.01f;
            // Strokes that lean in one after the other as a rolling part gets busier.
            const float lean = p.style.snareWeights[i];
            if (p.rolls() && pattern == KeeperStyle && lean >= 0.30f)
                out.keeper[i].level = std::max(out.keeper[i].level, 0.78f * ramp(p.complexity, 0.95f - lean, 1.15f - lean));
            continue;
        }
        float level = keeperPatternLevel(pattern, g, st);
        if (pattern == KeeperStyle)
        {
            // The beat leads, unless the style leaves it out: then the hits between beats do.
            const bool offBeatLeads = p.style.ostinatoWeights[static_cast<size_t>(st - g.sub(st))] < 0.85f;
            const bool sure = p.style.ostinatoWeights[i] >= 0.85f;
            level = sure && (g.onBeat(st) || offBeatLeads) ? time[0]
                  : g.onBeat(st) || g.onEighth(st)
                        ? (p.style.ostinatoWeights[i] >= 0.50f ? time[1] : 0.5f * (time[1] + time[2]))
                        : time[2];
        }
        else // a chosen pattern has its own accents, played with the style's touch
        {
            level = std::max(level > 0.0f ? level + time[0] - 0.80f : time[2] - 0.06f, 0.10f);
        }
        if (pattern != KeeperEighthsOffBeat && (out.mainSnare[i] || out.kick[i] > 0.75f))
            level += 0.06f;
        out.keeper[i].level = level;
    }
}

void orchestrateKeeper(const Performance& p, int patternBar, PatternBar& out) noexcept
{
    const Grid& g = p.grid;
    const auto& session = p.ctx.session;
    const auto& section = sectionProfile(p.ctx.sectionIndex);
    const int art = std::clamp(session.timekeeperArticulation, 0, 4);
    const DrumPiece preferred = section.useChorusOstinato ? p.style.chorusOstinatoPiece
                                                          : p.style.primaryOstinatoPiece;

    int openedInHalf = -1; // half-bar that already has an occasional open hat
    for (int st = 0; st < g.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        KeeperHit& hit = out.keeper[i];
        if (hit.level <= 0.0f)
            continue;

        if (p.onSnare())
        {
            const bool sweeps = p.brushes && (art == 2 || (art == 3 && g.onBeat(st)));
            hit.piece = sweeps ? DrumPiece::BrushSweep
                      : art == 4 ? (p.brushes ? DrumPiece::SnareRimshot : DrumPiece::SnareSidestick)
                                 : DrumPiece::Snare;
            if (sweeps) // across the head until the next stroke is due
            {
                int next = st + 1;
                while (next < g.steps && out.keeper[static_cast<size_t>(next)].level <= 0.0f && out.snare[static_cast<size_t>(next)] <= 0.0f)
                    ++next;
                hit.beats = std::min(0.95f * static_cast<float>(next - st) / static_cast<float>(g.perBeat), 0.95f);
                hit.level = std::max(hit.level, 0.40f);
            }
            continue;
        }

        if (p.focus == TimekeeperFocus::Toms)
        {
            hit.piece = art == 2 ? DrumPiece::TomLow
                      : art == 3 ? DrumPiece::TomMid
                      : (art == 4 && !g.onBeat(st)) ? DrumPiece::TomMid
                                                    : DrumPiece::TomFloor;
            continue;
        }

        if (p.focus == TimekeeperFocus::Cymbals)
        {
            if (art == 0)
            {
                // Where hats open up, a crash takes over in the end, in quarters: it rings on.
                const bool crashy = preferred == DrumPiece::Crash1 || preferred == DrumPiece::Crash2
                                 || p.intensity >= std::max(0.84f, opensAt(p.style, p.drummer));
                if (crashy)
                {
                    hit.piece = DrumPiece::Crash2;
                    if (session.timekeeperPattern == KeeperStyle && !g.onBeat(st))
                        hit.level = 0.0f;
                }
                else
                {
                    hit.piece = preferred == DrumPiece::RideBell && g.onBeat(st) ? DrumPiece::RideBell : DrumPiece::Ride;
                }
            }
            else
            {
                hit.piece = art == 1 ? DrumPiece::Ride : art == 2 ? DrumPiece::RideBell
                          : art == 3 ? DrumPiece::Crash1 : DrumPiece::Crash2;
            }
            if (g.onEighth(st) && (hit.piece == DrumPiece::Ride || hit.piece == DrumPiece::RideBell))
                hit.level = std::max(hit.level + p.style.session.timeRide - p.style.session.time[1], 0.10f);
            continue;
        }

        // Hi-hat
        if (art == 1) { hit.piece = DrumPiece::HiHatClosed; continue; }
        if (art == 2) { hit.piece = DrumPiece::HiHatOpen;   continue; }
        if (art == 4) { hit.piece = DrumPiece::HiHatPedal;  continue; }
        if (art == 3)
        {
            const bool bark = g.onEighth(st) && ((st / g.perBeat) & 1) == 1;
            hit.piece = bark ? DrumPiece::HiHatOpen : DrumPiece::HiHatClosed;
            if (bark)
                hit.level = std::max(hit.level, 0.78f);
            continue;
        }

        const bool looseThroughout = p.intensity >= opensAt(p.style, p.drummer)
            || (preferred == DrumPiece::HiHatOpen && p.intensity > 0.45f);
        if (looseThroughout)
        {
            hit.piece = DrumPiece::HiHatOpen;
            if (g.onEighth(st))
                hit.level += p.style.session.timeOpen - p.style.session.time[1];
            continue;
        }

        hit.piece = DrumPiece::HiHatClosed;
        const float openWeight = p.style.openHatWeights[i];
        const int half = st / (g.steps / 2);
        if (openWeight >= 0.80f && p.intensity > 0.15f)
        {
            hit.piece = DrumPiece::HiHatOpen;
        }
        else if (openWeight > 0.01f && !out.mainSnare[i] && openedInHalf != half)
        {
            const float chance = openWeight * (0.15f + 0.95f * p.intensity) + section.openHatBoost * 0.35f;
            if (seeded(session.grooveSeed, patternBar & 1, st, 0x09E4u) < chance)
            {
                hit.piece = DrumPiece::HiHatOpen;
                hit.level = std::max(hit.level, 0.72f);
                openedInHalf = half;
            }
        }
    }
}

void buildFoot(const Performance& p, PatternBar& out) noexcept
{
    if (p.focus == TimekeeperFocus::HiHat)
        return;
    const Grid& g = p.grid;
    auto backbeat = [&](int st) noexcept { return g.onBeat(st) && ((st / g.perBeat) & 1) == 1; };
    auto wanted   = [&](int st) noexcept { return p.style.footHatWeights[static_cast<size_t>(st)] >= 0.85f; };
    // Two and four, unless the style has a place of its own for it.
    bool own = false;
    for (int st = 0; st < g.steps; ++st)
        own = own || (wanted(st) && !backbeat(st));
    for (int st = 0; st < g.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        if (own ? wanted(st) : backbeat(st))
            out.foot[i] = p.swirl > 0.0f ? 0.78f : 0.62f;
        else if (!own && g.onBeat(st) && p.intensity > 0.72f && p.swirl <= 0.0f)
            out.foot[i] = 0.50f;
    }
}

// Where the stirring hand leans in, most wanted first: it answers the kick on one and the swung
// offbeats that lead into three and one, then joins every pulse as the part gets busier.
void buildPushes(const Performance& p, PatternBar& out) noexcept
{
    const float strength = ramp(p.intensity, 0.10f, 0.35f);
    if (p.swirl <= 0.0f || strength <= 0.0f)
        return;
    struct Push { int beat; bool offbeat; float weight; };
    static constexpr std::array<Push, 6> kPushes = {{
        { 0, false, 1.00f }, { 1, true, 0.92f }, { 3, true, 0.92f }, { 2, false, 0.84f }, { 0, true, 0.72f }, { 2, true, 0.72f }
    }};
    const int count = 2 + static_cast<int>(std::lround(4.0f * p.complexity));
    for (int k = 0; k < std::min(count, static_cast<int>(kPushes.size())); ++k)
    {
        const Push& push = kPushes[static_cast<size_t>(k)];
        out.push[static_cast<size_t>(push.beat * p.grid.perBeat + (push.offbeat ? 2 : 0))] = push.weight * strength;
    }
}

// At its simplest a swirl says it all. As the part grows, a tap and the foot join on the last
// backbeat and the kick in every other bar, then all of them play.
void leaveRoomForSwirl(const Performance& p, int patternBar, PatternBar& out) noexcept
{
    constexpr float kBare = 0.12f, kFull = 0.33f;
    if (p.complexity >= kFull)
        return;
    int last = -1;
    for (int st = 0; st < p.grid.steps; ++st)
        if (out.mainSnare[static_cast<size_t>(st)])
            last = st;
    const bool bare = p.complexity < kBare;
    for (int st = 0; st < p.grid.steps; ++st)
    {
        const auto i = static_cast<size_t>(st);
        if (bare || (patternBar & 1) == 1)
            out.kick[i] = 0.0f;
        if (!bare && st == last)
            continue;
        out.snare[i]     = 0.0f;
        out.mainSnare[i] = false;
        out.foot[i]      = 0.0f;
    }
}

PatternBar buildPattern(const Performance& p, int patternBar) noexcept
{
    PatternBar out{};
    const auto& session = p.ctx.session;
    const int index = std::clamp(session.kickSnarePattern, 0, kNumKickSnarePatterns - 1);
    const PatternRole& role = kPatternRoles[static_cast<size_t>(index)];

    if (session.manualPattern)
    {
        buildManual(p, patternBar, out);
    }
    else
    {
        buildSnare(p, role, patternBar, out);
        buildKick(p, role, patternBar, out);
        if (role.snare == SnareRole::Backbeat && index > 0 && styleHasBackbeat(p.style, p.grid))
            addSnareSyncopation(p, patternBar, out);
    }
    buildGhosts(p, patternBar, out);
    buildKeeperRhythm(p, patternBar, out);
    orchestrateKeeper(p, patternBar, out);
    buildFoot(p, out);
    buildPushes(p, out);
    if (p.swirl > 0.0f && !session.manualPattern && role.snare == SnareRole::Backbeat && styleHasBackbeat(p.style, p.grid))
        leaveRoomForSwirl(p, patternBar, out);
    return out;
}

// ---------------------------------------------------------------------------
// Event output
// ---------------------------------------------------------------------------
class Writer
{
public:
    Writer(const Performance& p, ComposedBar& bar) noexcept
        : p_(p), bar_(bar),
          stepBeats_(bar.barLengthBeats / static_cast<double>(std::max(1, bar.subdivisions))) {}

    // `level` is the musical weight of the hit [0..1]; intensity turns it into velocity.
    DrumEvent make(DrumPiece piece, int step, float level, EventLayer layer, double stepOffset = 0.0) const noexcept
    {
        DrumEvent ev{};
        ev.beatPosition = (static_cast<double>(step) + stepOffset) * stepBeats_;
        ev.playedBeat   = ev.beatPosition;
        ev.piece        = piece;
        ev.limb         = piece == DrumPiece::Kick ? Limb::RightFoot
                        : piece == DrumPiece::HiHatPedal ? Limb::LeftFoot : Limb::RightHand;
        ev.layer        = layer;
        ev.stepIndex    = static_cast<uint8_t>(step);
        // Brushes weigh nothing: the whole kit is played more softly around them, most of all while
        // one of them stirs. When both of them play, the bass drum has to carry the beat.
        const float force = intensityAt(ev.beatPosition);
        ev.velocity = std::clamp((0.16f + 0.84f * unit(contrast(level))) * drive(piece, force) * p_.style.session.force, 0.04f, 1.0f);
        return ev;
    }

    // A hit somebody played. What counts is how loud it is within its fill: the loudest one weighs
    // as much as the accents of a fill that is made up.
    DrumEvent makeRecorded(const RecordedFill& fill, const RecordedNote& note, int step, double stepOffset) const noexcept
    {
        DrumEvent ev = make(note.piece, step, note.velocity / fill.loudest, EventLayer::Fill, stepOffset);
        ev.asPlayed  = true;
        return ev;
    }

    void add(DrumPiece piece, int step, float level, EventLayer layer, double stepOffset = 0.0) noexcept
    {
        bar_.add(make(piece, step, level, layer, stepOffset));
    }

    void addGroove(DrumPiece piece, int step, float level, bool anchor = false, float lengthBeats = 0.0f,
                   bool asPlayed = false) noexcept
    {
        DrumEvent ev   = make(piece, step, level, EventLayer::Groove);
        ev.anchor      = anchor;
        ev.asPlayed    = asPlayed;
        ev.lengthBeats = lengthBeats;
        if (pieceToFamily(piece) == DrumFamily::Snare)
            ev.keepHand = p_.snareHand(step, ev.limb);
        bar_.add(ev);
    }

    // The hand that does not keep time goes round on the snare for the whole bar and leans into
    // some of the beats. fitSwirls() lifts it off wherever it has to play something else.
    void addSwirl() noexcept
    {
        DrumEvent ev{};
        ev.piece       = DrumPiece::BrushSwirl;
        ev.limb        = p_.other;
        ev.keepHand    = true;
        ev.velocity    = swirlVelocity(0.5 * bar_.barLengthBeats);
        ev.lengthBeats = static_cast<float>(bar_.barLengthBeats);
        if (ev.velocity >= 0.02f)
            bar_.add(ev);
    }

    void addPush(int step, float weight) noexcept
    {
        DrumEvent ev   = make(DrumPiece::BrushSweep, step, 0.0f, EventLayer::Groove);
        ev.limb        = p_.other;
        ev.keepHand    = true;
        ev.velocity    = 0.66f * weight * swirlVelocity(ev.beatPosition);
        ev.lengthBeats = 0.65f;
        if (ev.velocity >= 0.02f)
            bar_.add(ev);
    }

    float intensityAt(double beat) const noexcept
    {
        const auto& state = p_.ctx.session.bar;
        if (state.glideTarget < 0.0f)
            return p_.intensity;
        const float t = unit(static_cast<float>((beat - state.glideStartBeat) / std::max(0.25, state.glideBeats)));
        return mix(p_.intensity, state.glideTarget, t * t);
    }

private:
    float swirlVelocity(double beat) const noexcept { return unit(p_.swirl * intensityAt(beat)); }

    float drive(DrumPiece piece, float force) const noexcept
    {
        return p_.swirl > 0.0f ? 0.38f + 0.47f * force
             : p_.brushes      ? (piece == DrumPiece::Kick ? 0.37f + 0.62f * force : 0.36f + 0.57f * force)
                               : 0.48f + 0.52f * force;
    }

    // 0 = every hit alike, 1 = as written, 2 = twice the difference.
    float dynamics() const noexcept
    {
        return std::clamp(p_.ctx.feel.dynamics * (1.0f + 0.6f * (p_.drummer.dynamicRange - 0.72f)), 0.0f, 2.0f);
    }

    // Dynamics and the drummer's touch widen or narrow the gap between accents and the hits around
    // them. Ghost notes stay ghost notes: they only move a little.
    float contrast(float level) const noexcept
    {
        constexpr float kPivot = 0.76f, kGhost = 0.28f;
        const float amount = dynamics();
        if (level < kGhost)
            return level * (1.25f - 0.25f * amount);
        return std::max(kGhost, kPivot + (level - kPivot) * amount);
    }

    const Performance& p_;
    ComposedBar&       bar_;
    double             stepBeats_;
};

// ---------------------------------------------------------------------------
// Fills
// ---------------------------------------------------------------------------
enum class FillShape : uint8_t { Run, Roll, Linear, Break };

FillShape chooseFillShape(const Performance& p, const SessionFill& fill, bool toms, bool kick) noexcept
{
    float run = 0.4f, roll = 0.2f, linear = 0.3f, brk = 0.1f;
    switch (p.style.fillVocabulary)
    {
        case FillVocabulary::TomCascade:         run = 0.62f; roll = 0.14f; linear = 0.14f; brk = 0.10f; break;
        case FillVocabulary::SnareRoll:          run = 0.34f; roll = 0.40f; linear = 0.14f; brk = 0.12f; break;
        case FillVocabulary::LinearGroove:       run = 0.22f; roll = 0.10f; linear = 0.56f; brk = 0.12f; break;
        case FillVocabulary::SyncopatedKickHand: run = 0.16f; roll = 0.14f; linear = 0.48f; brk = 0.22f; break;
        case FillVocabulary::JazzComping:        run = 0.30f; roll = 0.18f; linear = 0.46f; brk = 0.06f; break;
        case FillVocabulary::LatinCascara:       run = 0.48f; roll = 0.16f; linear = 0.30f; brk = 0.06f; break;
        case FillVocabulary::PunkDrive:          run = 0.56f; roll = 0.28f; linear = 0.06f; brk = 0.10f; break;
    }
    linear = std::max(0.0f, linear + 0.35f * (p.drummer.fillSyncopation - 0.5f));
    roll *= std::clamp(1.8f - 2.0f * p.style.session.fillToms, 0.2f, 1.6f);
    if (fill.importance < 0.6f || fill.endStep - fill.startStep < p.grid.perBeat * 2)
        brk = 0.0f; // stopping the band needs room and a reason
    if (!toms) { roll += run; run = 0.0f; }
    if (!kick) { roll += linear; linear = 0.0f; }

    float r = seeded(fill.seed, 1, 0, 0xF111u) * (run + roll + linear + brk);
    if ((r -= run) < 0.0f)    return FillShape::Run;
    if ((r -= roll) < 0.0f)   return FillShape::Roll;
    if ((r -= linear) < 0.0f) return FillShape::Linear;
    return brk > 0.0f ? FillShape::Break : FillShape::Roll;
}

// Which subdivisions of one beat sound at density level 0 (one hit) .. 3 (all of them).
uint32_t fillCell(const Grid& g, int level, uint32_t seed, int beat) noexcept
{
    if (g.isTriplet())
        return level <= 0 ? 0b001u : level == 1 ? 0b101u : 0b111u;
    if (level <= 0) return 0b0001u;
    if (level == 1) return 0b0101u;
    if (level >= 3) return 0b1111u;
    static constexpr std::array<uint32_t, 3> kThree = { 0b1101u, 0b0111u, 0b1011u };
    return kThree[static_cast<size_t>(seeded(seed, beat, 1, 0xF112u) * 2.999f)];
}

// The main snares on either side of a fill (step -1 = none in this bar).
struct Backbeats
{
    int       before = -1;
    int       after  = -1;
    DrumPiece piece  = DrumPiece::Snare;
};

void addFill(const Performance& p, const SessionFill& fill, const Backbeats& backbeats, Writer& out, ComposedBar& bar) noexcept
{
    const Grid& g = p.grid;
    const int start = std::clamp(fill.startStep, 0, g.steps);
    const int end   = std::clamp(fill.endStep, start, g.steps);
    const int length = end - start;
    if (!fill.active || length <= 0)
        return;

    const bool snare = familyOn(p.ctx, DrumFamily::Snare);
    const bool toms  = familyOn(p.ctx, DrumFamily::Tom);
    const bool kick  = familyOn(p.ctx, DrumFamily::Kick);
    const bool hat   = familyOn(p.ctx, DrumFamily::HiHat);
    const bool cym   = familyOn(p.ctx, DrumFamily::Cymbal);
    if (!snare && !toms && !kick && !hat && !cym)
        return;
    // Something for the hands when neither snare nor toms are in the kit.
    const DrumPiece spare = hat ? DrumPiece::HiHatClosed : cym ? DrumPiece::Ride : DrumPiece::Kick;
    const DrumPiece drum  = snare ? DrumPiece::Snare : toms ? DrumPiece::TomFloor : spare;

    const FillShape shape = chooseFillShape(p, fill, toms, kick);

    // Busier with complexity and phrase weight, calmer once the tempo leaves the style's range.
    const float tooFast = ramp(static_cast<float>(p.feltBpm), p.style.tempoMaxBpm * 0.85f, p.style.tempoMaxBpm * 1.45f);
    const float density = unit(0.48f + 0.42f * fill.complexity + 0.14f * (fill.importance - 0.5f)
                             + 0.20f * (p.drummer.fillBusyness - 0.55f) - 0.62f * tooFast
                             - (p.swirl > 0.0f ? 0.22f : 0.0f)); // the swirl stops for it, so it stays short of words
    const float touch   = p.swirl > 0.0f ? 0.78f : 1.0f;

    // 1. Rhythm
    std::array<bool, kMaxSteps> hit{};
    int level = 0;
    const int firstBeat = start / g.perBeat;
    const int lastBeat  = (end - 1) / g.perBeat;
    for (int beat = firstBeat; beat <= lastBeat; ++beat)
    {
        const float wobble = (seeded(fill.seed, beat, 0, 0xF113u) - 0.5f) * 1.1f;
        const int wanted = std::clamp(static_cast<int>(std::floor(density * 4.0f + wobble)), 0, 3);
        level = (shape == FillShape::Linear) ? wanted : std::max(level, wanted); // runs and rolls build up
        const uint32_t cell = fillCell(g, level, fill.seed, beat);
        for (int s = 0; s < g.perBeat; ++s)
        {
            const int st = beat * g.perBeat + s;
            if (st >= start && st < end && ((cell >> s) & 1u) != 0u)
                hit[static_cast<size_t>(st)] = true;
        }
    }
    hit[static_cast<size_t>(start)] = true;
    if (density > 0.34f && length > 1)
        hit[static_cast<size_t>(end - (g.isTriplet() || density > 0.55f ? 1 : 2))] = true;

    if (shape == FillShape::Break)
    {
        // One or two hits together, silence, then a pickup out of it.
        const int pickup = end - g.perBeat;
        const int second = start + (seeded(fill.seed, 2, 0, 0xF114u) < 0.5f ? g.perBeat - 1 : g.perBeat);
        for (int st = start; st < pickup; ++st)
            hit[static_cast<size_t>(st)] = st == start || (density > 0.45f && st == second && st + 1 < pickup);
    }

    // 2. Orchestration
    static constexpr std::array<std::array<DrumPiece, 4>, 6> kPaths = {{ // from snare to toms
        {{ DrumPiece::Snare,   DrumPiece::Snare,    DrumPiece::Snare,    DrumPiece::TomFloor }},
        {{ DrumPiece::Snare,   DrumPiece::Snare,    DrumPiece::TomMid,   DrumPiece::TomFloor }},
        {{ DrumPiece::Snare,   DrumPiece::TomFloor, DrumPiece::Snare,    DrumPiece::TomFloor }},
        {{ DrumPiece::Snare,   DrumPiece::TomHigh,  DrumPiece::TomMid,   DrumPiece::TomFloor }},
        {{ DrumPiece::Snare,   DrumPiece::TomHigh,  DrumPiece::TomFloor, DrumPiece::TomFloor }},
        {{ DrumPiece::TomHigh, DrumPiece::TomMid,   DrumPiece::TomLow,   DrumPiece::TomFloor }},
    }};
    const float onToms = unit(seeded(fill.seed, 3, 0, 0xF115u) + 1.2f * (p.style.session.fillToms - 0.45f));
    const auto& path = kPaths[static_cast<size_t>(onToms * 5.999f)];
    // Move to the next drum per beat in long fills, per eighth in short ones: hands need the time.
    const int group  = (length > g.perBeat * 2 || p.feltBpm > 150.0) ? g.perBeat : std::max(2, g.perBeat / 2);
    const int groups = std::max(1, (length + group - 1) / group);
    const int onlyStop = static_cast<int>(seeded(fill.seed, 8, 0, 0xF11Bu) * 3.999f); // fills too short to travel
    // The hand that plays the backbeats needs time to get away from the snare and back. Where it
    // has none the fill stays on the snare, or a backbeat would have to go.
    const Limb   snareHand = p.onSnare() ? p.lead : p.other;
    const double stepSec   = 60.0 / (p.ctx.bpm * g.perBeat);
    auto withinReach = [&](DrumPiece piece, int step) noexcept {
        const double away = LimbSimulator::requiredLimbIntervalSec(backbeats.piece, piece, snareHand, p.drummer);
        const double back = LimbSimulator::requiredLimbIntervalSec(piece, backbeats.piece, snareHand, p.drummer);
        return (backbeats.before < 0 || (step - backbeats.before) * stepSec >= away)
            && (backbeats.after < 0 || (backbeats.after - step) * stepSec >= back);
    };
    auto pathPiece = [&](int step) noexcept {
        const int idx = (step - start) / group;
        const int pos = groups <= 1 ? onlyStop : (idx * 3 + (groups - 1) / 2) / (groups - 1);
        DrumPiece piece = path[static_cast<size_t>(std::clamp(pos, 0, 3))];
        if (!withinReach(piece, step))
            piece = DrumPiece::Snare;
        if (pieceToFamily(piece) == DrumFamily::Tom && !toms) piece = drum;
        if (pieceToFamily(piece) == DrumFamily::Snare && !snare) piece = drum;
        return piece;
    };

    const int  linearGroup = seeded(fill.seed, 4, 0, 0xF116u) < 0.5f ? 3 : 4;
    const bool doubleKick  = linearGroup == 4 && p.feltBpm < 132.0 && seeded(fill.seed, 5, 0, 0xF117u) < 0.5f;
    const bool weighty     = p.style.fillVocabulary == FillVocabulary::TomCascade
                          || p.style.fillVocabulary == FillVocabulary::PunkDrive;
    const bool rollEndsOnToms = toms && seeded(fill.seed, 6, 0, 0xF118u) < 0.42f;
    // Linear figures go round the snare, the hi-hat and the kick as often as they take in the toms.
    const bool overHat = hat && p.swirl <= 0.0f && seeded(fill.seed, 9, 0, 0xF11Cu) < 0.75f;

    int played = 0;
    for (int st = start; st < end; ++st)
    {
        if (!hit[static_cast<size_t>(st)])
            continue;
        const float progress = length <= 1 ? 1.0f : static_cast<float>(st - start) / static_cast<float>(length - 1);
        const bool beat = g.onBeat(st);
        float weight = 0.86f + 0.10f * progress + (beat || st == start ? 0.10f : 0.0f);
        DrumPiece piece = drum;

        switch (shape)
        {
            case FillShape::Run:
                piece = pathPiece(st);
                break;

            case FillShape::Roll:
                weight = beat || progress > 0.85f ? 0.86f + 0.14f * progress : 0.54f + 0.40f * progress;
                if (rollEndsOnToms && end - st <= g.perBeat / 2 && withinReach(DrumPiece::TomFloor, st))
                    piece = DrumPiece::TomFloor;
                break;

            case FillShape::Linear:
            {
                const int pos = played % linearGroup;
                const bool foot = kick && (pos == linearGroup - 1 || (doubleKick && pos == linearGroup - 2));
                piece = foot ? DrumPiece::Kick : pos == 0 ? drum : pos == 1 && overHat ? DrumPiece::HiHatClosed : pathPiece(st);
                break;
            }

            case FillShape::Break:
                if (st < end - g.perBeat)
                {
                    weight = 0.96f;
                    if (kick && drum != DrumPiece::Kick)
                        out.add(DrumPiece::Kick, st, 0.94f, EventLayer::Fill);
                }
                else
                {
                    piece = pathPiece(st);
                }
                break;
        }
        ++played;
        weight *= touch;
        out.add(piece, st, weight, EventLayer::Fill);

        // The foot under the beats gives runs and rolls their weight, in the styles that have any
        // (docs/fill_targets.json: the kick takes a ninth of the notes of recorded fills).
        const bool footBeat = beat && kick && weighty && p.intensity > 0.45f && piece != DrumPiece::Kick
                           && (shape == FillShape::Run || shape == FillShape::Roll);
        if (footBeat)
            out.add(DrumPiece::Kick, st, 0.80f, EventLayer::Fill);

        // Grace note from the other hand on the opening accent.
        const bool canFlam = st == start && length >= g.perBeat && piece != DrumPiece::Kick && p.feltBpm < 150.0;
        if (canFlam && seeded(fill.seed, 7, 0, 0xF119u) < p.drummer.flamTendency * 0.6f)
        {
            DrumEvent grace = out.make(piece, st, 0.12f, EventLayer::Fill);
            grace.flam = true;
            bar.add(grace);
        }

        // Thirty-second doubles, only when there is time to play them.
        const bool ornament = density > 0.84f && !g.isTriplet() && p.feltBpm < 118.0 && !beat && st + 1 < end
                           && g.sub(st) == 2 && piece != DrumPiece::Kick
                           && seeded(fill.seed, st, 0, 0xF11Au) < 0.6f;
        if (ornament)
            out.add(piece, st, weight * 0.7f, EventLayer::Fill, 0.5);
    }
}

// The recording a fill plays.
const RecordedFill& recordingOf(const StyleModel& style, const SessionFill& fill) noexcept
{
    return style.recordedFills->fills[static_cast<size_t>(fill.recording)];
}

// Beat of the bar a recorded fill starts on: it always ends where the fill window does.
double recordedStart(const Performance& p, const SessionFill& fill) noexcept
{
    const RecordedFill& played = recordingOf(p.style, fill);
    return static_cast<double>(fill.endStep) / p.grid.perBeat - static_cast<double>(played.beats);
}

// Whether `fill` takes the place of the groove at `step`. The foot on the hi-hat keeps time through a
// recorded one, unless the recording has it already.
bool silences(const Performance& p, const SessionFill& fill, int step, bool hatFoot) noexcept
{
    if (!fill.active || step < fill.startStep || step >= fill.endStep)
        return false;
    if (fill.recording < 0)
        return true;
    return (!hatFoot || recordingOf(p.style, fill).hatFoot)
        && static_cast<double>(step) / p.grid.perBeat >= recordedStart(p, fill) - 0.13;
}

void addRecordedFill(const Performance& p, const SessionFill& fill, Writer& out, ComposedBar& bar) noexcept
{
    const Grid& g = p.grid;
    const RecordedFill& played = recordingOf(p.style, fill);
    const auto&         notes  = p.style.recordedFills->notes;
    const double start = recordedStart(p, fill);
    // A fill can lose its beginning to the cymbal the last one ended on, or be joined on a later beat.
    const bool   cut   = static_cast<double>(fill.startStep) / g.perBeat > start + 0.01;
    const double from  = cut ? static_cast<double>(fill.startStep) / g.perBeat - 0.05 : 0.0;
    // Swung eighths have their own idea of where the sixteenths go (thinForSwing), so there the
    // fill keeps to the grid.
    const bool   snap  = !g.isTriplet() && p.ctx.feel.swingGrid == SwingGrid::Eighth && p.ctx.feel.swing >= kSwingTripletStart;

    for (uint32_t i = 0; i < played.noteCount; ++i)
    {
        const RecordedNote& note = notes[played.firstNote + i];
        double beat = start + static_cast<double>(note.beat);
        if (beat < 0.0 && beat > -0.1)
            beat = 0.0; // a hair early is still the downbeat of this bar
        if (beat < from || !familyOn(p.ctx, pieceToFamily(note.piece)))
            continue;
        const double pos  = beat * g.perBeat;
        const int    step = std::min(static_cast<int>(std::lround(pos)), g.steps - 1);
        bar.add(out.makeRecorded(played, note, step, snap ? 0.0 : pos - step));
    }
}

void addPercussion(const Performance& p, Writer& out, ComposedBar& bar) noexcept
{
    const auto pattern = p.ctx.session.percussion;
    if (pattern == PercussionPattern::Off)
        return;
    const Grid& g = p.grid;
    for (int st = 0; st < g.steps; ++st)
    {
        const int beat = st / g.perBeat;
        const bool backbeat = g.onBeat(st) && (p.feel == TempoFeel::HalfTime ? beat == 2 : (beat & 1) == 1);
        float level = backbeat ? 0.82f : 0.0f;
        if (!backbeat && pattern == PercussionPattern::Eighths)
            level = g.onBeat(st) ? 0.46f : g.onEighth(st) ? 0.40f : 0.0f;
        else if (!backbeat && pattern == PercussionPattern::Sixteenths)
            level = g.onBeat(st) ? 0.48f : g.onEighth(st) ? 0.42f : 0.28f;
        if (level <= 0.0f)
            continue;
        DrumEvent ev = out.make(DrumPiece::AuxPerc, st, level, EventLayer::Groove);
        ev.overdub = true; // a second player: does not need one of the drummer's hands
        bar.add(ev);
    }
}

// Eighth swing leaves no room for all four sixteenths of a beat: past a moderate amount the
// second one becomes a triplet (FeelEngine) and the fourth merges into the swung eighth.
void thinForSwing(const Performance& p, ComposedBar& bar) noexcept
{
    const float swing = p.ctx.feel.swing;
    if (p.grid.isTriplet() || p.ctx.feel.swingGrid != SwingGrid::Eighth || swing < kSwingTripletStart)
        return;

    const double stepBeats = bar.barLengthBeats / 16.0;
    auto kickAt = [&](int step) noexcept {
        for (int i = 0; i < bar.count; ++i)
            if (bar.events[static_cast<size_t>(i)].piece == DrumPiece::Kick
                && bar.events[static_cast<size_t>(i)].stepIndex == step)
                return true;
        return false;
    };

    int kept = 0;
    for (int i = 0; i < bar.count; ++i)
    {
        DrumEvent ev = bar.events[static_cast<size_t>(i)];
        const int sub = ev.stepIndex & 3;
        const bool offGrid = std::abs(ev.beatPosition / stepBeats - static_cast<double>(ev.stepIndex)) > 0.01;
        bool keep = !offGrid && !(sub == 1 && swing >= kSwingTripletStop);
        if (keep && sub == 3)
        {
            keep = ev.piece == DrumPiece::Kick && !kickAt(ev.stepIndex - 1);
            if (keep)
            {
                ev.stepIndex    = static_cast<uint8_t>(ev.stepIndex - 1);
                ev.beatPosition = static_cast<double>(ev.stepIndex) * stepBeats;
                ev.playedBeat   = ev.beatPosition;
            }
        }
        if (keep)
            bar.events[static_cast<size_t>(kept++)] = ev;
    }
    bar.count = kept;
}

// How a made-up fill ends on the next downbeat. Into a new region that is always a crash; within
// one, some styles crash after every fill and others just carry on. Over a swirl nothing has to crash.
FillLanding drawnLanding(const CompositionContext& ctx, const StyleModel& style, const DrummerModel& drummer,
                         const SessionFill& fill, bool gentle) noexcept
{
    const float drive = SessionDrummer::intensity(ctx);
    const float crash = style.session.phraseCrash * mix(0.75f, 1.10f, drive) * mix(0.70f, 1.15f, unit(drummer.crashTendency))
                      * (fill.importance >= 0.70f ? 1.0f : 0.65f);
    const float r = seeded(fill.seed, 0, 2, 0xF102u);
    if (fill.importance >= 0.99f && !gentle && r < 0.75f * ramp(drive, 0.70f, 1.0f))
        return FillLanding::BothCrashes;
    if ((fill.importance >= 0.99f && !gentle) || r < crash)
        return FillLanding::Crash;
    const float r2 = seeded(fill.seed, 0, 3, 0xF103u);
    return r2 < 0.22f ? FillLanding::Ride : r2 < 0.55f ? FillLanding::LoudTimekeeper : FillLanding::None;
}

// Let `fill` play the last `beats` of a recording.
void playRecording(const Grid& g, int recording, float beats, SessionFill& fill) noexcept
{
    fill.recording = recording;
    fill.startStep = fill.endStep - std::clamp(static_cast<int>(std::ceil(beats * static_cast<float>(g.perBeat) - 0.01f)), 1, fill.endStep);
}

// Put one of the style's recorded fills in place of the one that is planned, or leave that alone if
// none is like it. `exact` = the length was chosen by hand.
void takeRecording(const CompositionContext& ctx, const StyleModel& style, const DrummerModel& drummer,
                   SessionFill& fill, bool exact) noexcept
{
    if (style.recordedFills == nullptr || ctx.session.brushes) // all of them were played with sticks
        return;
    const Grid g(style.subdivisions);
    RecordedFillRequest request;
    request.beats    = static_cast<float>(fill.endStep - fill.startStep) / static_cast<float>(g.perBeat);
    request.exact    = exact;
    request.room     = static_cast<float>(fill.endStep) / static_cast<float>(g.perBeat);
    // The same things make a fill busier that do so when it is made up (addFill).
    request.busy     = unit(fill.complexity + 0.33f * (fill.importance - 0.5f) + 0.48f * (drummer.fillBusyness - 0.55f));
    request.triplets = g.isTriplet();
    request.bpm      = ctx.bpm;
    const auto chosen = chooseRecordedFill(*style.recordedFills, request, seeded(fill.seed, 0, 1, 0xF10Au));
    if (chosen.fill >= 0)
        playRecording(g, chosen.fill, chosen.beats, fill);
}

Performance makePerformance(const CompositionContext& ctx, const StyleModel& style, const DrummerModel& drummer) noexcept
{
    const TempoFeel feel = SessionDrummer::resolveTempoFeel(ctx, style);
    const double feltBpm = feel == TempoFeel::HalfTime ? ctx.bpm * 0.5 : feel == TempoFeel::DoubleTime ? ctx.bpm * 2.0 : ctx.bpm;
    const Limb lead = leadHand(drummer);
    return Performance{
        ctx, style, drummer, Grid(style.subdivisions),
        SessionDrummer::complexity(ctx), SessionDrummer::intensity(ctx),
        feltBpm, feel, SessionDrummer::resolveTimekeeper(ctx, style, drummer),
        ctx.session.brushes, SessionDrummer::swirl(ctx, style),
        lead, lead == Limb::LeftHand ? Limb::RightHand : Limb::LeftHand,
        followTrack(ctx, style, drummer, ctx.barIndex - ctx.session.bar.barInRegion, ctx.session.bar.regionBars,
                    feel == TempoFeel::HalfTime ? 2 : 1),
        unit(ctx.followAmount)
    };
}
} // namespace

float SessionDrummer::complexity(const CompositionContext& ctx) noexcept
{
    return unit(ctx.complexity * sectionProfile(ctx.sectionIndex).densityScale);
}

float SessionDrummer::intensity(const CompositionContext& ctx) noexcept
{
    return unit(ctx.energy * sectionProfile(ctx.sectionIndex).velocityScale);
}

double SessionDrummer::autoHalfTimeBpm(const StyleModel& style) noexcept
{
    return static_cast<double>(style.session.halfTimeBpm);
}

TempoFeel SessionDrummer::resolveTempoFeel(const CompositionContext& ctx, const StyleModel& style) noexcept
{
    TempoFeel feel = ctx.session.tempoFeel;
    if (feel == TempoFeel::Auto)
        feel = ctx.bpm >= autoHalfTimeBpm(style) ? TempoFeel::HalfTime : TempoFeel::Normal;
    // Doubling a triplet grid would land beats between its steps.
    if (feel == TempoFeel::DoubleTime && style.subdivisions == 12)
        feel = TempoFeel::Normal;
    return feel;
}

float SessionDrummer::swirl(const CompositionContext& ctx, const StyleModel& style) noexcept
{
    if (!ctx.session.brushes)
        return 0.0f;
    const float amount = unit(ctx.session.swirl);
    return style.session.swirl * (amount <= 0.5f ? 2.0f * amount : 1.0f + 1.2f * (amount - 0.5f));
}

TimekeeperFocus SessionDrummer::resolveTimekeeper(const CompositionContext& ctx,
                                                  const StyleModel& style,
                                                  const DrummerModel& drummer) noexcept
{
    if (ctx.session.timekeeper != TimekeeperFocus::Auto)
        return ctx.session.timekeeper;
    const bool lifted = sectionProfile(ctx.sectionIndex).useChorusOstinato;
    const DrumPiece piece = lifted ? style.chorusOstinatoPiece : style.primaryOstinatoPiece;
    // Brushes keep time on the snare. Only a chorus takes them to the ride, where the style has one.
    if (ctx.session.brushes)
        return lifted && pieceToFamily(piece) == DrumFamily::Cymbal ? TimekeeperFocus::Cymbals : TimekeeperFocus::Snare;
    switch (pieceToFamily(piece))
    {
        case DrumFamily::Cymbal: return TimekeeperFocus::Cymbals;
        case DrumFamily::Tom:    return TimekeeperFocus::Toms;
        case DrumFamily::Snare:
            // Two sticks can roll like two brushes, but there is nothing in place of a swirl.
            if (style.session.swirl <= 0.0f)
                return TimekeeperFocus::Snare;
            break;
        default: break;
    }
    // Drummers who love their ride move there as soon as the part has some weight.
    return intensity(ctx) > 1.0f - drummer.rideTendency ? TimekeeperFocus::Cymbals : TimekeeperFocus::HiHat;
}

SessionFill SessionDrummer::planFill(const CompositionContext& ctx,
                                     const StyleModel& style,
                                     const DrummerModel& drummer,
                                     int barInRegion,
                                     int regionBars,
                                     int regionIndex,
                                     bool force) noexcept
{
    const Grid g(style.subdivisions);
    SessionFill fill{};
    fill.startStep = fill.endStep = g.steps;

    // How much the next downbeat matters, how long a fill into it may get, and how much
    // Fill Amount and Fill Complexity it takes to hear one there.
    struct Place { float importance, from, to, maxBeats, lengthCurve; };
    const int n = barInRegion + 1;
    const Place place = n >= regionBars ? Place{ 1.00f, 0.00f, 0.00f, 4.0f, 0.9f }
                      : n % 16 == 0     ? Place{ 1.00f, 0.00f, 0.02f, 4.0f, 0.9f }
                      : n % 8 == 0      ? Place{ 0.90f, 0.00f, 0.16f, 4.0f, 1.0f }
                      : n % 4 == 0      ? Place{ 0.72f, 0.22f, 0.42f, 3.5f, 1.35f }
                      : n % 2 == 0      ? Place{ 0.45f, 0.48f, 0.68f, 2.5f, 1.2f }
                                        : Place{ 0.25f, 0.70f, 0.90f, 2.0f, 2.3f };

    fill.seed = proceduralHash(ctx.session.fillSeed, static_cast<uint32_t>(regionIndex + 1),
                               static_cast<uint32_t>(barInRegion + 1), 0xF1115EEDu);
    const float amount = unit(ctx.session.fillAmount);
    const float needed = mix(place.from, place.to, seeded(fill.seed, 0, 0, 0xF100u));
    if (!force && (!ctx.session.autoFills || amount <= 0.0f || amount < needed))
        return fill;

    const float wanted = unit(ctx.fillIntensity);
    float beats = 0.0f;
    if (ctx.fillLengthBeats > 0)
    {
        beats = static_cast<float>(std::min(ctx.fillLengthBeats, 4));
    }
    else
    {
        const float longest = 0.5f + (place.maxBeats - 0.5f) * std::pow(wanted, place.lengthCurve);
        // Players use the room they have (docs/fill_targets.json): a fill drawn here is between three
        // quarters of the longest and the longest itself.
        beats = mix(longest * 0.75f, longest, seeded(fill.seed, 0, 1, 0xF101u));
    }
    const int length = std::clamp(static_cast<int>(std::lround(beats * static_cast<float>(g.perBeat))),
                                  std::max(1, g.perBeat / 2), g.steps);

    fill.active     = true;
    fill.startStep  = g.steps - length;
    fill.endStep    = g.steps;
    fill.complexity = wanted;
    fill.importance = force ? std::max(place.importance, 0.75f) : place.importance;

    fill.landing = fillLandingFor(ctx.session.fillEnd, drawnLanding(ctx, style, drummer, fill, swirl(ctx, style) > 0.0f));
    takeRecording(ctx, style, drummer, fill, ctx.fillLengthBeats > 0);
    if (!familyOn(ctx, DrumFamily::Cymbal) && fill.landing != FillLanding::None)
        fill.landing = FillLanding::LoudTimekeeper;
    return fill;
}

FillLanding SessionDrummer::fillLandingFor(FillEndPreset preset, FillLanding automatic) noexcept
{
    switch (preset)
    {
        case FillEndPreset::Nothing:        return FillLanding::None;
        case FillEndPreset::LoudTimekeeper: return FillLanding::LoudTimekeeper;
        case FillEndPreset::Ride:           return FillLanding::Ride;
        case FillEndPreset::Crash:          return FillLanding::Crash;
        case FillEndPreset::BothCrashes:    return FillLanding::BothCrashes;
        default:                            return automatic;
    }
}

int SessionDrummer::firstStepAfterLanding(const CompositionContext& ctx,
                                          const StyleModel& style,
                                          const DrummerModel& drummer,
                                          FillLanding landing,
                                          uint32_t landingSeed) noexcept
{
    if (landing != FillLanding::Crash && landing != FillLanding::BothCrashes && landing != FillLanding::Ride)
        return 0;
    const DrumPiece cymbal = landingCymbal(landing, landingSeed);
    const double back = std::max(
        LimbSimulator::requiredLimbIntervalSec(cymbal, DrumPiece::Snare, leadHand(drummer), drummer),
        LimbSimulator::requiredLimbIntervalSec(cymbal, DrumPiece::TomFloor, leadHand(drummer), drummer));
    return static_cast<int>(std::ceil(back * ctx.bpm * Grid(style.subdivisions).perBeat / 60.0));
}

SessionFill SessionDrummer::planMidBarFill(const CompositionContext& ctx,
                                           const StyleModel& style,
                                           const DrummerModel& drummer,
                                           int barInRegion,
                                           int regionBars,
                                           int regionIndex,
                                           FillLanding landing,
                                           uint32_t landingSeed) noexcept
{
    const Grid g(style.subdivisions);
    SessionFill fill{};
    fill.startStep = fill.endStep = g.steps;
    const float amount = unit(ctx.session.fillAmount);
    if (!ctx.session.autoFills || amount <= 0.85f || barInRegion == 0)
        return fill;

    fill.seed = proceduralHash(ctx.session.fillSeed, static_cast<uint32_t>(regionIndex + 1),
                               static_cast<uint32_t>(barInRegion + 1), 0xF1115EEEu);
    if (seeded(fill.seed, 0, 0, 0xF120u) >= 0.55f * ramp(amount, 0.85f, 1.0f))
        return fill;

    const SessionFill main = planFill(ctx, style, drummer, barInRegion, regionBars, regionIndex);
    if (main.active && main.startStep < g.steps / 2 + g.perBeat)
        return fill; // a beat of groove has to fit between the two

    const int length = std::max(g.perBeat / 2, static_cast<int>(std::lround(
        static_cast<float>(g.perBeat) * mix(0.5f, 1.25f, unit(ctx.fillIntensity)))));
    const int ready = firstStepAfterLanding(ctx, style, drummer, landing, landingSeed);
    const int start = std::max(g.steps / 2 - length, ready);
    if (g.steps / 2 - start < std::min(length, g.perBeat / 2))
        return fill;
    fill.active     = true;
    fill.endStep    = g.steps / 2;
    fill.startStep  = start;
    fill.complexity = unit(ctx.fillIntensity) * 0.8f;
    fill.importance = 0.2f;
    takeRecording(ctx, style, drummer, fill, false);
    if (fill.recording >= 0)
        fill.startStep = std::max(fill.startStep, ready);
    return fill;
}

void SessionDrummer::compose(const CompositionContext& ctx,
                             const StyleModel& style,
                             const DrummerModel& drummer,
                             ComposedBar& candidates) noexcept
{
    const Performance p = makePerformance(ctx, style, drummer);
    const Grid& g = p.grid;
    const auto& session = ctx.session;
    const auto& state   = session.bar;
    Writer out(p, candidates);

    const SessionFill fill    = ctx.enableFillLayer ? state.fill    : SessionFill{};
    const SessionFill midFill = ctx.enableFillLayer ? state.midFill : SessionFill{};
    auto inFill = [&](int step) noexcept {
        return (fill.active && step >= fill.startStep && step < fill.endStep)
            || (midFill.active && step >= midFill.startStep && step < midFill.endStep);
    };
    auto silent = [&](int step, bool hatFoot = false) noexcept {
        return silences(p, fill, step, hatFoot) || silences(p, midFill, step, hatFoot);
    };
    // The landing belongs to the accent layer, so switching that layer off removes it.
    const FillLanding landing = ctx.enableAccentLayer && !inFill(0) ? state.landing : FillLanding::None;
    const bool crashed = landing == FillLanding::Crash || landing == FillLanding::BothCrashes
                      || landing == FillLanding::Ride;

    // Pattern bars this real bar draws from: two in double-time, half of one in half-time.
    const int bar = std::max(0, state.barInRegion);
    const int firstPattern = p.feel == TempoFeel::HalfTime ? bar / 2 : p.feel == TempoFeel::DoubleTime ? bar * 2 : bar;
    std::array<PatternBar, 2> patterns{};
    patterns[0] = buildPattern(p, firstPattern);
    if (p.feel == TempoFeel::DoubleTime)
        patterns[1] = buildPattern(p, firstPattern + 1);

    // A tom in place of the snare is still a tom: without those it is the snare after all.
    const SnareArticulation snareSound = session.snareArticulation == SnareArticulation::Tom && !familyOn(ctx, DrumFamily::Tom)
                                       ? SnareArticulation::Center : session.snareArticulation;
    const DrumPiece snarePiece = [&]() noexcept {
        switch (snareSound)
        {
            case SnareArticulation::Center:    return DrumPiece::Snare;
            case SnareArticulation::Rimshot:   return DrumPiece::SnareRimshot;
            case SnareArticulation::Sidestick: return DrumPiece::SnareSidestick;
            case SnareArticulation::Tom:       return DrumPiece::TomHigh;
            default: break;
        }
        if (p.brushes)
            return style.preferRimshotOnLoud && p.intensity > 0.78f ? DrumPiece::SnareRimshot : DrumPiece::Snare;
        const bool soft = p.intensity < (sectionProfile(ctx.sectionIndex).preferSidestickWhenSoft ? 0.42f : 0.20f);
        if (soft && style.softSnarePiece == DrumPiece::SnareSidestick)
            return DrumPiece::SnareSidestick;
        return (style.preferRimshotOnLoud && p.intensity > 0.78f) ? DrumPiece::SnareRimshot : DrumPiece::Snare;
    }();
    // Comping and ghosts stay on the drum unless the player was told to use the stick or a tom.
    const DrumPiece softPiece = snareSound == SnareArticulation::Sidestick ? DrumPiece::SnareSidestick
                              : snareSound == SnareArticulation::Tom       ? DrumPiece::TomHigh
                                                                           : DrumPiece::Snare;

    // Step of the pattern heard at `st` of this bar, or -1 between the steps of a half-time feel.
    auto patternStep = [&](int st) noexcept {
        if (p.feel == TempoFeel::HalfTime)
        {
            const int abs = (bar & 1) * g.steps + st;
            return (abs & 1) != 0 ? -1 : abs / 2;
        }
        return p.feel == TempoFeel::DoubleTime ? (st * 2) % g.steps : st;
    };
    auto patternAt = [&](int st) noexcept -> const PatternBar& {
        return patterns[p.feel == TempoFeel::DoubleTime && st >= g.steps / 2 ? 1 : 0];
    };

    auto backbeatsAround = [&](const SessionFill& f) noexcept {
        auto isBackbeat = [&](int st) noexcept {
            const int ps = patternStep(st);
            return ps >= 0 && patternAt(st).mainSnare[static_cast<size_t>(ps)];
        };
        Backbeats found{ -1, -1, snarePiece };
        if (!ctx.enableGrooveLayer || !familyOn(ctx, DrumFamily::Snare))
            return found;
        for (int st = f.startStep - 1; st >= 0 && !inFill(st) && found.before < 0; --st)
            if (isBackbeat(st))
                found.before = st;
        for (int st = f.endStep; st < g.steps && !inFill(st) && found.after < 0; ++st)
            if (isBackbeat(st))
                found.after = st;
        return found;
    };
    auto play = [&](const SessionFill& f) noexcept {
        if (f.recording >= 0)
            addRecordedFill(p, f, out, candidates);
        else
            addFill(p, f, backbeatsAround(f), out, candidates);
    };
    if (midFill.active) // first, so that fill events are in playing order
        play(midFill);
    if (fill.active)
    {
        candidates.isFillBar     = true;
        candidates.fillStartStep = static_cast<uint8_t>(std::clamp(fill.startStep, 0, g.steps));
        play(fill);
    }
    const int fillEvents = candidates.count;

    // An occasional cymbal on a syncopated kick, never more than one per bar and none around a
    // fill. The timekeeper hand plays it instead of its own hit, so the backbeat is never at risk.
    int accentStep = -1;
    if (ctx.enableAccentLayer && ctx.enableGrooveLayer && !fill.active && !midFill.active && landing == FillLanding::None
        && familyOn(ctx, DrumFamily::Cymbal) && familyOn(ctx, DrumFamily::Kick))
    {
        float best = 0.12f;
        for (int st = 1; st < g.steps; ++st)
        {
            const int ps = patternStep(st);
            if (ps < 0 || inFill(st) || g.onBeat(ps) || patternAt(st).kick[static_cast<size_t>(ps)] <= 0.0f)
                continue;
            if (style.accentWeights[static_cast<size_t>(ps)] >= best)
            {
                best = style.accentWeights[static_cast<size_t>(ps)];
                accentStep = st;
            }
        }
        const float amount = std::clamp(ctx.accentAmount * drummer.accentTendency, 0.0f, 1.35f) * (p.brushes ? 0.35f : 1.0f);
        if (accentStep > 0 && seeded(session.grooveSeed, bar, accentStep, 0xACCEu)
                                  >= 0.50f * amount * ramp(p.intensity, 0.45f, 1.0f))
            accentStep = -1;
    }

    // Cymbals outside the pattern are hit by the timekeeper hand, which then needs time to get
    // back. Its own hits inside that window are left out rather than handed to the snare hand.
    const DrumPiece accentPiece  = p.intensity > 0.60f ? DrumPiece::Crash2 : DrumPiece::RideBell;
    const DrumPiece landingPiece = landingCymbal(landing, state.landingSeed);
    const Limb   keeperHand = p.lead;
    const double stepSec    = 60.0 / (ctx.bpm * g.perBeat);
    auto reaches = [&](int from, DrumPiece fromPiece, int to, DrumPiece toPiece) noexcept {
        return (to - from) * stepSec >= LimbSimulator::requiredLimbIntervalSec(fromPiece, toPiece, keeperHand, drummer);
    };
    auto keeperIsFree = [&](int st, DrumPiece piece) noexcept {
        if (crashed && !reaches(0, landingPiece, st, piece))
            return false;
        for (int i = 0; i < fillEvents; ++i) // it also plays the fills around this step
        {
            const auto& ev = candidates.events[static_cast<size_t>(i)];
            if (getPieceInfo(ev.piece).isFootPiece)
                continue;
            if (ev.stepIndex > st)
                return reaches(st, piece, ev.stepIndex, ev.piece);
            if (!reaches(ev.stepIndex, ev.piece, st, piece))
                return false;
        }
        return accentStep < 0 || (st < accentStep ? reaches(st, piece, accentStep, accentPiece)
                                                  : reaches(accentStep, accentPiece, st, piece));
    };

    bool firstKeeperAfterCrash = crashed;
    for (int st = 0; st < g.steps; ++st)
    {
        const int ps = patternStep(st);
        if (ps < 0)
            continue;
        const bool grooves = !silent(st);

        const PatternBar& pat = patternAt(st);
        const auto i = static_cast<size_t>(ps);

        if (ctx.enableGrooveLayer && grooves && familyOn(ctx, DrumFamily::Kick))
        {
            // A crash without a kick under it sounds like a mistake, and a downbeat whose kick
            // should have come early gets it after all if a fill was in the way.
            const bool underCrash = st == 0 && (landing == FillLanding::Crash || landing == FillLanding::BothCrashes);
            const bool caughtUp   = st == 0 && ps == 0 && pat.early && state.landingSeed != 0u;
            const float level = underCrash || caughtUp ? 1.0f : pat.kick[i];
            if (level > 0.0f)
                out.addGroove(DrumPiece::Kick, st, level, underCrash, 0.0f, underCrash && state.landingRecorded);
        }

        if (ctx.enableGrooveLayer && grooves && familyOn(ctx, DrumFamily::Snare))
        {
            if (pat.snare[i] > 0.0f)
                out.addGroove(pat.mainSnare[i] ? snarePiece : softPiece, st, pat.snare[i], pat.mainSnare[i]);
            else if (pat.ghost[i] > 0.0f && (!p.onSnare() || keeperIsFree(st, softPiece)))
                out.addGroove(softPiece, st, pat.ghost[i]);
        }

        if (!ctx.enableGrooveLayer)
            continue;

        KeeperHit keeper = pat.keeper[i];
        if (landing == FillLanding::LoudTimekeeper && st == 0)
        {
            keeper.level = 1.0f;
            if (p.onSnare())
                keeper = { 0.80f, DrumPiece::SnareRimshot };
            else if (p.focus == TimekeeperFocus::HiHat)
                keeper.piece = DrumPiece::HiHatOpen;
            else if (keeper.piece == DrumPiece::Ride)
                keeper.piece = DrumPiece::RideBell;
        }
        if (keeper.level > 0.0f && grooves && familyOn(ctx, pieceToFamily(keeper.piece)) && keeperIsFree(st, keeper.piece))
        {
            if (firstKeeperAfterCrash)
            {
                keeper.level *= 0.72f;
                if (keeper.piece == DrumPiece::HiHatOpen && p.intensity < opensAt(style, drummer))
                    keeper.piece = DrumPiece::HiHatClosed;
                firstKeeperAfterCrash = false;
            }
            out.addGroove(keeper.piece, st, keeper.level, false, keeper.beats);
        }

        if (pat.foot[i] > 0.0f && !silent(st, true) && familyOn(ctx, DrumFamily::HiHat))
            out.addGroove(DrumPiece::HiHatPedal, st, pat.foot[i]);
        if (pat.push[i] > 0.0f && grooves && familyOn(ctx, DrumFamily::Snare))
            out.addPush(st, pat.push[i]);
    }
    if (p.swirl > 0.0f && ctx.enableGrooveLayer && familyOn(ctx, DrumFamily::Snare))
        out.addSwirl();

    // How the last fill ends.
    if (landing == FillLanding::Crash || landing == FillLanding::BothCrashes)
    {
        const DrumPiece first = landingCrash(state.landingSeed);
        DrumEvent crash = out.make(first, 0, p.swirl > 0.0f ? 0.66f : 1.0f, EventLayer::Accent);
        crash.anchor = p.rolls(); // the next accent is close behind: whichever hand is free takes that
        crash.asPlayed = state.landingRecorded;
        candidates.add(crash);
        if (landing == FillLanding::BothCrashes)
        {
            crash = out.make(first == DrumPiece::Crash1 ? DrumPiece::Crash2 : DrumPiece::Crash1, 0, 0.94f, EventLayer::Accent);
            crash.asPlayed = state.landingRecorded;
            candidates.add(crash);
        }
    }
    else if (landing == FillLanding::Ride)
    {
        DrumEvent ride = out.make(DrumPiece::Ride, 0, p.swirl > 0.0f ? 0.66f : 0.92f, EventLayer::Accent);
        ride.asPlayed  = state.landingRecorded;
        candidates.add(ride);
    }

    if (accentStep > 0)
        out.add(accentPiece, accentStep, 0.92f, EventLayer::Accent);

    if (ctx.enableGrooveLayer)
        addPercussion(p, out, candidates);
    thinForSwing(p, candidates);
}

} // namespace groovemind
