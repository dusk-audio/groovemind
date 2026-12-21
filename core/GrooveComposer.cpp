// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "GrooveComposer.hpp"

#include <algorithm>
#include <cmath>

namespace groovemind
{

namespace
{
// Section orchestration modifiers: [Intro, Verse, Pre-Chorus, Chorus, Bridge, Breakdown, Outro].
struct SectionProfile
{
    float densityScale;
    float velocityScale;
    float openHatBoost;
    bool  useChorusOstinato;
    bool  preferSidestickWhenSoft;
    bool  allowCrashDownbeat;
};

constexpr std::array<SectionProfile, 7> kSectionProfiles = {{
    { 0.65f, 0.78f, 0.00f, false, true,  true  }, // 0: Intro
    { 0.85f, 0.88f, 0.05f, false, false, false }, // 1: Verse
    { 1.00f, 0.96f, 0.18f, false, false, true  }, // 2: Pre-Chorus
    { 1.15f, 1.06f, 0.28f, true,  false, true  }, // 3: Chorus
    { 0.95f, 0.94f, 0.12f, true,  false, true  }, // 4: Bridge
    { 0.50f, 0.68f, 0.00f, false, true,  false }, // 5: Breakdown
    { 0.75f, 0.82f, 0.08f, true,  false, true  }  // 6: Outro
}};

float stepRand(const CompositionContext& ctx, int step, uint32_t salt) noexcept
{
    return hashToUnitFloat(proceduralHash(
        static_cast<uint32_t>(ctx.barIndex) + ctx.variationSeed * 131u,
        static_cast<uint32_t>(step * 19 + ctx.styleIndex * 7),
        static_cast<uint32_t>(ctx.drummerIndex * 37 + ctx.sectionIndex * 11),
        salt));
}
} // namespace

bool GrooveComposer::isPieceEnabled(DrumPiece piece, const std::array<bool, 5>& enabled) noexcept
{
    switch (pieceToFamily(piece))
    {
        case DrumFamily::Kick:   return enabled[0];
        case DrumFamily::Snare:  return enabled[1];
        case DrumFamily::HiHat:  return enabled[2];
        case DrumFamily::Tom:    return enabled[3];
        case DrumFamily::Cymbal: return enabled[4];
        case DrumFamily::Perc:   return enabled[4] || enabled[2];
        default:                 return true;
    }
}

void GrooveComposer::generateGrooveLayer(const CompositionContext& ctx,
                                         const StyleModel& style,
                                         const DrummerModel& drummer,
                                         ComposedBar& candidates) const noexcept
{
    const int steps = style.subdivisions;
    const double stepBeats = candidates.barLengthBeats / static_cast<double>(steps);
    const auto& sec = kSectionProfiles[static_cast<size_t>(std::clamp(ctx.sectionIndex, 0, 6))];

    const float effComplexity = std::clamp(
        ctx.complexity * sec.densityScale
        + (ctx.followActive ? (ctx.followDensity - 0.5f) * 0.45f * ctx.followAmount : 0.0f),
        0.05f, 1.0f);
    const float effEnergy = std::clamp(
        ctx.energy * sec.velocityScale
        + (ctx.followActive ? (ctx.followEnergy - 0.5f) * 0.40f * ctx.followAmount : 0.0f),
        0.05f, 1.0f);

    // Choose ostinato cymbal based on section, energy, and style.
    DrumPiece ostinatoPiece = sec.useChorusOstinato ? style.chorusOstinatoPiece : style.primaryOstinatoPiece;
    if (effEnergy > 0.82f && ostinatoPiece == DrumPiece::HiHatClosed && style.chorusOstinatoPiece == DrumPiece::Ride)
        ostinatoPiece = DrumPiece::Ride;
    if (effEnergy > 0.88f && ostinatoPiece == DrumPiece::Ride && (ctx.barInSection & 1) == 1)
        ostinatoPiece = DrumPiece::RideBell;

    // Slight bar-to-bar organic phrase drift (4-bar phrasing arc: bars 2 & 4 subtly busier).
    const float phraseArc = ((ctx.barInSection & 3) == 3) ? 0.14f
                          : ((ctx.barInSection & 1) == 1) ? 0.06f : 0.0f;

    const int fillStart = (ctx.enableFillLayer && ctx.fillActive)
        ? static_cast<int>(candidates.fillStartStep)
        : steps;

    for (int step = 0; step < steps; ++step)
    {
        // Let the procedural Fill layer own the fill window (keep subtle kick/foot-hat pulse if sparse).
        const bool inFillZone = (step >= fillStart);
        const double beatPos = static_cast<double>(step) * stepBeats;
        const int followSlot = std::clamp((step * 16) / std::max(1, steps), 0, 15);
        const float followBoost = ctx.followActive
            ? ctx.followAccentGrid[static_cast<size_t>(followSlot)] * 0.35f * ctx.followAmount
            : 0.0f;

        // 1. Kick drum
        if (isPieceEnabled(DrumPiece::Kick, ctx.familyEnabled) && !inFillZone)
        {
            const float w = style.kickWeights[static_cast<size_t>(step)];
            if (w > 0.01f)
            {
                const bool anchor = (w >= 0.85f);
                const float prob = anchor
                    ? 1.0f
                    : std::clamp(w * (0.28f + 1.05f * effComplexity + phraseArc) + followBoost, 0.0f, 0.96f);
                if (anchor || stepRand(ctx, step, 0x1001u) < prob)
                {
                    DrumEvent ev;
                    ev.beatPosition = beatPos;
                    ev.piece = DrumPiece::Kick;
                    ev.limb = Limb::RightFoot;
                    ev.layer = EventLayer::Groove;
                    ev.stepIndex = static_cast<uint8_t>(step);
                    ev.velocity = std::clamp((anchor ? 0.88f : 0.68f) * (0.72f + 0.38f * effEnergy) + followBoost * 0.25f, 0.30f, 1.0f);
                    candidates.add(ev);
                }
            }
        }

        // 2. Snare / Backbeat / Sidestick + Ghost Notes
        if (isPieceEnabled(DrumPiece::Snare, ctx.familyEnabled) && !inFillZone)
        {
            const float w = style.snareWeights[static_cast<size_t>(step)];
            bool placedMainSnare = false;
            if (w > 0.01f)
            {
                const bool backbeat = (w >= 0.85f);
                const float prob = backbeat
                    ? 1.0f
                    : std::clamp(w * (0.22f + 0.90f * effComplexity + phraseArc), 0.0f, 0.94f);
                if (backbeat || stepRand(ctx, step, 0x2002u) < prob)
                {
                    DrumEvent ev;
                    ev.beatPosition = beatPos;
                    if (sec.preferSidestickWhenSoft && effEnergy < 0.55f && style.softSnarePiece == DrumPiece::SnareSidestick)
                        ev.piece = DrumPiece::SnareSidestick;
                    else if (style.preferRimshotOnLoud && effEnergy > 0.80f && backbeat)
                        ev.piece = DrumPiece::SnareRimshot;
                    else
                        ev.piece = DrumPiece::Snare;
                    ev.limb = drummer.leftHanded ? Limb::RightHand : Limb::LeftHand;
                    ev.layer = EventLayer::Groove;
                    ev.stepIndex = static_cast<uint8_t>(step);
                    ev.velocity = std::clamp((backbeat ? 0.90f : 0.66f) * (0.70f + 0.40f * effEnergy), 0.30f, 1.0f);
                    candidates.add(ev);
                    placedMainSnare = true;
                }
            }

            if (!placedMainSnare)
            {
                const float gw = style.ghostWeights[static_cast<size_t>(step)];
                const float ghostProb = std::clamp(
                    gw * style.ghostDensity * drummer.ghostNoteTendency * (0.25f + 1.15f * effComplexity),
                    0.0f, 0.88f);
                if (gw > 0.01f && stepRand(ctx, step, 0x2055u) < ghostProb)
                {
                    DrumEvent ev;
                    ev.beatPosition = beatPos;
                    ev.piece = DrumPiece::Snare;
                    ev.limb = drummer.leftHanded ? Limb::RightHand : Limb::LeftHand;
                    ev.layer = EventLayer::Groove;
                    ev.stepIndex = static_cast<uint8_t>(step);
                    ev.velocity = std::clamp(0.20f + 0.16f * stepRand(ctx, step, 0x2099u), 0.14f, 0.40f);
                    candidates.add(ev);
                }
            }
        }

        // 3. Time-keeping Ostinato (Hi-Hat / Ride)
        if (!inFillZone)
        {
            const float ow = style.ostinatoWeights[static_cast<size_t>(step)];
            if (ow > 0.01f)
            {
                const bool pulse = (ow >= 0.85f);
                const float prob = pulse
                    ? 1.0f
                    : std::clamp(ow * (0.20f + 1.15f * effComplexity), 0.0f, 0.95f);
                if (pulse || stepRand(ctx, step, 0x3003u) < prob)
                {
                    DrumPiece chosen = ostinatoPiece;
                    const float openW = style.openHatWeights[static_cast<size_t>(step)];
                    if ((chosen == DrumPiece::HiHatClosed || chosen == DrumPiece::HiHatOpen)
                        && openW > 0.01f)
                    {
                        const float openProb = std::clamp(
                            openW * (0.35f + 0.85f * effEnergy) + sec.openHatBoost,
                            0.0f, 0.92f);
                        if (stepRand(ctx, step, 0x3044u) < openProb)
                            chosen = DrumPiece::HiHatOpen;
                        else if (chosen == DrumPiece::HiHatOpen && effEnergy < 0.60f)
                            chosen = DrumPiece::HiHatClosed;
                    }

                    if (isPieceEnabled(chosen, ctx.familyEnabled))
                    {
                        DrumEvent ev;
                        ev.beatPosition = beatPos;
                        ev.piece = chosen;
                        ev.limb = drummer.leftHanded ? Limb::LeftHand : Limb::RightHand;
                        ev.layer = EventLayer::Groove;
                        ev.stepIndex = static_cast<uint8_t>(step);
                        const bool strongBeat = (steps == 16) ? ((step % 4) == 0) : ((step % 3) == 0);
                        ev.velocity = std::clamp((strongBeat ? 0.76f : 0.54f) * (0.72f + 0.36f * effEnergy), 0.24f, 0.96f);
                        candidates.add(ev);
                    }
                }
            }
        }

        // 4. Left-Foot Hi-Hat Chik (especially in Jazz, Latin, Ride grooves, or during fills)
        if (isPieceEnabled(DrumPiece::HiHatPedal, ctx.familyEnabled))
        {
            const float fw = style.footHatWeights[static_cast<size_t>(step)];
            const bool ridingOrFill = (ostinatoPiece == DrumPiece::Ride || ostinatoPiece == DrumPiece::RideBell || inFillZone);
            const float footProb = (fw >= 0.85f)
                ? 1.0f
                : std::clamp(fw * (ridingOrFill ? 1.15f : 0.50f) * (0.4f + 0.8f * effComplexity), 0.0f, 0.90f);
            if (fw > 0.01f && stepRand(ctx, step, 0x4004u) < footProb)
            {
                DrumEvent ev;
                ev.beatPosition = beatPos;
                ev.piece = DrumPiece::HiHatPedal;
                ev.limb = Limb::LeftFoot;
                ev.layer = EventLayer::Groove;
                ev.stepIndex = static_cast<uint8_t>(step);
                ev.velocity = std::clamp(0.55f + 0.25f * effEnergy, 0.32f, 0.88f);
                candidates.add(ev);
            }
        }

        // 5. Aux Percussion texture
        if (!inFillZone && isPieceEnabled(DrumPiece::AuxPerc, ctx.familyEnabled))
        {
            const float pw = style.percWeights[static_cast<size_t>(step)];
            const float percProb = std::clamp(pw * (0.15f + 0.90f * effComplexity) * effEnergy, 0.0f, 0.85f);
            if (pw > 0.01f && stepRand(ctx, step, 0x5005u) < percProb)
            {
                DrumEvent ev;
                ev.beatPosition = beatPos;
                ev.piece = DrumPiece::AuxPerc;
                ev.limb = drummer.leftHanded ? Limb::RightHand : Limb::LeftHand;
                ev.layer = EventLayer::Groove;
                ev.stepIndex = static_cast<uint8_t>(step);
                ev.velocity = std::clamp(0.48f + 0.32f * effEnergy, 0.25f, 0.90f);
                candidates.add(ev);
            }
        }
    }
}

void GrooveComposer::generateAccentLayer(const CompositionContext& ctx,
                                         const StyleModel& style,
                                         const DrummerModel& drummer,
                                         ComposedBar& candidates) const noexcept
{
    const float accentAmt = std::clamp(ctx.accentAmount * drummer.accentTendency, 0.0f, 1.35f);
    if (accentAmt <= 0.02f)
        return;

    const int steps = style.subdivisions;
    const double stepBeats = candidates.barLengthBeats / static_cast<double>(steps);
    const auto& sec = kSectionProfiles[static_cast<size_t>(std::clamp(ctx.sectionIndex, 0, 6))];
    const int fillStart = (ctx.enableFillLayer && ctx.fillActive)
        ? static_cast<int>(candidates.fillStartStep)
        : steps;

    // 1. Phrase-start / post-fill / section-transition Crash accent on step 0
    if (isPieceEnabled(DrumPiece::Crash1, ctx.familyEnabled))
    {
        const bool phraseStart = ((ctx.barInSection % 4) == 0);
        const bool shouldCrash = ctx.crashOnDownbeat
            || (phraseStart && sec.allowCrashDownbeat
                && stepRand(ctx, 0, 0x6001u) < style.crashOnPhraseStart * drummer.crashTendency * accentAmt);
        if (shouldCrash)
        {
            DrumEvent ev;
            ev.beatPosition = 0.0;
            ev.piece = ((ctx.barIndex & 1) == 0) ? DrumPiece::Crash1 : DrumPiece::Crash2;
            ev.limb = (ev.piece == DrumPiece::Crash1)
                ? (drummer.leftHanded ? Limb::RightHand : Limb::LeftHand)
                : (drummer.leftHanded ? Limb::LeftHand  : Limb::RightHand);
            ev.layer = EventLayer::Accent;
            ev.stepIndex = 0;
            ev.velocity = std::clamp(0.78f + 0.22f * ctx.energy, 0.55f, 1.0f);
            candidates.add(ev);
        }
    }

    // 2. Mid-bar musical accents: Ride Bell, Open Hat barks, Tom punctuation, Rimshot punches,
    //    and Audio Follow Mode transient accents.
    for (int step = 1; step < fillStart; ++step)
    {
        const float aw = style.accentWeights[static_cast<size_t>(step)];
        const int followSlot = std::clamp((step * 16) / std::max(1, steps), 0, 15);
        const float followSpike = ctx.followActive
            ? ctx.followAccentGrid[static_cast<size_t>(followSlot)] * ctx.followAmount
            : 0.0f;

        const float triggerProb = std::clamp(
            (aw * 0.35f + followSpike * 0.70f) * accentAmt * (0.4f + 0.8f * ctx.energy),
            0.0f, 0.85f);
        if (triggerProb < 0.05f || stepRand(ctx, step, 0x6100u) >= triggerProb)
            continue;

        const double beatPos = static_cast<double>(step) * stepBeats;
        const float choice = stepRand(ctx, step, 0x6200u);

        DrumPiece accentPiece = DrumPiece::HiHatOpen;
        if (choice < 0.28f && isPieceEnabled(DrumPiece::TomFloor, ctx.familyEnabled) && style.tomAccentBias > 0.2f)
            accentPiece = (choice < 0.14f) ? DrumPiece::TomFloor : DrumPiece::TomMid;
        else if (choice < 0.55f && isPieceEnabled(DrumPiece::RideBell, ctx.familyEnabled))
            accentPiece = DrumPiece::RideBell;
        else if (choice < 0.80f && isPieceEnabled(DrumPiece::SnareRimshot, ctx.familyEnabled))
            accentPiece = DrumPiece::SnareRimshot;
        else if (isPieceEnabled(DrumPiece::HiHatOpen, ctx.familyEnabled))
            accentPiece = DrumPiece::HiHatOpen;
        else
            continue;

        DrumEvent ev;
        ev.beatPosition = beatPos;
        ev.piece = accentPiece;
        ev.limb = drummer.leftHanded ? Limb::LeftHand : Limb::RightHand;
        ev.layer = EventLayer::Accent;
        ev.stepIndex = static_cast<uint8_t>(step);
        ev.velocity = std::clamp(0.74f + 0.24f * ctx.energy + followSpike * 0.15f, 0.55f, 1.0f);
        ev.flam = (accentPiece == DrumPiece::SnareRimshot || accentPiece == DrumPiece::TomFloor)
                  && (stepRand(ctx, step, 0x6333u) < drummer.flamTendency * 0.5f);
        candidates.add(ev);
    }
}

void GrooveComposer::generateFillLayer(const CompositionContext& ctx,
                                       const StyleModel& style,
                                       const DrummerModel& drummer,
                                       ComposedBar& candidates) const noexcept
{
    if (!ctx.fillActive)
        return;

    const int steps = style.subdivisions;
    const double stepBeats = candidates.barLengthBeats / static_cast<double>(steps);
    const int stepsPerBeat = steps / 4; // 4 for 16ths, 3 for triplets

    int fillBeatsThisBar = std::clamp(ctx.fillLengthBeats, 1, 8);
    if (fillBeatsThisBar > 4)
        fillBeatsThisBar = 4; // 2-bar fill covers full bar on bar 0 and bar 1

    const int fillSteps = std::clamp(fillBeatsThisBar * stepsPerBeat, 1, steps);
    const int startStep = std::max(0, steps - fillSteps);
    candidates.isFillBar = true;
    candidates.fillStartStep = static_cast<uint8_t>(startStep);

    const float intensity = std::clamp(ctx.fillIntensity * (0.55f + 0.65f * drummer.fillBusyness), 0.15f, 1.0f);

    // Choose fill phrasing vocabulary matching active Style & Drummer.
    FillVocabulary vocab = style.fillVocabulary;
    if (drummer.fillSyncopation > 0.78f && stepRand(ctx, startStep, 0x7001u) < 0.45f)
        vocab = FillVocabulary::LinearGroove;

    const bool hasToms   = isPieceEnabled(DrumPiece::TomHigh, ctx.familyEnabled);
    const bool hasSnare  = isPieceEnabled(DrumPiece::Snare, ctx.familyEnabled);
    const bool hasKick   = isPieceEnabled(DrumPiece::Kick, ctx.familyEnabled);
    const bool hasCymbal = isPieceEnabled(DrumPiece::Crash1, ctx.familyEnabled);
    const bool hasHat    = isPieceEnabled(DrumPiece::HiHatClosed, ctx.familyEnabled);

    if (!hasToms && !hasSnare && !hasKick && !hasCymbal && !hasHat)
        return;

    auto pickEnabledFallback = [&](DrumPiece& outPiece, Limb& outLimb) noexcept -> bool
    {
        if (hasSnare)  { outPiece = DrumPiece::Snare;       return true; }
        if (hasToms)   { outPiece = DrumPiece::TomFloor;    return true; }
        if (hasKick)   { outPiece = DrumPiece::Kick; outLimb = Limb::RightFoot; return true; }
        if (hasCymbal) { outPiece = DrumPiece::Ride;        return true; }
        if (hasHat)    { outPiece = DrumPiece::HiHatClosed; return true; }
        return false;
    };

    const std::array<DrumPiece, 4> tomCascade = {
        DrumPiece::TomHigh, DrumPiece::TomMid, DrumPiece::TomLow, DrumPiece::TomFloor
    };

    for (int step = startStep; step < steps; ++step)
    {
        const int rel = step - startStep;
        const float progress = static_cast<float>(rel) / static_cast<float>(std::max(1, fillSteps - 1));
        const double beatPos = static_cast<double>(step) * stepBeats;
        const float r = stepRand(ctx, step, 0x7100u + static_cast<uint32_t>(ctx.fillBarOffset * 97));

        // Crescendo velocity contour into the next bar's downbeat!
        const float baseVel = std::clamp(0.58f + 0.36f * progress + 0.12f * intensity, 0.35f, 1.0f);

        // Density gate scales with fill intensity; always anchor the first and last fill hits.
        const bool isEdge = (step == startStep || step == steps - 1 || step == steps - 2);
        const float densityProb = isEdge ? 0.96f : std::clamp(0.32f + 0.66f * intensity, 0.25f, 0.98f);
        if (r > densityProb)
            continue;

        DrumEvent ev;
        ev.beatPosition = beatPos;
        ev.layer = EventLayer::Fill;
        ev.stepIndex = static_cast<uint8_t>(step);
        ev.velocity = baseVel;

        switch (vocab)
        {
            case FillVocabulary::TomCascade:
            {
                // Snare pickup -> descending High -> Mid -> Low -> Floor tom cascade + kick punctuation.
                if (progress < 0.25f && hasSnare)
                {
                    ev.piece = (rel == 0 && stepRand(ctx, step, 0x7201u) < 0.5f)
                        ? DrumPiece::SnareRimshot : DrumPiece::Snare;
                }
                else if (hasToms)
                {
                    const int tomIdx = std::clamp(static_cast<int>(progress * 3.99f), 0, 3);
                    ev.piece = tomCascade[static_cast<size_t>(tomIdx)];
                }
                else if (hasSnare)
                {
                    ev.piece = DrumPiece::Snare;
                }
                else if (!pickEnabledFallback(ev.piece, ev.limb))
                {
                    break;
                }
                ev.flam = (step == steps - 1 && stepRand(ctx, step, 0x7211u) < drummer.flamTendency);
                candidates.add(ev);

                // Occasional kick under final two hits for rock/pop weight.
                if (hasKick && ev.piece != DrumPiece::Kick && progress > 0.65f && (rel % 3 == 0))
                {
                    DrumEvent k = ev;
                    k.piece = DrumPiece::Kick;
                    k.limb = Limb::RightFoot;
                    k.velocity = std::clamp(baseVel * 0.92f, 0.45f, 1.0f);
                    k.flam = false;
                    candidates.add(k);
                }
                break;
            }

            case FillVocabulary::SnareRoll:
            {
                // Building snare roll with ghosted inner notes & rimshot/floor-tom climax.
                if (step == steps - 1 && hasToms && stepRand(ctx, step, 0x7301u) < 0.45f)
                    ev.piece = DrumPiece::TomFloor;
                else if (hasSnare)
                    ev.piece = (progress > 0.85f && intensity > 0.7f) ? DrumPiece::SnareRimshot : DrumPiece::Snare;
                else if (!pickEnabledFallback(ev.piece, ev.limb))
                    break;

                // Dynamic roll swell: softer middle strokes, accented downbeats & ending.
                const bool onBeat = (step % stepsPerBeat) == 0;
                ev.velocity = std::clamp(baseVel * (onBeat || progress > 0.8f ? 1.05f : 0.72f), 0.30f, 1.0f);
                ev.flam = (step == steps - 1 && drummer.flamTendency > 0.2f);
                candidates.add(ev);
                break;
            }

            case FillVocabulary::LinearGroove:
            {
                // Linear funk/fusion pattern: never hands + kick together; weaves K-S-T-K-S-H-T-F.
                const int mod = (rel + (ctx.barIndex & 3)) % 6;
                if ((mod == 2 || mod == 5) && hasKick)
                {
                    ev.piece = DrumPiece::Kick;
                    ev.limb = Limb::RightFoot;
                }
                else if (mod == 0 && hasSnare)
                {
                    ev.piece = (progress > 0.6f) ? DrumPiece::SnareRimshot : DrumPiece::Snare;
                }
                else if (mod == 3 && hasHat)
                {
                    ev.piece = DrumPiece::HiHatOpen;
                }
                else if (hasToms)
                {
                    const int t = std::clamp(static_cast<int>(progress * 3.99f), 0, 3);
                    ev.piece = tomCascade[static_cast<size_t>(t)];
                }
                else if (!pickEnabledFallback(ev.piece, ev.limb))
                {
                    break;
                }
                candidates.add(ev);
                break;
            }

            case FillVocabulary::SyncopatedKickHand:
            {
                // Hip-hop / modern groove fills: syncopated kick doubles + crisp snare/hat/tom stabs.
                if ((rel % 3 == 1) && hasKick)
                {
                    ev.piece = DrumPiece::Kick;
                    ev.limb = Limb::RightFoot;
                }
                else if (rel % 4 == 0 && hasSnare)
                {
                    ev.piece = DrumPiece::Snare;
                }
                else if (hasToms && progress > 0.45f)
                {
                    ev.piece = tomCascade[static_cast<size_t>(std::clamp(static_cast<int>(progress * 3.5f), 0, 3))];
                }
                else if (hasHat)
                {
                    ev.piece = DrumPiece::HiHatOpen;
                }
                else if (!pickEnabledFallback(ev.piece, ev.limb))
                {
                    break;
                }
                candidates.add(ev);
                break;
            }

            case FillVocabulary::JazzComping:
            {
                // Triplet jazz phrasing: snare + high/floor tom conversation + ride/crash punctuation.
                const float sel = stepRand(ctx, step, 0x7501u);
                if (sel < 0.35f && hasSnare)
                    ev.piece = DrumPiece::Snare;
                else if (sel < 0.72f && hasToms)
                    ev.piece = (sel < 0.54f) ? DrumPiece::TomHigh : DrumPiece::TomFloor;
                else if (sel < 0.88f && hasKick)
                {
                    ev.piece = DrumPiece::Kick;
                    ev.limb = Limb::RightFoot;
                }
                else if (hasCymbal)
                    ev.piece = DrumPiece::Ride;
                else if (!pickEnabledFallback(ev.piece, ev.limb))
                    break;
                ev.velocity = std::clamp(baseVel * (0.68f + 0.32f * sel), 0.28f, 0.96f);
                candidates.add(ev);
                break;
            }

            case FillVocabulary::LatinCascara:
            {
                // Syncopated Afro-Cuban tom/timbale-like fill with rimshots & bell accents.
                if (rel % 3 == 0 && hasSnare)
                    ev.piece = DrumPiece::SnareRimshot;
                else if (hasToms)
                    ev.piece = tomCascade[static_cast<size_t>(rel & 3)];
                else if (hasCymbal)
                    ev.piece = DrumPiece::RideBell;
                else if (!pickEnabledFallback(ev.piece, ev.limb))
                    break;
                candidates.add(ev);
                break;
            }

            case FillVocabulary::PunkDrive:
            {
                // Aggressive snare + floor tom unison slams & fast kick pickups.
                if (progress < 0.5f && hasSnare)
                    ev.piece = DrumPiece::SnareRimshot;
                else if (hasToms)
                    ev.piece = (progress < 0.78f) ? DrumPiece::TomMid : DrumPiece::TomFloor;
                else if (!pickEnabledFallback(ev.piece, ev.limb))
                    break;
                ev.velocity = std::clamp(baseVel * 1.08f, 0.65f, 1.0f);
                candidates.add(ev);

                if (hasKick && ev.piece != DrumPiece::Kick && (rel & 1) == 0)
                {
                    DrumEvent k = ev;
                    k.piece = DrumPiece::Kick;
                    k.limb = Limb::RightFoot;
                    candidates.add(k);
                }
                break;
            }
        }
    }
}

void GrooveComposer::applyUserEdits(const UserBarEditSet& edits,
                                    const CompositionContext& ctx,
                                    ComposedBar& candidates) const noexcept
{
    const double stepBeats = candidates.barLengthBeats / static_cast<double>(std::max(1, candidates.subdivisions));

    // Note: Do NOT delete procedural candidates by provisional candidate limb for
    // `muteProcedural` before LimbSimulator::solve() — open-handed drummers like Casey
    // reassign candidate hands, so limb mutes are enforced strictly post-solve against
    // resolved limbs. Only replace/compact when inserting explicit `addHit` user edits,
    // and guarantee every UserEdit fits in the 128-event capacity by reclaiming lowest-
    // priority procedural slots if needed.
    int writeIdx = 0;
    for (int j = 0; j < candidates.count; ++j)
    {
        if (!candidates.events[static_cast<size_t>(j)].muted)
        {
            if (writeIdx != j)
                candidates.events[static_cast<size_t>(writeIdx)] = candidates.events[static_cast<size_t>(j)];
            ++writeIdx;
        }
    }
    candidates.count = writeIdx;

    for (int i = 0; i < edits.count; ++i)
    {
        const auto& ed = edits.edits[static_cast<size_t>(i)];
        if (!ed.active)
            continue;
        if (ed.step >= static_cast<uint8_t>(candidates.subdivisions))
            continue;

        if (ed.addHit && isPieceEnabled(ed.piece, ctx.familyEnabled))
        {
            // Reclaim capacity from lowest-priority non-UserEdit candidate if full so
            // highest-priority UserEdit hits are never silently dropped.
            if (candidates.count >= ComposedBar::kMaxEvents)
            {
                int victim = -1;
                int lowestLayer = static_cast<int>(EventLayer::UserEdit);
                for (int j = 0; j < candidates.count; ++j)
                {
                    const int lyr = static_cast<int>(candidates.events[static_cast<size_t>(j)].layer);
                    if (lyr < lowestLayer)
                    {
                        lowestLayer = lyr;
                        victim = j;
                    }
                }
                if (victim >= 0)
                {
                    candidates.events[static_cast<size_t>(victim)] = candidates.events[static_cast<size_t>(candidates.count - 1)];
                    --candidates.count;
                }
            }

            DrumEvent ev;
            ev.beatPosition   = static_cast<double>(ed.step) * stepBeats;
            ev.piece          = ed.piece;
            ev.limb           = ed.limb;
            ev.velocity       = std::clamp(ed.velocity, 0.05f, 1.0f);
            ev.timingOffsetMs = std::clamp(ed.timingOffsetMs, -30.0f, 30.0f);
            ev.layer          = EventLayer::UserEdit;
            ev.stepIndex      = ed.step;
            candidates.add(ev);
        }
    }
}

LimbSimulationStats GrooveComposer::composeBar(const CompositionContext& ctx,
                                               const StyleLibrary& styles,
                                               const DrummerLibrary& drummers,
                                               const FeelEngine& feelEngine,
                                               const UserBarEditSet* userEdits,
                                               ComposedBar& outBar,
                                               const LimbBoundaryState* prevBarBoundary) const noexcept
{
    const StyleModel& style     = styles.get(ctx.styleIndex);
    const DrummerModel& drummer = drummers.get(ctx.drummerIndex);

    ComposedBar candidates;
    candidates.clear();
    candidates.barIndex       = ctx.barIndex;
    candidates.subdivisions   = style.subdivisions;
    candidates.barLengthBeats = 4.0;
    candidates.styleIndex     = ctx.styleIndex;
    candidates.drummerIndex   = ctx.drummerIndex;
    candidates.sectionIndex   = ctx.sectionIndex;
    candidates.fillStartStep  = static_cast<uint8_t>(style.subdivisions);

    // 1. Real-time fill layer first sets candidates.fillStartStep if fill is active.
    if (ctx.enableFillLayer && ctx.fillActive)
        generateFillLayer(ctx, style, drummer, candidates);

    // 2. Procedural Groove layer (foundational style + drummer rhythm grammar).
    if (ctx.enableGrooveLayer)
        generateGrooveLayer(ctx, style, drummer, candidates);

    // 3. Procedural Accent layer (simultaneously stackable without unrealistic clashes).
    if (ctx.enableAccentLayer)
        generateAccentLayer(ctx, style, drummer, candidates);

    // 4. Limb-centric Bar Editor user additions (highest priority).
    if (userEdits != nullptr && userEdits->count > 0)
        applyUserEdits(*userEdits, ctx, candidates);

    // 5. Biomechanical 4-limb playability solver (resolves all layer/reach/boundary conflicts).
    const LimbSimulationStats stats = limbSim_.solve(candidates, drummer, ctx.bpm, outBar, prevBarBoundary);

    // 5b. Enforce user muteProcedural edits strictly against final resolved limbs
    //     so neither open-handed assignment nor hand reassignment breaks lane mutes.
    if (userEdits != nullptr && userEdits->count > 0 && outBar.count > 0)
    {
        int writeIdx = 0;
        for (int j = 0; j < outBar.count; ++j)
        {
            const auto& ev = outBar.events[static_cast<size_t>(j)];
            bool suppressed = false;
            if (ev.layer != EventLayer::UserEdit)
            {
                for (int i = 0; i < userEdits->count; ++i)
                {
                    const auto& ed = userEdits->edits[static_cast<size_t>(i)];
                    if (ed.active && ed.muteProcedural && ev.stepIndex == ed.step && ev.limb == ed.limb)
                    {
                        suppressed = true;
                        break;
                    }
                }
            }
            if (!suppressed)
            {
                if (writeIdx != j)
                    outBar.events[static_cast<size_t>(writeIdx)] = ev;
                ++writeIdx;
            }
        }
        outBar.count = writeIdx;
    }

    // 6. Advanced feel modeling (pocket delays, push/pull, swing, power/timing variation)
    //    with post-feel playability preservation.
    feelEngine.apply(outBar, style, drummer, ctx.feel, ctx.bpm, prevBarBoundary);

    return stats;
}

} // namespace groovemind
