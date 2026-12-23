// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// LimbSimulator.hpp — 4-limb (RH, LH, RF, LF) biomechanical drummer simulator.
// Guarantees every composed bar is humanly playable: enforces stroke-rate limits,
// 3D kit travel times, hi-hat exclusivity, natural hand sticking, and strict
// layer priority (UserEdit > Fill > Accent > Groove).

#pragma once

#include "DrummerModel.hpp"
#include "DrumTypes.hpp"

#include <array>

namespace groovemind
{

struct LimbSimulationStats
{
    int acceptedEvents   = 0;
    int droppedConflicts = 0;
    int reassignedLimbs  = 0;
    int hatChokeResolved = 0;
};

// Terminal per-limb history carried across bar or loop boundaries so consecutive
// bars obey stroke-rate and 3D travel limits across barlines.
struct LimbBoundaryState
{
    struct Entry
    {
        bool      hasPrev           = false;
        double    secBeforeBarStart = 10.0; // >= 0: elapsed time from previous hit to t=0 of next bar
        DrumPiece piece             = DrumPiece::Snare;
        Vec3      pos{};
    };

    std::array<Entry, kNumLimbs> limbs{};

    void clear() noexcept
    {
        for (auto& e : limbs)
            e = Entry{};
    }
};

class LimbSimulator
{
public:
    LimbSimulator() = default;

    // Resolve all candidate events in `candidates` into a strictly playable
    // `outBar` using `drummer`'s physiology at tempo `bpm`.
    // Enforces layer priority (UserEdit > Fill > Accent > Groove) across full
    // stroke-rate & reach conflict intervals, plus optional `prevBarBoundary`.
    // Procedural hits are silenced by the limb they RESOLVE to, never by their provisional
    // hand: an accepted UserEdit hit replaces the one on its own step + limb, and
    // `userEdits` entries with `muteProcedural` remove the one on theirs. Silenced hits do
    // not appear in `outBar` and do not keep any other playable candidate out.
    // Set `candidatesSolved` when `candidates` is an already solved bar with user hits added
    // on top: its hits then keep the hands they were given unless a user hit is in the way.
    // Overdubbed hits belong to another player and pass through unchanged.
    // A swirl is what a hand does while nothing else needs it: it never keeps a hit out and is
    // cut to fit around them by enforcePerformedPlayability().
    // Fully real-time safe (no heap allocation, bounded fixed arrays).
    LimbSimulationStats solve(const ComposedBar& candidates,
                              const DrummerModel& drummer,
                              double bpm,
                              ComposedBar& outBar,
                              const LimbBoundaryState* prevBarBoundary = nullptr,
                              const UserBarEditSet* userEdits = nullptr,
                              bool candidatesSolved = false) const noexcept;

    // Extract terminal limb state at the end of `bar` for carrying into the next bar
    // or checking LiveLoop wrap-around constraints.
    static LimbBoundaryState extractTerminalState(const ComposedBar& bar,
                                                  const DrummerModel& drummer,
                                                  double bpm,
                                                  bool usePlayedBeat = true) noexcept;

    // Minimum biomechanically playable interval (seconds) between two strikes by `limb`.
    static double requiredLimbIntervalSec(DrumPiece fromPiece,
                                          DrumPiece toPiece,
                                          Limb limb,
                                          const DrummerModel& drummer) noexcept;

    // Preserve 4-limb playability on performed times (`playedBeat`) after FeelEngine
    // applies pocket delays, swing, jitter, or user timing nudges. Leaves already
    // playable zero-nudge timings untouched. Ends by fitting swirls around the hits of the hand
    // that stirs: it has to lift off, get there, and come back to the drum.
    static void enforcePerformedPlayability(ComposedBar& bar,
                                            const DrummerModel& drummer,
                                            double bpm,
                                            const LimbBoundaryState* prevBarBoundary = nullptr) noexcept;

    // Verification helpers (also used by unit tests):
    // - verifyPlayable: checks nominal `beatPosition` (raw solver time).
    // - verifyPlayablePerformed: checks actual performed `playedBeat` (playback clock).
    static bool verifyPlayable(const ComposedBar& bar,
                               const DrummerModel& drummer,
                               double bpm,
                               const LimbBoundaryState* prevBarBoundary = nullptr) noexcept;

    static bool verifyPlayablePerformed(const ComposedBar& bar,
                                        const DrummerModel& drummer,
                                        double bpm,
                                        const LimbBoundaryState* prevBarBoundary = nullptr) noexcept;

private:
    static void fitSwirls(ComposedBar& bar,
                          const DrummerModel& drummer,
                          double bpm,
                          const LimbBoundaryState* prevBarBoundary) noexcept;

    struct LimbState
    {
        bool      hasPrev   = false;
        double    lastSec   = -10.0;
        DrumPiece lastPiece = DrumPiece::Snare;
        Vec3      lastPos{};
    };

    static Limb preferredHandFor(DrumPiece piece,
                                 const DrummerModel& drummer,
                                 bool preferAlternate,
                                 Limb lastHandUsed) noexcept;

    static bool canLimbReach(const LimbState& state,
                             double timeSec,
                             DrumPiece targetPiece,
                             Limb limb,
                             const DrummerModel& drummer) noexcept;

    static bool verifyPlayableClock(const ComposedBar& bar,
                                    const DrummerModel& drummer,
                                    double bpm,
                                    bool usePlayedBeat,
                                    const LimbBoundaryState* prevBarBoundary) noexcept;
};

} // namespace groovemind
