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
} // namespace

bool FeelEngine::loadTimingStats(const std::filesystem::path& statsFile)
{
    return timingStats_.loadFromJSON(statsFile);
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

    // Combined swing: blend style default + drummer bias + user override.
    const float effectiveSwing = std::clamp(
        std::max(settings.swing, style.defaultSwing * grooveAmt) + drummer.swingBias * grooveAmt,
        0.0f, 1.0f);

    const Limb weakHand = drummer.leftHanded ? Limb::RightHand : Limb::LeftHand;

    for (int i = 0; i < bar.count; ++i)
    {
        auto& ev = bar.events[static_cast<size_t>(i)];
        if (ev.muted)
            continue;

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

        // 3. Swing timing offset:
        //    On 16-step grid, delay odd 16ths (16th swing) and odd 8ths (8th swing).
        double swingBeatOffset = 0.0;
        if (effectiveSwing > 0.001f)
        {
            if (bar.subdivisions == 16)
            {
                const int step = static_cast<int>(ev.stepIndex) & 15;
                if ((step & 1) == 1)
                {
                    // 16th-note swing: delay odd 16th up to triplet 16th (+1/12 beat).
                    swingBeatOffset += static_cast<double>(effectiveSwing) * (1.0 / 12.0);
                }
                else if ((step & 3) == 2 && effectiveSwing > 0.35f)
                {
                    // 8th-note shuffle feel when swing is pushed higher.
                    const float eighthSwing = (effectiveSwing - 0.35f) / 0.65f;
                    swingBeatOffset += static_cast<double>(eighthSwing) * (1.0 / 12.0);
                }
            }
            else if (bar.subdivisions == 12)
            {
                // Subtle triplet skip-note micro-drag on step % 3 == 2.
                if ((ev.stepIndex % 3) == 2)
                    swingBeatOffset += static_cast<double>(effectiveSwing - 0.5f) * 0.025;
            }
        }

        // 4. Micro-timing variation (bounded deterministic human jitter).
        const float timingJitterScale = drummer.timingVariationMs * (settings.timingVariation * 2.0f) * grooveAmt;
        const float jitterMs = deterministicNormal(
            static_cast<uint32_t>(bar.barIndex * 31 + i),
            static_cast<uint32_t>(ev.stepIndex * 17 + static_cast<int>(ev.piece)),
            static_cast<uint32_t>(bar.drummerIndex + 7)) * timingJitterScale * 0.55f;

        // 5. Flam grace-note offset if marked.
        const float flamMs = ev.flam ? -18.0f : 0.0f;

        // User-authored timing nudge in Limb Editor adds cleanly on top.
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

        // Hand power asymmetry (non-dominant hand slightly softer on fast strokes).
        const float handScale = (ev.limb == weakHand) ? drummer.weakHandPowerRatio : 1.0f;

        // Loudness macro contour: gently scales average power while preserving ghost contrast.
        const float loudnessBias = 0.65f + 0.55f * std::clamp(settings.loudness, 0.0f, 1.0f);

        // Power jitter (deterministic per bar/event).
        const float powerJitter = deterministicNormal(
            static_cast<uint32_t>(bar.barIndex * 53 + i + 101),
            static_cast<uint32_t>(ev.stepIndex * 13 + static_cast<int>(ev.limb)),
            static_cast<uint32_t>(bar.styleIndex + 19))
            * drummer.powerVariation * (settings.powerVariation * 2.0f) * grooveAmt;

        // Preserve deliberate user-edited velocities closely while still letting feel breathe.
        float vel = ev.velocity;
        if (ev.layer != EventLayer::UserEdit)
        {
            const float dynamicSculpt = 1.0f - (1.0f - metric) * (0.45f * drummer.dynamicRange);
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
