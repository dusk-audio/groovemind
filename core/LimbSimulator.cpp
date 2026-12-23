// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "LimbSimulator.hpp"

#include <algorithm>
#include <cmath>

namespace groovemind
{

namespace
{
constexpr double kSimultaneousEpsilonSec = 0.006; // 6 ms simultaneity window
constexpr double kMaxSamePieceRateBoost  = 1.28;  // Rebound double-stroke on same drum is slightly faster

bool isHandLimb(Limb l) noexcept
{
    return l == Limb::RightHand || l == Limb::LeftHand;
}

Limb otherHand(Limb l) noexcept
{
    return (l == Limb::RightHand) ? Limb::LeftHand : Limb::RightHand;
}

int layerPriority(EventLayer layer) noexcept
{
    return static_cast<int>(layer);
}

// Whether the hit takes one of the drummer's limbs for itself.
bool occupiesLimb(const DrumEvent& ev) noexcept
{
    return !ev.muted && !ev.overdub && !isSustained(ev.piece);
}
} // namespace

Limb LimbSimulator::preferredHandFor(DrumPiece piece,
                                     const DrummerModel& drummer,
                                     bool preferAlternate,
                                     Limb lastHandUsed) noexcept
{
    const Limb leadHand  = drummer.leftHanded ? Limb::LeftHand  : Limb::RightHand;
    const Limb snareHand = drummer.leftHanded ? Limb::RightHand : Limb::LeftHand;

    if (preferAlternate && isHandLimb(lastHandUsed))
        return otherHand(lastHandUsed);

    switch (piece)
    {
        case DrumPiece::HiHatClosed:
        case DrumPiece::HiHatOpen:
            return drummer.openHandedGroove ? snareHand : leadHand;

        case DrumPiece::Ride:
        case DrumPiece::RideBell:
        case DrumPiece::Crash2:
        case DrumPiece::TomLow:
        case DrumPiece::TomFloor:
            return leadHand;

        case DrumPiece::Snare:
        case DrumPiece::SnareRimshot:
        case DrumPiece::SnareSidestick:
        case DrumPiece::BrushSweep:
        case DrumPiece::BrushSwirl:
        case DrumPiece::Crash1:
        case DrumPiece::AuxPerc:
            return snareHand;

        case DrumPiece::TomHigh:
            return snareHand;
        case DrumPiece::TomMid:
            return leadHand;

        case DrumPiece::Kick:
            return Limb::RightFoot;
        case DrumPiece::HiHatPedal:
            return Limb::LeftFoot;
        default:
            return leadHand;
    }
}

double LimbSimulator::requiredLimbIntervalSec(DrumPiece fromPiece,
                                              DrumPiece toPiece,
                                              Limb limb,
                                              const DrummerModel& drummer) noexcept
{
    const bool hand = isHandLimb(limb);
    const double baseMaxRate = hand ? static_cast<double>(drummer.maxHandRateHz)
                                    : static_cast<double>(drummer.maxFootRateHz);
    const bool samePiece = (fromPiece == toPiece);
    const double effectiveRate = samePiece ? (baseMaxRate * kMaxSamePieceRateBoost) : baseMaxRate;
    const double minStrokeInterval = 1.0 / std::max(1.0, effectiveRate);

    if (samePiece)
        return std::max(kSimultaneousEpsilonSec, minStrokeInterval);

    const Vec3 fromPos = piecePosition3D(fromPiece, drummer.leftHanded);
    const Vec3 toPos   = piecePosition3D(toPiece, drummer.leftHanded);
    const double distM = static_cast<double>(fromPos.distanceTo(toPos));
    const double speed = hand ? static_cast<double>(drummer.handReachSpeedMps)
                              : static_cast<double>(drummer.footReachSpeedMps);
    const double travelTime = distM / std::max(0.5, speed);
    return std::max(kSimultaneousEpsilonSec, std::max(minStrokeInterval, travelTime + 0.015));
}

bool LimbSimulator::canLimbReach(const LimbState& state,
                                 double timeSec,
                                 DrumPiece targetPiece,
                                 Limb limb,
                                 const DrummerModel& drummer) noexcept
{
    if (!state.hasPrev)
        return true;

    const double dt = timeSec - state.lastSec;
    if (dt < kSimultaneousEpsilonSec)
        return false;

    const double req = requiredLimbIntervalSec(state.lastPiece, targetPiece, limb, drummer);
    return (dt + 1e-6 >= req);
}

LimbBoundaryState LimbSimulator::extractTerminalState(const ComposedBar& bar,
                                                      const DrummerModel& drummer,
                                                      double bpm,
                                                      bool usePlayedBeat) noexcept
{
    LimbBoundaryState state{};
    const double safeBpm    = std::clamp(bpm, 30.0, 300.0);
    const double secPerBeat = 60.0 / safeBpm;
    const double barDurSec  = bar.barLengthBeats * secPerBeat;

    std::array<double, kNumLimbs> latestSec = { -10.0, -10.0, -10.0, -10.0 };
    for (int i = 0; i < bar.count; ++i)
    {
        const auto& ev = bar.events[static_cast<size_t>(i)];
        if (!occupiesLimb(ev))
            continue;
        const size_t lIdx = static_cast<size_t>(ev.limb);
        if (lIdx >= kNumLimbs)
            continue;
        const double beat = usePlayedBeat ? ev.playedBeat : ev.beatPosition;
        const double tSec = beat * secPerBeat;
        if (!state.limbs[lIdx].hasPrev || tSec >= latestSec[lIdx])
        {
            latestSec[lIdx]                  = tSec;
            state.limbs[lIdx].hasPrev        = true;
            state.limbs[lIdx].secBeforeBarStart = std::max(0.0, barDurSec - tSec);
            state.limbs[lIdx].piece          = ev.piece;
            state.limbs[lIdx].pos            = piecePosition3D(ev.piece, drummer.leftHanded);
        }
    }
    return state;
}

LimbSimulationStats LimbSimulator::solve(const ComposedBar& candidates,
                                         const DrummerModel& drummer,
                                         double bpm,
                                         ComposedBar& outBar,
                                         const LimbBoundaryState* prevBarBoundary,
                                         const UserBarEditSet* userEdits,
                                         bool candidatesSolved) const noexcept
{
    LimbSimulationStats stats{};
    outBar.clear();
    outBar.barIndex       = candidates.barIndex;
    outBar.subdivisions   = candidates.subdivisions;
    outBar.barLengthBeats = candidates.barLengthBeats;
    outBar.isFillBar      = candidates.isFillBar;
    outBar.fillStartStep  = candidates.fillStartStep;
    outBar.styleIndex     = candidates.styleIndex;
    outBar.drummerIndex   = candidates.drummerIndex;
    outBar.sectionIndex   = candidates.sectionIndex;

    const double safeBpm    = std::clamp(bpm, 30.0, 300.0);
    const double secPerBeat = 60.0 / safeBpm;

    // Copy non-muted candidates into local fixed array and sort by:
    //   1) layer priority descending (UserEdit > Fill > Accent > Groove) so
    //      higher-priority hits claim limbs across the ENTIRE stroke-conflict
    //      interval, not only on exact-time ties! Anchors come right after the user's hits.
    //   2) quantized beat time ascending within each priority tier
    //   3) velocity descending
    std::array<DrumEvent, ComposedBar::kMaxEvents> sorted{};
    int n = 0;
    for (int i = 0; i < candidates.count && n < ComposedBar::kMaxEvents; ++i)
    {
        const auto& ev = candidates.events[static_cast<size_t>(i)];
        if (occupiesLimb(ev))
            sorted[static_cast<size_t>(n++)] = ev;
    }

    auto rank = [](const DrumEvent& ev) noexcept {
        const bool ahead = ev.anchor && ev.layer != EventLayer::UserEdit;
        return ahead ? 2 * layerPriority(EventLayer::UserEdit) - 1 : 2 * layerPriority(ev.layer);
    };
    stableInsertionSort(sorted.begin(), sorted.begin() + n,
                        [&](const DrumEvent& a, const DrumEvent& b) {
                            if (rank(a) != rank(b))
                                return rank(a) > rank(b);
                            if (std::abs(a.beatPosition - b.beatPosition) > 1e-4)
                                return a.beatPosition < b.beatPosition;
                            return a.velocity > b.velocity;
                        });

    // A silenced hit (muted by the user, or replaced by the user's own hit on the same
    // step + limb) stays in `outBar` flagged `muted` until every candidate is placed.
    // Round 1 treats it like any other hit, so silencing one hit never moves another to a
    // different limb. Round 2 looks past it and retries the rejected candidates, so a
    // silenced hit cannot keep a playable one out.
    bool seeSilenced = true;
    bool anySilenced = false;
    auto isIgnored = [&](const DrumEvent& existing) noexcept -> bool
    {
        return existing.muted && !seeSilenced;
    };

    // Helper: true when `ev` is procedural and `existing` is the user's own hit in the same step.
    // On the same limb the user's hit replaces `ev`, so it must not push `ev` to the other hand.
    auto isReplacedBy = [](const DrumEvent& ev, const DrumEvent& existing) noexcept -> bool
    {
        return ev.layer != EventLayer::UserEdit && existing.layer == EventLayer::UserEdit
            && ev.stepIndex == existing.stepIndex;
    };

    // Helper: check whether placing `ev` at `timeSec` on `limb` satisfies all
    // already-accepted higher/equal-priority hits on `limb` (predecessor,
    // successor, and previous-bar boundary).
    auto fitsLimb = [&](Limb limb, double timeSec, const DrumEvent& ev) noexcept -> bool
    {
        const DrumPiece piece = ev.piece;
        const size_t lIdx = static_cast<size_t>(limb);
        if (prevBarBoundary != nullptr && prevBarBoundary->limbs[lIdx].hasPrev)
        {
            const auto& b = prevBarBoundary->limbs[lIdx];
            LimbState prevSt;
            prevSt.hasPrev   = true;
            prevSt.lastSec   = -b.secBeforeBarStart;
            prevSt.lastPiece = b.piece;
            prevSt.lastPos   = b.pos;
            if (!canLimbReach(prevSt, timeSec, piece, limb, drummer))
                return false;
        }

        for (int j = 0; j < outBar.count; ++j)
        {
            const auto& existing = outBar.events[static_cast<size_t>(j)];
            if (existing.limb != limb || isIgnored(existing) || isReplacedBy(ev, existing))
                continue;
            const double existSec = existing.beatPosition * secPerBeat;
            if (std::abs(timeSec - existSec) < kSimultaneousEpsilonSec)
                return false;
            if (existSec < timeSec)
            {
                const double req = requiredLimbIntervalSec(existing.piece, piece, limb, drummer);
                if ((timeSec - existSec) + 1e-6 < req)
                    return false;
            }
            else
            {
                const double req = requiredLimbIntervalSec(piece, existing.piece, limb, drummer);
                if ((existSec - timeSec) + 1e-6 < req)
                    return false;
            }
        }
        return true;
    };

    // Helper: find the most recent accepted event on `limb` strictly before `timeSec`.
    auto findPrevOnLimb = [&](Limb limb, double timeSec, double& outPrevSec) noexcept -> bool
    {
        bool found = false;
        double best = -1e9;
        for (int j = 0; j < outBar.count; ++j)
        {
            const auto& existing = outBar.events[static_cast<size_t>(j)];
            if (existing.limb != limb || isIgnored(existing))
                continue;
            const double existSec = existing.beatPosition * secPerBeat;
            if (existSec < timeSec && (!found || existSec > best))
            {
                best  = existSec;
                found = true;
            }
        }
        if (found)
            outPrevSec = best;
        return found;
    };

    // Helper: find the most recently used hand strictly before `timeSec` for sticking alternation.
    auto findLastHandBefore = [&](double timeSec) noexcept -> Limb
    {
        Limb bestHand = drummer.leftHanded ? Limb::RightHand : Limb::LeftHand;
        double bestSec = -1e9;
        for (int j = 0; j < outBar.count; ++j)
        {
            const auto& existing = outBar.events[static_cast<size_t>(j)];
            if (!isHandLimb(existing.limb) || isIgnored(existing))
                continue;
            const double existSec = existing.beatPosition * secPerBeat;
            if (existSec < timeSec && existSec > bestSec)
            {
                bestSec  = existSec;
                bestHand = existing.limb;
            }
        }
        return bestHand;
    };

    // Helper: add `ev` on its resolved limb. A procedural hit that resolves onto a lane the
    // user muted, or one that holds the user's own hit, is added silenced.
    auto addOnLimb = [&](DrumEvent ev, Limb limb) noexcept -> bool
    {
        ev.limb = limb;
        if (ev.layer != EventLayer::UserEdit)
        {
            const UserLimbEdit* edit = (userEdits != nullptr) ? userEdits->find(ev.stepIndex, limb) : nullptr;
            ev.muted = (edit != nullptr && edit->muteProcedural);
            for (int j = 0; j < outBar.count && !ev.muted; ++j)
            {
                const auto& existing = outBar.events[static_cast<size_t>(j)];
                ev.muted = (existing.limb == limb && isReplacedBy(ev, existing));
            }
        }
        if (!outBar.add(ev))
            return false;
        if (ev.muted)
            anySilenced = true;
        else
            ++stats.acceptedEvents;
        return true;
    };

    // Resolve one candidate against everything placed so far; false when it cannot be played.
    auto place = [&](const DrumEvent& ev) noexcept -> bool
    {
        const double timeSec = ev.beatPosition * secPerBeat;
        const auto& info = getPieceInfo(ev.piece);

        // 1. Hi-hat physical exclusivity at the same instant against ALL accepted hits:
        //    Cannot play HiHatOpen simultaneously with HiHatClosed or HiHatPedal.
        if (info.family == DrumFamily::HiHat)
        {
            for (int j = 0; j < outBar.count; ++j)
            {
                const auto& existing = outBar.events[static_cast<size_t>(j)];
                if (pieceToFamily(existing.piece) != DrumFamily::HiHat || isIgnored(existing))
                    continue;
                if (std::abs(timeSec - existing.beatPosition * secPerBeat) < kSimultaneousEpsilonSec)
                {
                    if ((ev.piece == DrumPiece::HiHatOpen) != (existing.piece == DrumPiece::HiHatOpen)
                        || ev.piece == existing.piece)
                    {
                        ++stats.hatChokeResolved;
                        return false;
                    }
                }
            }
        }

        // 2. Foot pieces map strictly to RF (Kick) or LF (HiHatPedal).
        if (info.isFootPiece)
        {
            const Limb foot = (ev.piece == DrumPiece::Kick) ? Limb::RightFoot : Limb::LeftFoot;
            return (ev.asPlayed || fitsLimb(foot, timeSec, ev)) && addOnLimb(ev, foot);
        }

        // 3. Hand pieces: determine primary candidate hand and fallback alternate hand.
        const bool userPinnedHand   = (ev.layer == EventLayer::UserEdit && isHandLimb(ev.limb));
        const bool keepsHand        = userPinnedHand || ((candidatesSolved || ev.keepHand) && isHandLimb(ev.limb));
        const bool isFillOrFastRoll = (ev.layer == EventLayer::Fill);
        const Limb lastHandUsed     = findLastHandBefore(timeSec);

        Limb primaryHand = keepsHand
            ? ev.limb
            : preferredHandFor(ev.piece, drummer, isFillOrFastRoll, lastHandUsed);
        Limb altHand = otherHand(primaryHand);

        // If the primary hand just struck within a fast 16th interval on a tom/snare,
        // naturally alternate hands for fluid drummer sticking.
        if (!keepsHand && (info.family == DrumFamily::Snare || info.family == DrumFamily::Tom))
        {
            double pPrevSec = -10.0;
            if (findPrevOnLimb(primaryHand, timeSec, pPrevSec) && (timeSec - pPrevSec) < 0.16)
            {
                if (fitsLimb(altHand, timeSec, ev))
                    std::swap(primaryHand, altHand);
            }
        }

        Limb chosenHand = primaryHand;
        if (!fitsLimb(primaryHand, timeSec, ev))
        {
            const bool altFits = !userPinnedHand && fitsLimb(altHand, timeSec, ev);
            if (!altFits && !ev.asPlayed)
                return false;
            if (altFits)
                chosenHand = altHand;
        }

        // Prevent duplicate simultaneous non-flam strikes on the exact same drum piece.
        for (int j = 0; j < outBar.count; ++j)
        {
            const auto& prev = outBar.events[static_cast<size_t>(j)];
            if (std::abs(prev.beatPosition - ev.beatPosition) * secPerBeat < kSimultaneousEpsilonSec
                && prev.piece == ev.piece && !ev.flam && !isIgnored(prev))
                return false;
        }

        if (!addOnLimb(ev, chosenHand))
            return false;
        if (chosenHand != primaryHand)
            ++stats.reassignedLimbs;
        return true;
    };

    std::array<int, ComposedBar::kMaxEvents> rejected{};
    int rejectedCount = 0;
    for (int i = 0; i < n; ++i)
    {
        if (!place(sorted[static_cast<size_t>(i)]))
            rejected[static_cast<size_t>(rejectedCount++)] = i;
    }

    if (anySilenced)
    {
        seeSilenced = false;
        stats.hatChokeResolved = 0; // every choked candidate is judged again below
        int stillRejected = 0;
        for (int r = 0; r < rejectedCount; ++r)
        {
            if (!place(sorted[static_cast<size_t>(rejected[static_cast<size_t>(r)])]))
                ++stillRejected;
        }
        rejectedCount = stillRejected;

        int kept = 0;
        for (int j = 0; j < outBar.count; ++j)
        {
            if (!outBar.events[static_cast<size_t>(j)].muted)
                outBar.events[static_cast<size_t>(kept++)] = outBar.events[static_cast<size_t>(j)];
        }
        outBar.count = kept;
    }
    stats.droppedConflicts = rejectedCount;

    // A swirl stops for those steps of its hand that the user silenced.
    auto addSwirl = [&](const DrumEvent& swirl) noexcept
    {
        const double stepBeats = candidates.barLengthBeats / static_cast<double>(std::max(1, candidates.subdivisions));
        const double end = swirl.playedBeat + static_cast<double>(swirl.lengthBeats);
        double from = swirl.playedBeat;
        auto stirUntil = [&](double to) noexcept {
            if (to <= from)
                return;
            DrumEvent part    = swirl;
            part.playedBeat   = from;
            part.beatPosition = from; // the feel pass goes back to it
            part.stepIndex    = static_cast<uint8_t>(from / stepBeats + 1e-6);
            part.lengthBeats  = static_cast<float>(to - from);
            outBar.add(part);
        };
        for (int st = 0; st < candidates.subdivisions && userEdits != nullptr; ++st)
        {
            const UserLimbEdit* edit = userEdits->find(static_cast<uint8_t>(st), swirl.limb);
            if (edit == nullptr || !edit->muteProcedural || edit->addHit)
                continue;
            stirUntil(std::min(end, st * stepBeats));
            from = std::max(from, (st + 1) * stepBeats);
        }
        stirUntil(end);
    };
    for (int i = 0; i < candidates.count; ++i)
    {
        const auto& ev = candidates.events[static_cast<size_t>(i)];
        if (ev.muted || occupiesLimb(ev))
            continue;
        if (isSustained(ev.piece))
            addSwirl(ev);
        else
            outBar.add(ev);
    }

    // Restore chronological nominal beat order for downstream consumers.
    stableInsertionSort(outBar.events.begin(), outBar.events.begin() + outBar.count,
                        [](const DrumEvent& a, const DrumEvent& b) {
                            if (std::abs(a.beatPosition - b.beatPosition) > 1e-6)
                                return a.beatPosition < b.beatPosition;
                            return static_cast<int>(a.limb) < static_cast<int>(b.limb);
                        });

    return stats;
}

void LimbSimulator::enforcePerformedPlayability(ComposedBar& bar,
                                                const DrummerModel& drummer,
                                                double bpm,
                                                const LimbBoundaryState* prevBarBoundary) noexcept
{
    if (bar.count <= 0)
        return;

    const double safeBpm    = std::clamp(bpm, 30.0, 300.0);
    const double secPerBeat = 60.0 / safeBpm;
    const double barEndSec  = (bar.barLengthBeats - 1e-4) * secPerBeat;

    // Enforce per-limb stroke-rate & reach limits on performed times (`playedBeat`).
    // Because the bar already passed solve() on nominal `beatPosition`, clamping
    // conflicting opposing nudges back toward playable spacing preserves every
    // already-valid zero-nudge event unchanged.
    for (int l = 0; l < kNumLimbs; ++l)
    {
        const auto limb = static_cast<Limb>(l);
        std::array<int, ComposedBar::kMaxEvents> indices{};
        int count = 0;
        for (int i = 0; i < bar.count; ++i)
        {
            const auto& ev = bar.events[static_cast<size_t>(i)];
            if (occupiesLimb(ev) && ev.limb == limb)
                indices[static_cast<size_t>(count++)] = i;
        }
        if (count == 0)
            continue;

        // Sort limb events by nominal beatPosition (their solved order).
        stableInsertionSort(indices.begin(), indices.begin() + count,
                            [&](int ia, int ib) {
                                return bar.events[static_cast<size_t>(ia)].beatPosition
                                     < bar.events[static_cast<size_t>(ib)].beatPosition;
                            });

        // 1. Respect optional previous-bar boundary on event 0.
        double prevFloorSec = 0.0;
        if (prevBarBoundary != nullptr && prevBarBoundary->limbs[static_cast<size_t>(l)].hasPrev)
        {
            const auto& b = prevBarBoundary->limbs[static_cast<size_t>(l)];
            auto& ev0 = bar.events[static_cast<size_t>(indices[0])];
            const double req0 = requiredLimbIntervalSec(b.piece, ev0.piece, limb, drummer) + 1e-4;
            prevFloorSec = std::max(0.0, -b.secBeforeBarStart + req0);
            double t0 = ev0.playedBeat * secPerBeat;
            if (t0 < prevFloorSec && !ev0.asPlayed)
            {
                t0 = std::min(barEndSec, prevFloorSec);
                ev0.playedBeat     = t0 / secPerBeat;
                ev0.timingOffsetMs = static_cast<float>((t0 - ev0.beatPosition * secPerBeat) * 1000.0);
            }
        }

        // 2. Enforce spacing between every adjacent pair (a, b) on this limb.
        for (int k = 1; k < count; ++k)
        {
            auto& evA = bar.events[static_cast<size_t>(indices[static_cast<size_t>(k - 1)])];
            auto& evB = bar.events[static_cast<size_t>(indices[static_cast<size_t>(k)])];

            // The timing inside a recorded fill is what makes it one. Groove hits next to it
            // already kept their distance in solve().
            if (evA.asPlayed || evB.asPlayed)
                continue;

            const double reqSec = requiredLimbIntervalSec(evA.piece, evB.piece, limb, drummer) + 1e-4;
            double tA = evA.playedBeat * secPerBeat;
            double tB = evB.playedBeat * secPerBeat;

            if (tB - tA < reqSec)
            {
                const double deficit = reqSec - (tB - tA);
                double aFloor = prevFloorSec;
                if (k >= 2)
                {
                    const auto& evPrev = bar.events[static_cast<size_t>(indices[static_cast<size_t>(k - 2)])];
                    aFloor = evPrev.playedBeat * secPerBeat
                           + requiredLimbIntervalSec(evPrev.piece, evA.piece, limb, drummer) + 1e-4;
                }

                // Pull evA earlier if it was nudged late (respecting aFloor), then push evB later.
                const double aMaxPull = std::max(0.0, tA - aFloor);
                const double aLate    = std::max(0.0, tA - evA.beatPosition * secPerBeat);
                const double aPull    = std::min(aMaxPull, std::min(deficit * 0.5, aLate > 0.0 ? std::max(aLate, deficit * 0.5) : 0.0));
                tA -= aPull;
                double rem = deficit - aPull;

                const double bHeadroom = std::max(0.0, barEndSec - tB);
                const double bPush = std::min(bHeadroom, rem);
                tB += bPush;
                rem -= bPush;

                if (rem > 1e-6)
                {
                    const double extraPull = std::min(std::max(0.0, tA - aFloor), rem);
                    tA -= extraPull;
                }

                evA.playedBeat     = std::clamp(tA / secPerBeat, 0.0, bar.barLengthBeats - 1e-4);
                evA.timingOffsetMs = static_cast<float>((evA.playedBeat - evA.beatPosition) * secPerBeat * 1000.0);
                evB.playedBeat     = std::clamp(tB / secPerBeat, 0.0, bar.barLengthBeats - 1e-4);
                evB.timingOffsetMs = static_cast<float>((evB.playedBeat - evB.beatPosition) * secPerBeat * 1000.0);
            }
        }
    }

    // Also guard against open/closed hi-hat drifting within the 6 ms exclusivity window after nudges.
    bar.sortByPlayedBeat();
    for (int i = 1; i < bar.count; ++i)
    {
        auto& ev = bar.events[static_cast<size_t>(i)];
        if (ev.muted || pieceToFamily(ev.piece) != DrumFamily::HiHat)
            continue;
        for (int j = i - 1; j >= 0; --j)
        {
            const auto& prev = bar.events[static_cast<size_t>(j)];
            if (prev.muted || pieceToFamily(prev.piece) != DrumFamily::HiHat)
                continue;
            const double dt = (ev.playedBeat - prev.playedBeat) * secPerBeat;
            if (dt >= kSimultaneousEpsilonSec)
                break;
            if ((prev.piece == DrumPiece::HiHatOpen) != (ev.piece == DrumPiece::HiHatOpen))
            {
                const double minSec = std::min(barEndSec, prev.playedBeat * secPerBeat + kSimultaneousEpsilonSec + 5e-4);
                ev.playedBeat     = minSec / secPerBeat;
                ev.timingOffsetMs = static_cast<float>((ev.playedBeat - ev.beatPosition) * secPerBeat * 1000.0);
            }
        }
    }

    fitSwirls(bar, drummer, safeBpm, prevBarBoundary);
    bar.sortByPlayedBeat();
}

namespace
{
// A tap by the stirring hand only takes the brush off the head and puts it down again.
constexpr double kTapLiftSec  = 0.035;
constexpr double kTapReturnSec = 0.085;
constexpr double kShortestSwirlSec = 0.16; // less than that is a scratch, not a swirl

double swirlHandAwaySec(DrumPiece from, DrumPiece to, Limb hand, const DrummerModel& drummer) noexcept
{
    const DrumPiece other = isSustained(from) ? to : from;
    if (pieceToFamily(other) == DrumFamily::Snare)
        return isSustained(from) ? kTapLiftSec : kTapReturnSec;
    return LimbSimulator::requiredLimbIntervalSec(from, to, hand, drummer);
}
} // namespace

void LimbSimulator::fitSwirls(ComposedBar& bar,
                              const DrummerModel& drummer,
                              double bpm,
                              const LimbBoundaryState* prevBarBoundary) noexcept
{
    constexpr int kMaxSwirls = 16;
    std::array<DrumEvent, kMaxSwirls> swirls{};
    int numSwirls = 0, kept = 0;
    for (int i = 0; i < bar.count; ++i)
    {
        const DrumEvent ev = bar.events[static_cast<size_t>(i)];
        if (!isSustained(ev.piece) || ev.muted)
            bar.events[static_cast<size_t>(kept++)] = ev;
        else if (numSwirls < kMaxSwirls)
            swirls[static_cast<size_t>(numSwirls++)] = ev;
    }
    bar.count = kept;

    const double beatsPerSec = bpm / 60.0;
    for (int k = 0; k < numSwirls; ++k)
    {
        const DrumEvent& swirl = swirls[static_cast<size_t>(k)];
        const double end = std::min(bar.barLengthBeats, swirl.playedBeat + static_cast<double>(swirl.lengthBeats));
        double from = swirl.playedBeat;
        if (prevBarBoundary != nullptr && isHandLimb(swirl.limb))
        {
            const auto& last = prevBarBoundary->limbs[static_cast<size_t>(swirl.limb)];
            if (last.hasPrev && last.piece != DrumPiece::BrushSweep)
                from = std::max(from, (swirlHandAwaySec(last.piece, swirl.piece, swirl.limb, drummer) - last.secBeforeBarStart) * beatsPerSec);
        }

        // Walk from one hit of this hand to the next. Sweeps are part of the stirring.
        while (from < end)
        {
            double away = end, back = end;
            for (int i = 0; i < kept; ++i)
            {
                const auto& ev = bar.events[static_cast<size_t>(i)];
                if (!occupiesLimb(ev) || ev.limb != swirl.limb || ev.piece == DrumPiece::BrushSweep)
                    continue;
                const double leaves  = ev.playedBeat - swirlHandAwaySec(swirl.piece, ev.piece, swirl.limb, drummer) * beatsPerSec;
                const double returns = ev.playedBeat + swirlHandAwaySec(ev.piece, swirl.piece, swirl.limb, drummer) * beatsPerSec;
                if (returns > from && leaves < away)
                {
                    away = leaves;
                    back = returns;
                }
            }
            if (away - from >= kShortestSwirlSec * beatsPerSec || (from <= 1e-6 && away >= bar.barLengthBeats - 1e-6))
            {
                DrumEvent part = swirl;
                part.playedBeat  = from;
                part.lengthBeats = static_cast<float>(away - from);
                bar.add(part);
            }
            from = std::max(back, from + 1e-6);
        }
    }
}

bool LimbSimulator::verifyPlayableClock(const ComposedBar& bar,
                                        const DrummerModel& drummer,
                                        double bpm,
                                        bool usePlayedBeat,
                                        const LimbBoundaryState* prevBarBoundary) noexcept
{
    const double safeBpm    = std::clamp(bpm, 30.0, 300.0);
    const double secPerBeat = 60.0 / safeBpm;

    // Sort a local copy by the verified clock so out-of-order events can't mask violations.
    std::array<DrumEvent, ComposedBar::kMaxEvents> ordered{};
    int count = 0;
    for (int i = 0; i < bar.count && count < ComposedBar::kMaxEvents; ++i)
    {
        const auto& ev = bar.events[static_cast<size_t>(i)];
        if (occupiesLimb(ev))
            ordered[static_cast<size_t>(count++)] = ev;
    }

    // A hand cannot stir and strike something at the same time.
    for (int i = 0; i < bar.count && usePlayedBeat; ++i)
    {
        const auto& swirl = bar.events[static_cast<size_t>(i)];
        if (!isSustained(swirl.piece) || swirl.muted)
            continue;
        for (int j = 0; j < count; ++j)
        {
            const auto& ev = ordered[static_cast<size_t>(j)];
            if (ev.limb == swirl.limb && ev.piece != DrumPiece::BrushSweep && ev.playedBeat > swirl.playedBeat + 1e-3
                && ev.playedBeat < swirl.playedBeat + static_cast<double>(swirl.lengthBeats) - 1e-3)
                return false;
        }
    }

    stableInsertionSort(ordered.begin(), ordered.begin() + count,
                        [usePlayedBeat](const DrumEvent& a, const DrumEvent& b) {
                            const double ta = usePlayedBeat ? a.playedBeat : a.beatPosition;
                            const double tb = usePlayedBeat ? b.playedBeat : b.beatPosition;
                            return ta < tb;
                        });

    std::array<LimbState, kNumLimbs> states{};
    if (prevBarBoundary != nullptr)
    {
        for (int l = 0; l < kNumLimbs; ++l)
        {
            const auto& b = prevBarBoundary->limbs[static_cast<size_t>(l)];
            if (b.hasPrev)
            {
                states[static_cast<size_t>(l)].hasPrev   = true;
                states[static_cast<size_t>(l)].lastSec   = -b.secBeforeBarStart;
                states[static_cast<size_t>(l)].lastPiece = b.piece;
                states[static_cast<size_t>(l)].lastPos   = b.pos;
            }
        }
    }

    for (int i = 0; i < count; ++i)
    {
        const auto& ev = ordered[static_cast<size_t>(i)];
        const double beat    = usePlayedBeat ? ev.playedBeat : ev.beatPosition;
        const double timeSec = beat * secPerBeat;
        const auto& info     = getPieceInfo(ev.piece);
        if (info.isFootPiece && isHandLimb(ev.limb))
            return false;
        if (!info.isFootPiece && !isHandLimb(ev.limb))
            return false;

        auto& st = states[static_cast<size_t>(ev.limb)];
        if (!canLimbReach(st, timeSec, ev.piece, ev.limb, drummer))
            return false;

        // Verify no simultaneous hi-hat open + closed/pedal contradiction.
        if (info.family == DrumFamily::HiHat)
        {
            for (int j = 0; j < i; ++j)
            {
                const auto& prev = ordered[static_cast<size_t>(j)];
                if (pieceToFamily(prev.piece) != DrumFamily::HiHat)
                    continue;
                const double prevBeat = usePlayedBeat ? prev.playedBeat : prev.beatPosition;
                if (std::abs(prevBeat - beat) * secPerBeat < kSimultaneousEpsilonSec)
                {
                    if ((prev.piece == DrumPiece::HiHatOpen) != (ev.piece == DrumPiece::HiHatOpen))
                        return false;
                }
            }
        }

        st.hasPrev   = true;
        st.lastSec   = timeSec;
        st.lastPiece = ev.piece;
        st.lastPos   = piecePosition3D(ev.piece, drummer.leftHanded);
    }

    return true;
}

bool LimbSimulator::verifyPlayable(const ComposedBar& bar,
                                   const DrummerModel& drummer,
                                   double bpm,
                                   const LimbBoundaryState* prevBarBoundary) noexcept
{
    return verifyPlayableClock(bar, drummer, bpm, false, prevBarBoundary);
}

bool LimbSimulator::verifyPlayablePerformed(const ComposedBar& bar,
                                            const DrummerModel& drummer,
                                            double bpm,
                                            const LimbBoundaryState* prevBarBoundary) noexcept
{
    return verifyPlayableClock(bar, drummer, bpm, true, prevBarBoundary);
}

} // namespace groovemind
