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

    const bool hand = isHandLimb(limb);
    const double baseMaxRate = hand ? static_cast<double>(drummer.maxHandRateHz)
                                    : static_cast<double>(drummer.maxFootRateHz);
    const bool samePiece = (state.lastPiece == targetPiece);
    const double effectiveRate = samePiece ? (baseMaxRate * kMaxSamePieceRateBoost) : baseMaxRate;
    const double minStrokeInterval = 1.0 / std::max(1.0, effectiveRate);

    if (dt + 1e-6 < minStrokeInterval)
        return false;

    if (!samePiece)
    {
        const Vec3 targetPos = piecePosition3D(targetPiece, drummer.leftHanded);
        const double distM = static_cast<double>(state.lastPos.distanceTo(targetPos));
        const double speed = hand ? static_cast<double>(drummer.handReachSpeedMps)
                                  : static_cast<double>(drummer.footReachSpeedMps);
        const double travelTime = distM / std::max(0.5, speed);
        // Require travel time plus minimal stick lift clearance.
        const double requiredTime = std::max(minStrokeInterval, travelTime + 0.015);
        if (dt + 1e-6 < requiredTime)
            return false;
    }

    return true;
}

LimbSimulationStats LimbSimulator::solve(const ComposedBar& candidates,
                                         const DrummerModel& drummer,
                                         double bpm,
                                         ComposedBar& outBar) const noexcept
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

    const double safeBpm = std::clamp(bpm, 30.0, 300.0);
    const double secPerBeat = 60.0 / safeBpm;

    // Copy non-muted candidates into local fixed array and sort by:
    //   1) quantized beat time ascending
    //   2) layer priority descending (UserEdit > Fill > Accent > Groove)
    //   3) velocity descending
    std::array<DrumEvent, ComposedBar::kMaxEvents> sorted{};
    int n = 0;
    for (int i = 0; i < candidates.count && n < ComposedBar::kMaxEvents; ++i)
    {
        const auto& ev = candidates.events[static_cast<size_t>(i)];
        if (!ev.muted)
            sorted[static_cast<size_t>(n++)] = ev;
    }

    stableInsertionSort(sorted.begin(), sorted.begin() + n,
                        [](const DrumEvent& a, const DrumEvent& b) {
                            if (std::abs(a.beatPosition - b.beatPosition) > 1e-4)
                                return a.beatPosition < b.beatPosition;
                            if (layerPriority(a.layer) != layerPriority(b.layer))
                                return layerPriority(a.layer) > layerPriority(b.layer);
                            return a.velocity > b.velocity;
                        });

    // If a Fill or UserEdit hit occurs on the same beat slot as a lower-priority
    // Groove hit that would prevent realistic sticking on the next beat,
    // priority ordering ensures higher-priority layers claim limbs first.
    std::array<LimbState, kNumLimbs> limbStates{};
    Limb lastHandUsed = drummer.leftHanded ? Limb::RightHand : Limb::LeftHand;

    // Track hi-hat state at the current beat cluster so open/closed/pedal never contradict.
    double    lastHatClusterSec = -10.0;
    DrumPiece lastHatPiece      = DrumPiece::HiHatClosed;

    // Also enforce that two hands don't hit the exact same piece at the exact same time
    // unless marked as a flam (which offsets one hand by ~20 ms in FeelEngine).
    for (int i = 0; i < n; ++i)
    {
        DrumEvent ev = sorted[static_cast<size_t>(i)];
        const double timeSec = ev.beatPosition * secPerBeat;
        const auto& info = getPieceInfo(ev.piece);

        // 1. Hi-hat physical exclusivity at the same instant:
        //    Cannot play HiHatOpen simultaneously with HiHatClosed or HiHatPedal.
        if (info.family == DrumFamily::HiHat)
        {
            if (std::abs(timeSec - lastHatClusterSec) < kSimultaneousEpsilonSec)
            {
                const bool openConflict =
                    (ev.piece == DrumPiece::HiHatOpen && lastHatPiece != DrumPiece::HiHatOpen)
                    || (ev.piece != DrumPiece::HiHatOpen && lastHatPiece == DrumPiece::HiHatOpen)
                    || (ev.piece == lastHatPiece);
                if (openConflict)
                {
                    ++stats.hatChokeResolved;
                    ++stats.droppedConflicts;
                    continue;
                }
            }
        }

        // 2. Foot pieces map strictly to RF (Kick) or LF (HiHatPedal).
        if (info.isFootPiece)
        {
            const Limb foot = (ev.piece == DrumPiece::Kick) ? Limb::RightFoot : Limb::LeftFoot;
            auto& st = limbStates[static_cast<size_t>(foot)];
            if (!canLimbReach(st, timeSec, ev.piece, foot, drummer))
            {
                ++stats.droppedConflicts;
                continue;
            }
            ev.limb = foot;
            st.hasPrev   = true;
            st.lastSec   = timeSec;
            st.lastPiece = ev.piece;
            st.lastPos   = piecePosition3D(ev.piece, drummer.leftHanded);
            if (info.family == DrumFamily::HiHat)
            {
                lastHatClusterSec = timeSec;
                lastHatPiece      = ev.piece;
            }
            if (outBar.add(ev))
                ++stats.acceptedEvents;
            continue;
        }

        // 3. Hand pieces: determine primary candidate hand and fallback alternate hand.
        const bool userPinnedHand = (ev.layer == EventLayer::UserEdit && isHandLimb(ev.limb));
        const bool isFillOrFastRoll = (ev.layer == EventLayer::Fill);

        Limb primaryHand = userPinnedHand
            ? ev.limb
            : preferredHandFor(ev.piece, drummer, isFillOrFastRoll, lastHandUsed);
        Limb altHand = otherHand(primaryHand);

        // If the primary hand just struck within a fast 16th interval on a tom/snare,
        // naturally alternate hands for fluid drummer sticking.
        if (!userPinnedHand)
        {
            const auto& pState = limbStates[static_cast<size_t>(primaryHand)];
            if (pState.hasPrev && (timeSec - pState.lastSec) < 0.16
                && (info.family == DrumFamily::Snare || info.family == DrumFamily::Tom))
            {
                const auto& aState = limbStates[static_cast<size_t>(altHand)];
                if (canLimbReach(aState, timeSec, ev.piece, altHand, drummer))
                {
                    std::swap(primaryHand, altHand);
                }
            }
        }

        Limb chosenHand = primaryHand;
        bool assigned = false;

        if (canLimbReach(limbStates[static_cast<size_t>(primaryHand)], timeSec, ev.piece, primaryHand, drummer))
        {
            chosenHand = primaryHand;
            assigned = true;
        }
        else if (!userPinnedHand
                 && canLimbReach(limbStates[static_cast<size_t>(altHand)], timeSec, ev.piece, altHand, drummer))
        {
            chosenHand = altHand;
            assigned = true;
            ++stats.reassignedLimbs;
        }

        if (!assigned)
        {
            ++stats.droppedConflicts;
            continue;
        }

        // Prevent duplicate simultaneous non-flam strikes on the exact same drum piece.
        bool duplicateSamePiece = false;
        for (int j = outBar.count - 1; j >= 0; --j)
        {
            const auto& prev = outBar.events[static_cast<size_t>(j)];
            if (std::abs(prev.beatPosition - ev.beatPosition) * secPerBeat >= kSimultaneousEpsilonSec)
                break;
            if (prev.piece == ev.piece && !ev.flam)
            {
                duplicateSamePiece = true;
                break;
            }
        }
        if (duplicateSamePiece)
        {
            ++stats.droppedConflicts;
            continue;
        }

        ev.limb = chosenHand;
        auto& st = limbStates[static_cast<size_t>(chosenHand)];
        st.hasPrev   = true;
        st.lastSec   = timeSec;
        st.lastPiece = ev.piece;
        st.lastPos   = piecePosition3D(ev.piece, drummer.leftHanded);
        lastHandUsed = chosenHand;

        if (info.family == DrumFamily::HiHat)
        {
            lastHatClusterSec = timeSec;
            lastHatPiece      = ev.piece;
        }

        if (outBar.add(ev))
            ++stats.acceptedEvents;
    }

    return stats;
}

bool LimbSimulator::verifyPlayable(const ComposedBar& bar,
                                   const DrummerModel& drummer,
                                   double bpm) noexcept
{
    const double safeBpm = std::clamp(bpm, 30.0, 300.0);
    const double secPerBeat = 60.0 / safeBpm;

    std::array<LimbState, kNumLimbs> states{};

    for (int i = 0; i < bar.count; ++i)
    {
        const auto& ev = bar.events[static_cast<size_t>(i)];
        if (ev.muted)
            continue;

        const double timeSec = ev.beatPosition * secPerBeat;
        const auto& info = getPieceInfo(ev.piece);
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
                const auto& prev = bar.events[static_cast<size_t>(j)];
                if (prev.muted || pieceToFamily(prev.piece) != DrumFamily::HiHat)
                    continue;
                if (std::abs(prev.beatPosition - ev.beatPosition) * secPerBeat < kSimultaneousEpsilonSec)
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

} // namespace groovemind
