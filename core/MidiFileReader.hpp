// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// MidiFileReader.hpp — Minimal, zero-dependency Standard MIDI File (SMF 0/1)
// parser that extracts drum note events in seconds (matching tempo map).

#pragma once

#include "MidiEventBuffer.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace groovemind
{

class MidiFileReader
{
public:
    static bool readNoteEvents(const std::filesystem::path& filePath,
                               std::vector<PatternMidiEvent>& outEvents,
                               double& outLastTimeSeconds)
    {
        std::ifstream ifs(filePath, std::ios::binary);
        if (!ifs)
            return false;
        ifs.seekg(0, std::ios::end);
        const std::streamoff fileSize = ifs.tellg();
        if (fileSize < 14)
            return false;
        ifs.seekg(0, std::ios::beg);
        std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
        if (!ifs.read(reinterpret_cast<char*>(bytes.data()), fileSize))
            return false;
        return parseBytes(bytes.data(), bytes.size(), outEvents, outLastTimeSeconds);
    }

    static bool parseBytes(const uint8_t* data, size_t size,
                           std::vector<PatternMidiEvent>& outEvents,
                           double& outLastTimeSeconds)
    {
        outEvents.clear();
        outLastTimeSeconds = 0.0;

        if (!data || size < 14)
            return false;
        if (std::memcmp(data, "MThd", 4) != 0)
            return false;

        const uint32_t headerLen = readBE32(data + 4);
        if (headerLen < 6 || 8 + headerLen > size)
            return false;

        const uint16_t format    = readBE16(data + 8);
        const uint16_t numTracks = readBE16(data + 10);
        const uint16_t division  = readBE16(data + 12);
        if (format > 2 || numTracks == 0 || division == 0)
            return false;

        const bool isSmpte = (division & 0x8000u) != 0;
        double smpteTicksPerSecond = 0.0;
        if (isSmpte)
        {
            const int8_t fpsRaw = static_cast<int8_t>((division >> 8) & 0xFFu);
            const double fps = (fpsRaw == -29) ? 29.97 : static_cast<double>(-fpsRaw);
            const double sub = static_cast<double>(division & 0xFFu);
            if (fps <= 0.0 || sub <= 0.0)
                return false;
            smpteTicksPerSecond = fps * sub;
        }
        const double ticksPerQuarter = static_cast<double>(division & 0x7FFFu);

        struct RawNoteEvent
        {
            uint64_t tick;
            size_t   order;
            uint8_t  status;
            uint8_t  note;
            uint8_t  velocity;
        };
        struct TempoChange
        {
            uint64_t tick;
            uint32_t usPerQuarter;
        };

        std::vector<TempoChange> tempoMap;
        tempoMap.push_back({ 0, 500000u }); // Default 120 BPM

        std::vector<std::vector<RawNoteEvent>> trackNotes;
        std::vector<uint64_t>                  trackEndTicks;
        size_t pos = 8 + headerLen;
        size_t globalOrder = 0;

        for (uint16_t t = 0; t < numTracks && pos + 8 <= size; ++t)
        {
            // Skip any non-MTrk chunks
            while (pos + 8 <= size && std::memcmp(data + pos, "MTrk", 4) != 0)
            {
                const uint32_t chunkLen = readBE32(data + pos + 4);
                if (pos + 8 + chunkLen > size)
                    return false;
                pos += 8 + chunkLen;
            }
            if (pos + 8 > size)
                break;

            const uint32_t trackLen = readBE32(data + pos + 4);
            pos += 8;
            if (pos + trackLen > size)
                return false;

            const size_t trackEnd = pos + trackLen;
            size_t cur = pos;
            uint64_t absTick = 0;
            uint64_t endOfTrackTick = 0;
            uint8_t runningStatus = 0;
            std::vector<RawNoteEvent> notes;

            while (cur < trackEnd)
            {
                uint32_t delta = 0;
                if (!readVlq(data, trackEnd, cur, delta))
                    break;
                absTick += delta;
                if (cur >= trackEnd)
                    break;

                uint8_t status = data[cur];
                if (status & 0x80u)
                {
                    ++cur;
                    if (status < 0xF0u)
                        runningStatus = status;
                }
                else
                {
                    if (runningStatus == 0)
                        break;
                    status = runningStatus;
                }

                if (status == 0xFFu) // Meta event
                {
                    if (cur >= trackEnd) break;
                    const uint8_t metaType = data[cur++];
                    uint32_t metaLen = 0;
                    if (!readVlq(data, trackEnd, cur, metaLen)) break;
                    if (cur + metaLen > trackEnd) break;

                    if (metaType == 0x51u && metaLen == 3)
                    {
                        const uint32_t uspq = (static_cast<uint32_t>(data[cur]) << 16)
                                            | (static_cast<uint32_t>(data[cur + 1]) << 8)
                                            | static_cast<uint32_t>(data[cur + 2]);
                        if (uspq > 0)
                            tempoMap.push_back({ absTick, uspq });
                    }
                    cur += metaLen;
                    if (metaType == 0x2Fu) // End of track
                    {
                        endOfTrackTick = absTick;
                        break;
                    }
                }
                else if (status == 0xF0u || status == 0xF7u) // SysEx
                {
                    uint32_t syxLen = 0;
                    if (!readVlq(data, trackEnd, cur, syxLen)) break;
                    if (cur + syxLen > trackEnd) break;
                    cur += syxLen;
                }
                else
                {
                    const uint8_t type = status & 0xF0u;
                    const size_t dataBytes = (type == 0xC0u || type == 0xD0u) ? 1u : 2u;
                    if (cur + dataBytes > trackEnd)
                        break;

                    if (type == 0x90u || type == 0x80u)
                    {
                        const uint8_t note = data[cur] & 0x7Fu;
                        const uint8_t vel  = data[cur + 1] & 0x7Fu;
                        notes.push_back({ absTick, globalOrder++, status, note, vel });
                    }
                    cur += dataBytes;
                }
            }

            if (!notes.empty())
            {
                trackNotes.push_back(std::move(notes));
                trackEndTicks.push_back(endOfTrackTick);
            }

            pos = trackEnd;
        }

        if (trackNotes.empty())
            return false;

        // Sort tempo changes stably by tick and deduplicate identical ticks
        // (keeping the last tempo change at the same tick).
        std::stable_sort(tempoMap.begin(), tempoMap.end(),
                         [](const TempoChange& a, const TempoChange& b) { return a.tick < b.tick; });
        std::vector<TempoChange> compactTempo;
        for (const auto& tc : tempoMap)
        {
            if (!compactTempo.empty() && compactTempo.back().tick == tc.tick)
                compactTempo.back().usPerQuarter = tc.usPerQuarter;
            else
                compactTempo.push_back(tc);
        }

        auto tickToSeconds = [&](uint64_t targetTick) -> double {
            if (isSmpte)
                return static_cast<double>(targetTick) / smpteTicksPerSecond;

            double seconds = 0.0;
            uint64_t prevTick = 0;
            uint32_t curUspq = 500000u;
            for (const auto& tc : compactTempo)
            {
                if (tc.tick >= targetTick)
                    break;
                if (tc.tick > prevTick)
                {
                    const double dtTicks = static_cast<double>(tc.tick - prevTick);
                    seconds += (dtTicks / ticksPerQuarter) * (static_cast<double>(curUspq) * 1.0e-6);
                    prevTick = tc.tick;
                }
                curUspq = tc.usPerQuarter;
            }
            if (targetTick > prevTick)
            {
                const double dtTicks = static_cast<double>(targetTick - prevTick);
                seconds += (dtTicks / ticksPerQuarter) * (static_cast<double>(curUspq) * 1.0e-6);
            }
            return seconds;
        };

        // Use the first track that contains note events (matching the original
        // PatternLibrary behavior).
        const auto& chosen = trackNotes.front();
        outEvents.reserve(chosen.size());
        double maxSec = 0.0;
        for (const auto& ev : chosen)
        {
            const double sec = tickToSeconds(ev.tick);
            if (sec > maxSec)
                maxSec = sec;
            outEvents.push_back({ sec, ev.status, ev.note, ev.velocity });
        }
        // Preserve trailing empty bars: End-of-Track establishes the exported
        // timeline end, so the reported duration is at least the EOT position.
        const double eotSec = trackEndTicks.empty() ? 0.0 : tickToSeconds(trackEndTicks.front());
        outLastTimeSeconds = std::max(maxSec, eotSec);
        return !outEvents.empty();
    }

private:
    static uint16_t readBE16(const uint8_t* p) noexcept
    {
        return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
    }

    static uint32_t readBE32(const uint8_t* p) noexcept
    {
        return (static_cast<uint32_t>(p[0]) << 24)
             | (static_cast<uint32_t>(p[1]) << 16)
             | (static_cast<uint32_t>(p[2]) << 8)
             | static_cast<uint32_t>(p[3]);
    }

    static bool readVlq(const uint8_t* data, size_t end, size_t& cur, uint32_t& out) noexcept
    {
        uint32_t val = 0;
        for (int i = 0; i < 4; ++i)
        {
            if (cur >= end)
                return false;
            const uint8_t b = data[cur++];
            val = (val << 7) | (b & 0x7Fu);
            if ((b & 0x80u) == 0)
            {
                out = val;
                return true;
            }
        }
        return false;
    }
};

} // namespace groovemind
