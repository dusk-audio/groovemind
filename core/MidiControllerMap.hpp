// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// MidiControllerMap.hpp — Lock-free 128-CC MIDI controller mapping table with
// MIDI Learn for remote-controlling Style, Drummer, Feel, Arranger, LiveLoop,
// and 8-Bus Mixer parameters on the RT audio thread.

#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace groovemind
{

enum class MidiControlTarget : int16_t
{
    None = -1,
    Style = 0,
    Drummer,
    Section,
    Complexity,
    Loudness,
    Energy,
    GrooveFeel,
    PushPull,
    Swing,
    AccentAmount,
    FillMode,
    FillAmount,
    FillComplexity,
    FillLength,
    TriggerFill,
    KickSnarePattern,
    Timekeeper,
    TimekeeperPattern,
    GhostNotes,
    Dynamics,
    Percussion,
    Brushes,
    Swirl,
    Regenerate,
    LiveLoopToggle,
    ArrangerToggle,
    FollowAmount,
    MixerMainGain,
    MixerKickGain,
    MixerSnareGain,
    MixerHiHatGain,
    MixerTomsGain,
    MixerOverheadsGain,
    MixerRoomGain,
    MixerPercGain,
    MixerDelaySend,
    MixerDelayFeedback,
    Count
};

static constexpr int kNumMidiTargets = static_cast<int>(MidiControlTarget::Count);

static constexpr const char* kMidiTargetNames[kNumMidiTargets] = {
    "Style", "Drummer", "Section",
    "Complexity", "Loudness", "Intensity",
    "Pocket", "Push / Pull", "Swing", "Accents",
    "Fill Mode", "Fill Amount", "Fill Complexity", "Fill Length", "Trigger Fill",
    "Kick & Snare Pattern", "Timekeeper", "Timekeeper Pattern",
    "Ghost Notes", "Dynamics", "Percussion", "Sticks / Brushes", "Brush Swirl", "Regenerate",
    "LiveLoop Toggle", "Arranger Toggle", "Follow Amount",
    "Mix: Main Gain", "Mix: Kick Gain", "Mix: Snare Gain", "Mix: Hi-Hat Gain",
    "Mix: Toms Gain", "Mix: Overheads Gain", "Mix: Room Gain", "Mix: Aux/Perc Gain",
    "Mix: Delay Send", "Mix: Delay Feedback"
};

struct MidiCcAction
{
    MidiControlTarget target    = MidiControlTarget::None;
    float             normValue = 0.0f; // [0..1]
};

class MidiControllerMap
{
public:
    MidiControllerMap();

    void resetDefaults() noexcept;
    void clearAll() noexcept;

    // Assign a CC [0..127] to a target (or MidiControlTarget::None to unmap).
    void assign(uint8_t cc, MidiControlTarget target) noexcept;
    void unmapTarget(MidiControlTarget target) noexcept;

    MidiControlTarget targetForCc(uint8_t cc) const noexcept;
    int               ccForTarget(MidiControlTarget target) const noexcept;

    // MIDI Learn: arm from UI thread, auto-captures next incoming CC on RT thread.
    void startLearn(MidiControlTarget target) noexcept;
    void cancelLearn() noexcept;
    MidiControlTarget learningTarget() const noexcept;
    int               lastReceivedCc() const noexcept { return lastCc_.load(std::memory_order_relaxed); }

    // RT-safe incoming CC handler: handles MIDI Learn if armed, else resolves target.
    MidiCcAction handleIncomingCc(uint8_t cc, uint8_t value) noexcept;

private:
    std::array<std::atomic<int16_t>, 128> ccToTarget_{};
    std::atomic<int16_t>                  learnTarget_{ -1 };
    std::atomic<int>                      lastCc_{ -1 };
};

} // namespace groovemind
