// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "FeelEngine.hpp"

#include <algorithm>
#include <cmath>

namespace groovemind
{

namespace
{
// Deterministic zero-mean pseudo-Gaussian in [-2.5, +2.5] (sum of 3 uniforms).
float deterministicNormal(uint32_t seedA, uint32_t seedB, uint32_t seedC) noexcept
{
    const float u1 = hashToUnitFloat(proceduralHash(seedA, seedB, seedC, 0x11111111u));
    const float u2 = hashToUnitFloat(proceduralHash(seedA, seedB, seedC, 0x22222222u));
    const float u3 = hashToUnitFloat(proceduralHash(seedA, seedB, seedC, 0x33333333u));
    return (u1 + u2 + u3 - 1.5f) * 1.15f;
}

// Smooth noise in [-1, +1] that wanders over `periodBeats`, continuous across bar lines.
float drift(uint32_t seed, double absBeat, double periodBeats) noexcept
{
    const double pos  = absBeat / periodBeats;
    const double cell = std::floor(pos);
    const float  t    = static_cast<float>(pos - cell);
    const auto   c    = static_cast<uint32_t>(static_cast<int64_t>(cell));
    const float  a    = hashToUnitFloat(proceduralHash(seed, c, 0x0D21F7u));
    const float  b    = hashToUnitFloat(proceduralHash(seed, c + 1u, 0x0D21F7u));
    return (a + (b - a) * t * t * (3.0f - 2.0f * t)) * 2.0f - 1.0f;
}

// How far (in beats) session swing moves a hit on the straight 16-step grid. The later note of
// each pair travels to the dotted position at 100%; whatever lies between is stretched along.
double sessionSwingOffset(double beatPosition, int step, float swing, SwingGrid grid) noexcept
{
    if (swing <= 0.001f)
        return 0.0;
    if (grid == SwingGrid::Eighth && (step & 3) == 1 && swing >= kSwingTripletStart)
        return 1.0 / 12.0;
    const double pair  = grid == SwingGrid::Eighth ? 1.0 : 0.5;
    const double half  = pair * 0.5;
    const double shift = static_cast<double>(swing) * pair * 0.25;
    const double x     = beatPosition - std::floor(beatPosition / pair) * pair;
    return x <= half ? shift * (x / half) : shift * (1.0 - (x - half) / half);
}
} // namespace

bool FeelEngine::loadTimingStats(const std::filesystem::path& statsFile)
{
    return timingStats_.loadFromJSON(statsFile);
}

double FeelEngine::swingOffset(const StyleModel& style,
                               const DrummerModel& drummer,
                               const FeelSettings& settings,
                               int step,
                               double beatPosition) noexcept
{
    const float grooveAmt = std::clamp(settings.grooveAmount, 0.0f, 1.0f);
    const float userSwing = std::clamp(settings.swing, 0.0f, 1.0f);
    const bool  triplets  = style.subdivisions == 12;

    if (settings.sessionTiming)
    {
        // The session player keeps the style's sixteenth lilt apart from the Swing setting.
        const float styleLilt = std::clamp((style.defaultSwing + drummer.swingBias) * grooveAmt, 0.0f, 1.0f);
        if (triplets) // they already swing; the setting pushes the skip note towards dotted
            return step % 3 == 2 ? static_cast<double>(userSwing) / 12.0 + static_cast<double>(styleLilt - 0.5f) * 0.025 : 0.0;

        const double lilt  = (step & 1) == 1 ? static_cast<double>(styleLilt) / 12.0 : 0.0;
        const double swung = sessionSwingOffset(beatPosition, step, userSwing, settings.swingGrid);
        if (settings.swingGrid == SwingGrid::Sixteenth)
            return std::max(lilt, swung);
        return userSwing >= kSwingTripletStart ? swung : lilt + swung;
    }

    // Blend style default + drummer bias + user override.
    const float swing = std::clamp(std::max(userSwing, style.defaultSwing * grooveAmt) + drummer.swingBias * grooveAmt, 0.0f, 1.0f);
    if (swing <= 0.001f)
        return 0.0;
    if (triplets) // subtle skip-note drag
        return step % 3 == 2 ? static_cast<double>(swing - 0.5f) * 0.025 : 0.0;
    if ((step & 1) == 1) // up to a triplet sixteenth
        return static_cast<double>(swing) / 12.0;
    // Eighths shuffle when swing is pushed higher.
    return (step & 3) == 2 && swing > 0.35f ? static_cast<double>((swing - 0.35f) / 0.65f) / 12.0 : 0.0;
}

float FeelEngine::gmdFamilyBiasMs(DrumFamily family) const noexcept
{
    if (!timingStats_.loaded())
        return 0.0f;

    int cat = 5;
    switch (family)
    {
        case DrumFamily::Kick:   cat = 0; break;
        case DrumFamily::Snare:  cat = 1; break;
        case DrumFamily::HiHat:  cat = 2; break;
        case DrumFamily::Tom:    cat = 3; break;
        case DrumFamily::Cymbal: cat = 4; break;
        default:                 cat = 5; break;
    }
    const auto& s = timingStats_.getStats(cat);
    // Relative bias around the dataset mean (~ -6 ms global trigger offset) so
    // GMD preserves real inter-instrument pocket differences without global drift.
    return std::clamp((s.meanMs - (-6.0f)) * 0.35f, -6.0f, 6.0f);
}

void FeelEngine::apply(ComposedBar& bar,
                       const StyleModel& style,
                       const DrummerModel& drummer,
                       const FeelSettings& settings,
                       double bpm,
                       const LimbBoundaryState* prevBarBoundary) const noexcept
{
    const double safeBpm = std::clamp(bpm, 30.0, 300.0);
    const double msPerBeat = 60000.0 / safeBpm;
    const float grooveAmt = std::clamp(settings.grooveAmount, 0.0f, 1.0f);

    // Combined push/pull: positive = pushing ahead (-ms), negative = laid-back (+ms).
    const float combinedPushPull = std::clamp(
        settings.pushPull + drummer.pushPullBias * 0.65f, -1.0f, 1.0f);

    const Limb weakHand = drummer.leftHanded ? Limb::RightHand : Limb::LeftHand;

    for (int i = 0; i < bar.count; ++i)
    {
        auto& ev = bar.events[static_cast<size_t>(i)];
        if (ev.muted)
            continue;

        // Loudness macro contour: gently scales average power while preserving ghost contrast.
        const float loudnessBias = 0.65f + 0.55f * std::clamp(settings.loudness, 0.0f, 1.0f);
        if (isSustained(ev.piece)) // goes round with the beat, however loose the hits on top are
        {
            ev.playedBeat = ev.beatPosition;
            ev.velocity   = std::clamp(ev.velocity * loudnessBias, 0.02f, 1.0f);
            continue;
        }

        const DrumFamily fam = pieceToFamily(ev.piece);
        const size_t famIdx = static_cast<size_t>(fam);

        // 1. Sound-specific pocket delay (ms):
        //    Drummer profile + Style pocket + GMD relative calibration + User trim.
        float stylePocketMs = 0.0f;
        if (fam == DrumFamily::Kick)       stylePocketMs = style.styleKickPocketMs;
        else if (fam == DrumFamily::Snare) stylePocketMs = style.styleSnarePocketMs;
        else if (fam == DrumFamily::HiHat) stylePocketMs = style.styleHiHatPocketMs;

        const float basePocketMs =
            (drummer.pocketDelayMs[famIdx] + stylePocketMs * 0.5f + gmdFamilyBiasMs(fam)) * grooveAmt
            + settings.pocketTrimMs[famIdx];

        // 2. Push / Pull timing lean (ms):
        //    Kick & Snare carry the core beat feel; Hi-Hat/Cymbals respond more strongly
        //    to pushing ahead, while Snare leans deeper when pulling back.
        float pushPullWeight = 1.0f;
        if (fam == DrumFamily::Snare && combinedPushPull < 0.0f)
            pushPullWeight = 1.35f;
        else if (fam == DrumFamily::HiHat && combinedPushPull > 0.0f)
            pushPullWeight = 1.25f;
        else if (fam == DrumFamily::Kick)
            pushPullWeight = 0.80f;

        // Positive pushPull = ahead of beat (negative ms); negative = laid-back (positive ms).
        const float pushPullMs = -combinedPushPull * 12.0f * pushPullWeight * (0.35f + 0.65f * grooveAmt);

        // 3. Swing.
        const double swingBeatOffset = swingOffset(style, drummer, settings, static_cast<int>(ev.stepIndex), ev.beatPosition);

        // 4. Micro-timing variation (bounded deterministic human jitter).
        const float timingJitterScale = drummer.timingVariationMs * (settings.timingVariation * 2.0f) * grooveAmt;
        float jitterMs = deterministicNormal(
            static_cast<uint32_t>(bar.barIndex * 31 + i),
            static_cast<uint32_t>(ev.stepIndex * 17 + static_cast<int>(ev.piece)),
            static_cast<uint32_t>(bar.drummerIndex + 7)) * timingJitterScale * 0.55f;
        if (settings.sessionTiming)
        {
            // The pulse wanders and hands and feet go with it, the timekeeper hand a little less
            // exactly.
            const bool timekeeper = fam == DrumFamily::HiHat || fam == DrumFamily::Cymbal || fam == DrumFamily::Perc;
            const uint32_t seed   = static_cast<uint32_t>(bar.drummerIndex * 97 + 13);
            const double absBeat  = static_cast<double>(bar.barIndex) * bar.barLengthBeats + ev.beatPosition;
            float wander = drift(seed, absBeat, 5.0);
            if (timekeeper)
                wander = 0.90f * wander + 0.30f * drift(seed + 1u, absBeat, 3.0);
            // A loose player drifts further, but never so far that the beat gets lost.
            float reachMs = timingJitterScale * 3.8f;
            if (reachMs > 14.0f)
                reachMs = 14.0f + (reachMs - 14.0f) * 0.40f;
            // A recorded hit goes along with the pulse but brings its own inaccuracy.
            jitterMs = ((ev.asPlayed ? 0.0f : jitterMs * 0.75f) + wander * reachMs) * style.session.looseness;
        }

        // 5. Flam grace-note offset if marked.
        const float flamMs = ev.flam ? -18.0f : 0.0f;

        // User-authored timing nudge in the Bar Editor adds cleanly on top.
        const float userNudgeMs = (ev.layer == EventLayer::UserEdit) ? ev.timingOffsetMs : 0.0f;

        const float totalOffsetMs = std::clamp(
            basePocketMs + pushPullMs + jitterMs + flamMs + userNudgeMs,
            -45.0f, 45.0f);

        ev.timingOffsetMs = totalOffsetMs;

        double played = ev.beatPosition + swingBeatOffset + (static_cast<double>(totalOffsetMs) / msPerBeat);
        // Clamp cleanly within the bar [0, barLengthBeats - 1e-4] so block scheduling
        // never drops a slightly-early downbeat or slightly-late final 16th.
        played = std::clamp(played, 0.0, bar.barLengthBeats - 1e-4);
        ev.playedBeat = played;

        // 6. Power / velocity variation & dynamic contour:
        const int stepClamped = std::clamp(static_cast<int>(ev.stepIndex), 0, StyleModel::kMaxSteps - 1);
        const float metric = style.metricAccent[static_cast<size_t>(stepClamped)];

        // Hand power asymmetry (non-dominant hand slightly softer on fast strokes). A session
        // player puts the weight they want into a backbeat, whichever hand plays it.
        const bool  deliberate = settings.sessionTiming && (ev.anchor || ev.asPlayed);
        const float handScale  = (ev.limb == weakHand && !deliberate) ? drummer.weakHandPowerRatio : 1.0f;

        // Power jitter (deterministic per bar/event).
        const float powerJitter = deterministicNormal(
            static_cast<uint32_t>(bar.barIndex * 53 + i + 101),
            static_cast<uint32_t>(ev.stepIndex * 13 + static_cast<int>(ev.limb)),
            static_cast<uint32_t>(bar.styleIndex + 19))
            * drummer.powerVariation * (settings.powerVariation * 2.0f) * grooveAmt
            * (settings.sessionTiming ? 0.45f : 1.0f); // its dynamics are composed, not scattered

        // Preserve deliberate user-edited velocities closely while still letting feel breathe.
        float vel = ev.velocity;
        if (ev.layer != EventLayer::UserEdit)
        {
            // The session player already gave every hit its weight.
            const float dynamicSculpt = settings.sessionTiming
                ? 1.0f : 1.0f - (1.0f - metric) * (0.45f * drummer.dynamicRange * settings.dynamics);
            vel = vel * dynamicSculpt * handScale * loudnessBias + powerJitter;
        }
        else
        {
            vel = vel + powerJitter * 0.35f;
        }

        ev.velocity = std::clamp(vel, 0.05f, 1.0f);
    }

    LimbSimulator::enforcePerformedPlayability(bar, drummer, safeBpm, prevBarBoundary);
}

} // namespace groovemind
