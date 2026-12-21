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

class LimbSimulator
{
public:
    LimbSimulator() = default;

    // Resolve all candidate events in `candidates` into a strictly playable
    // `outBar` using `drummer`'s physiology at tempo `bpm`.
    // Fully real-time safe (no heap allocation, bounded fixed arrays).
    LimbSimulationStats solve(const ComposedBar& candidates,
                              const DrummerModel& drummer,
                              double bpm,
                              ComposedBar& outBar) const noexcept;

    // Verification helper (also used by unit tests): returns true iff every
    // active event in `bar` satisfies 4-limb playability constraints.
    static bool verifyPlayable(const ComposedBar& bar,
                               const DrummerModel& drummer,
                               double bpm) noexcept;

private:
    struct LimbState
    {
        bool      hasPrev  = false;
        double    lastSec  = -10.0;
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
};

} // namespace groovemind
