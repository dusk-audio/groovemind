// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// MidiEventBuffer.hpp — Framework-free, fixed-capacity, real-time-safe MIDI
// event buffer and pattern event representation.

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace groovemind
{

// A MIDI note event stored inside a preloaded DrumPattern (in seconds at the
// pattern's original tempo).
struct PatternMidiEvent
{
    double  timeSeconds = 0.0;
    uint8_t status      = 0;   // 0x90..0x9F note-on, 0x80..0x8F note-off
    uint8_t note        = 0;
    uint8_t velocity    = 0;

    bool isNoteOn() const noexcept
    {
        return (status & 0xF0u) == 0x90u && velocity > 0;
    }

    bool isNoteOff() const noexcept
    {
        return (status & 0xF0u) == 0x80u || ((status & 0xF0u) == 0x90u && velocity == 0);
    }

    bool isNoteOnOrOff() const noexcept
    {
        const uint8_t type = status & 0xF0u;
        return type == 0x90u || type == 0x80u;
    }
};

// A block-relative MIDI event ready for DAF writeMidiEvent().
struct SimpleMidiEvent
{
    int     sampleOffset = 0;
    uint8_t size         = 3;
    uint8_t data[4]      = { 0, 0, 0, 0 };

    bool isNoteOn() const noexcept
    {
        return size >= 3 && (data[0] & 0xF0u) == 0x90u && data[2] > 0;
    }

    bool isNoteOff() const noexcept
    {
        return size >= 3 && ((data[0] & 0xF0u) == 0x80u
                             || ((data[0] & 0xF0u) == 0x90u && data[2] == 0));
    }

    int getChannel() const noexcept
    {
        return static_cast<int>(data[0] & 0x0Fu) + 1; // 1..16
    }

    int getNoteNumber() const noexcept
    {
        return static_cast<int>(data[1] & 0x7Fu);
    }

    int getVelocity() const noexcept
    {
        return static_cast<int>(data[2] & 0x7Fu);
    }
};

// Fixed-capacity RT-safe MIDI buffer (zero heap allocations).
class MidiEventBuffer
{
public:
    static constexpr size_t kMaxEvents = 512;

    void clear() noexcept { count_ = 0; }

    size_t size() const noexcept { return count_; }
    bool empty() const noexcept { return count_ == 0; }

    const SimpleMidiEvent& operator[](size_t i) const noexcept { return events_[i]; }
    SimpleMidiEvent& operator[](size_t i) noexcept { return events_[i]; }

    const SimpleMidiEvent* begin() const noexcept { return events_.data(); }
    const SimpleMidiEvent* end() const noexcept { return events_.data() + count_; }

    bool addEvent(const SimpleMidiEvent& ev) noexcept
    {
        if (count_ >= kMaxEvents)
            return false;
        events_[count_++] = ev;
        return true;
    }

    // channel: 1..16 (GM drums = 10)
    bool addNoteOn(int channel, int noteNumber, int velocity, int sampleOffset) noexcept
    {
        const uint8_t ch  = static_cast<uint8_t>(std::clamp(channel - 1, 0, 15));
        const uint8_t nn  = static_cast<uint8_t>(std::clamp(noteNumber, 0, 127));
        const uint8_t vel = static_cast<uint8_t>(std::clamp(velocity, 1, 127));
        SimpleMidiEvent ev;
        ev.sampleOffset = sampleOffset < 0 ? 0 : sampleOffset;
        ev.size = 3;
        ev.data[0] = static_cast<uint8_t>(0x90u | ch);
        ev.data[1] = nn;
        ev.data[2] = vel;
        ev.data[3] = 0;
        return addEvent(ev);
    }

    bool addNoteOff(int channel, int noteNumber, int sampleOffset) noexcept
    {
        const uint8_t ch = static_cast<uint8_t>(std::clamp(channel - 1, 0, 15));
        const uint8_t nn = static_cast<uint8_t>(std::clamp(noteNumber, 0, 127));
        SimpleMidiEvent ev;
        ev.sampleOffset = sampleOffset < 0 ? 0 : sampleOffset;
        ev.size = 3;
        ev.data[0] = static_cast<uint8_t>(0x80u | ch);
        ev.data[1] = nn;
        ev.data[2] = 0;
        ev.data[3] = 0;
        return addEvent(ev);
    }

    void copyFrom(const MidiEventBuffer& other) noexcept
    {
        count_ = other.count_;
        for (size_t i = 0; i < count_; ++i)
            events_[i] = other.events_[i];
    }

    // Stable in-place insertion sort by sampleOffset (zero allocations).
    void sortBySampleOffset() noexcept
    {
        for (size_t i = 1; i < count_; ++i)
        {
            const SimpleMidiEvent key = events_[i];
            size_t j = i;
            while (j > 0 && events_[j - 1].sampleOffset > key.sampleOffset)
            {
                events_[j] = events_[j - 1];
                --j;
            }
            events_[j] = key;
        }
    }

private:
    std::array<SimpleMidiEvent, kMaxEvents> events_{};
    size_t count_ = 0;
};

} // namespace groovemind
