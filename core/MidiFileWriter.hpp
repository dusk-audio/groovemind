// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// MidiFileWriter.hpp — Framework-free Format-0 Standard MIDI File (.mid)
// exporter for single bars, LiveLoops, and full SongArranger timelines.
// Non-RT utility called from the UI or tests.

#pragma once

#include "DrumTypes.hpp"
#include "SongArranger.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace groovemind
{

class MidiFileWriter
{
public:
    static constexpr uint16_t kPpq = 480;

    static std::vector<uint8_t> buildSmfFromBars(const std::vector<ComposedBar>& bars,
                                                 double bpm,
                                                 KitKeymap keymap = KitKeymap::GM,
                                                 const std::string& trackName = "GrooveMind Drums")
    {
        struct TimedMsg
        {
            uint32_t tick;
            uint8_t  status;
            uint8_t  d1;
            uint8_t  d2;
            uint8_t  order; // 0 = note-off, 1 = note-on
        };

        std::vector<TimedMsg> msgs;
        msgs.reserve(bars.size() * 64);

        double barStartBeat = 0.0;
        const uint32_t noteDurTicks = kPpq / 8; // crisp 32nd-note drum gate

        for (const auto& bar : bars)
        {
            for (int i = 0; i < bar.count; ++i)
            {
                const auto& ev = bar.events[static_cast<size_t>(i)];
                if (ev.muted)
                    continue;

                const double absBeat = std::max(0.0, barStartBeat + ev.playedBeat);
                const uint32_t tickOn = static_cast<uint32_t>(std::llround(absBeat * static_cast<double>(kPpq)));
                const uint8_t note = pieceToMidiNote(ev.piece, keymap);
                const uint8_t vel  = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(ev.velocity * 127.0f)), 1, 127));

                // Channel 10 (0-based channel 9)
                msgs.push_back({ tickOn, 0x99u, note, vel, 1u });
                msgs.push_back({ tickOn + noteDurTicks, 0x89u, note, 0u, 0u });
            }
            barStartBeat += bar.barLengthBeats;
        }

        std::stable_sort(msgs.begin(), msgs.end(), [](const TimedMsg& a, const TimedMsg& b) {
            if (a.tick != b.tick) return a.tick < b.tick;
            return a.order < b.order;
        });

        std::vector<uint8_t> track;
        track.reserve(msgs.size() * 6 + 64);

        auto writeVarLen = [&](uint32_t v) {
            uint8_t buf[5];
            int idx = 0;
            buf[idx++] = static_cast<uint8_t>(v & 0x7Fu);
            while ((v >>= 7) != 0)
                buf[idx++] = static_cast<uint8_t>((v & 0x7Fu) | 0x80u);
            while (idx > 0)
                track.push_back(buf[--idx]);
        };

        // Track name meta event
        writeVarLen(0);
        track.push_back(0xFF);
        track.push_back(0x03);
        writeVarLen(static_cast<uint32_t>(trackName.size()));
        track.insert(track.end(), trackName.begin(), trackName.end());

        // Tempo meta event (microseconds per quarter note)
        const double clampedBpm = std::clamp(bpm, 30.0, 300.0);
        const uint32_t usPerQuarter = static_cast<uint32_t>(std::llround(60000000.0 / clampedBpm));
        writeVarLen(0);
        track.push_back(0xFF);
        track.push_back(0x51);
        track.push_back(0x03);
        track.push_back(static_cast<uint8_t>((usPerQuarter >> 16) & 0xFF));
        track.push_back(static_cast<uint8_t>((usPerQuarter >> 8) & 0xFF));
        track.push_back(static_cast<uint8_t>(usPerQuarter & 0xFF));

        // Time signature 4/4 meta event
        writeVarLen(0);
        track.push_back(0xFF);
        track.push_back(0x58);
        track.push_back(0x04);
        track.push_back(0x04);
        track.push_back(0x02);
        track.push_back(0x18);
        track.push_back(0x08);

        uint32_t lastTick = 0;
        for (const auto& m : msgs)
        {
            const uint32_t delta = (m.tick >= lastTick) ? (m.tick - lastTick) : 0u;
            lastTick = std::max(lastTick, m.tick);
            writeVarLen(delta);
            track.push_back(m.status);
            track.push_back(m.d1);
            track.push_back(m.d2);
        }

        // End of track
        writeVarLen(0);
        track.push_back(0xFF);
        track.push_back(0x2F);
        track.push_back(0x00);

        std::vector<uint8_t> smf;
        smf.reserve(14 + 8 + track.size());

        auto writeU16 = [&](uint16_t v) {
            smf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
            smf.push_back(static_cast<uint8_t>(v & 0xFF));
        };
        auto writeU32 = [&](uint32_t v) {
            smf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
            smf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
            smf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
            smf.push_back(static_cast<uint8_t>(v & 0xFF));
        };

        // MThd header
        smf.insert(smf.end(), { 'M', 'T', 'h', 'd' });
        writeU32(6);
        writeU16(0);    // Format 0
        writeU16(1);    // 1 track
        writeU16(kPpq);

        // MTrk chunk
        smf.insert(smf.end(), { 'M', 'T', 'r', 'k' });
        writeU32(static_cast<uint32_t>(track.size()));
        smf.insert(smf.end(), track.begin(), track.end());

        return smf;
    }

    static std::vector<uint8_t> exportArrangement(const SongArranger& arranger,
                                                  const GrooveComposer& composer,
                                                  const StyleLibrary& styles,
                                                  const DrummerLibrary& drummers,
                                                  const FeelEngine& feelEngine,
                                                  const CompositionContext& baseCtx,
                                                  KitKeymap keymap = KitKeymap::GM)
    {
        const int total = std::max(1, arranger.totalBars());
        std::vector<ComposedBar> bars;
        bars.reserve(static_cast<size_t>(total));

        for (int b = 0; b < total; ++b)
        {
            const auto dec = arranger.evaluateBar(b);
            CompositionContext ctx = baseCtx;
            ctx.barIndex        = b;
            ctx.barInSection    = dec.barInPart;
            ctx.sectionIndex    = dec.sectionIndex;
            ctx.fillActive      = dec.triggerFill;
            ctx.fillLengthBeats = dec.fillLengthBeats;
            ctx.fillBarOffset   = dec.fillBarOffset;
            ctx.fillIntensity   = dec.fillIntensity;
            ctx.crashOnDownbeat = dec.crashOnDownbeat;
            if (dec.energyOverride >= 0.0f)     ctx.energy     = dec.energyOverride;
            if (dec.complexityOverride >= 0.0f) ctx.complexity = dec.complexityOverride;
            if (dec.loudnessOverride >= 0.0f)
            {
                ctx.loudness      = dec.loudnessOverride;
                ctx.feel.loudness = dec.loudnessOverride;
            }

            ComposedBar bar;
            composer.composeBar(ctx, styles, drummers, feelEngine, nullptr, bar);
            bars.push_back(bar);
        }

        return buildSmfFromBars(bars, baseCtx.bpm, keymap, "GrooveMind Arrangement");
    }

    static bool writeBytesToFile(const std::filesystem::path& path, const std::vector<uint8_t>& bytes)
    {
        if (path.empty() || bytes.empty())
            return false;
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open())
            return false;
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return ofs.good();
    }
};

} // namespace groovemind
