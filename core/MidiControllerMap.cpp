// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "MidiControllerMap.hpp"

#include <algorithm>

namespace groovemind
{

MidiControllerMap::MidiControllerMap()
{
    resetDefaults();
}

void MidiControllerMap::clearAll() noexcept
{
    for (auto& slot : ccToTarget_)
        slot.store(static_cast<int16_t>(MidiControlTarget::None), std::memory_order_relaxed);
    learnTarget_.store(static_cast<int16_t>(MidiControlTarget::None), std::memory_order_release);
}

void MidiControllerMap::resetDefaults() noexcept
{
    clearAll();

    // Performance & Style / Drummer controls
    assign(1,  MidiControlTarget::Energy);          // Mod Wheel -> Energy
    assign(11, MidiControlTarget::Loudness);        // Expression -> Loudness
    assign(14, MidiControlTarget::Complexity);
    assign(15, MidiControlTarget::GrooveFeel);
    assign(16, MidiControlTarget::PushPull);
    assign(17, MidiControlTarget::Swing);
    assign(18, MidiControlTarget::AccentAmount);
    assign(19, MidiControlTarget::FillComplexity);
    assign(64, MidiControlTarget::TriggerFill);     // Sustain pedal -> Trigger Fill
    assign(65, MidiControlTarget::LiveLoopToggle);
    assign(66, MidiControlTarget::ArrangerToggle);
    assign(70, MidiControlTarget::Style);
    assign(71, MidiControlTarget::Drummer);
    assign(72, MidiControlTarget::Section);
    assign(73, MidiControlTarget::FillLength);
    assign(74, MidiControlTarget::FollowAmount);

    // 8-Bus Mixer remote controls
    assign(7,  MidiControlTarget::MixerMainGain);   // Volume -> Main Bus
    assign(20, MidiControlTarget::MixerKickGain);
    assign(21, MidiControlTarget::MixerSnareGain);
    assign(22, MidiControlTarget::MixerHiHatGain);
    assign(23, MidiControlTarget::MixerTomsGain);
    assign(24, MidiControlTarget::MixerOverheadsGain);
    assign(25, MidiControlTarget::MixerRoomGain);
    assign(26, MidiControlTarget::MixerPercGain);
    assign(91, MidiControlTarget::MixerDelaySend);  // FX1 -> Delay Send
    assign(93, MidiControlTarget::MixerDelayFeedback);
}

void MidiControllerMap::assign(uint8_t cc, MidiControlTarget target) noexcept
{
    if (cc >= 128)
        return;
    if (target != MidiControlTarget::None)
        unmapTarget(target);
    ccToTarget_[cc].store(static_cast<int16_t>(target), std::memory_order_release);
}

void MidiControllerMap::unmapTarget(MidiControlTarget target) noexcept
{
    const int16_t t = static_cast<int16_t>(target);
    for (auto& slot : ccToTarget_)
    {
        if (slot.load(std::memory_order_relaxed) == t)
            slot.store(static_cast<int16_t>(MidiControlTarget::None), std::memory_order_release);
    }
}

MidiControlTarget MidiControllerMap::targetForCc(uint8_t cc) const noexcept
{
    if (cc >= 128)
        return MidiControlTarget::None;
    return static_cast<MidiControlTarget>(ccToTarget_[cc].load(std::memory_order_acquire));
}

int MidiControllerMap::ccForTarget(MidiControlTarget target) const noexcept
{
    const int16_t t = static_cast<int16_t>(target);
    for (int cc = 0; cc < 128; ++cc)
    {
        if (ccToTarget_[static_cast<size_t>(cc)].load(std::memory_order_relaxed) == t)
            return cc;
    }
    return -1;
}

void MidiControllerMap::startLearn(MidiControlTarget target) noexcept
{
    learnTarget_.store(static_cast<int16_t>(target), std::memory_order_release);
}

void MidiControllerMap::cancelLearn() noexcept
{
    learnTarget_.store(static_cast<int16_t>(MidiControlTarget::None), std::memory_order_release);
}

MidiControlTarget MidiControllerMap::learningTarget() const noexcept
{
    return static_cast<MidiControlTarget>(learnTarget_.load(std::memory_order_acquire));
}

MidiCcAction MidiControllerMap::handleIncomingCc(uint8_t cc, uint8_t value) noexcept
{
    MidiCcAction action{};
    if (cc >= 128)
        return action;

    lastCc_.store(static_cast<int>(cc), std::memory_order_relaxed);

    int16_t armed = learnTarget_.load(std::memory_order_acquire);
    if (armed >= 0 && armed < kNumMidiTargets)
    {
        const auto target = static_cast<MidiControlTarget>(armed);
        assign(cc, target);
        // Clear learnTarget_ only if it still equals the captured target so a
        // concurrent startLearn(otherTarget) from the UI thread is never dropped.
        int16_t expected = armed;
        learnTarget_.compare_exchange_strong(expected,
                                             static_cast<int16_t>(MidiControlTarget::None),
                                             std::memory_order_acq_rel,
                                             std::memory_order_relaxed);
        action.target    = target;
        action.normValue = static_cast<float>(std::min<uint8_t>(value, 127)) / 127.0f;
        return action;
    }

    const auto target = targetForCc(cc);
    if (target != MidiControlTarget::None)
    {
        action.target    = target;
        action.normValue = static_cast<float>(std::min<uint8_t>(value, 127)) / 127.0f;
    }
    return action;
}

} // namespace groovemind
