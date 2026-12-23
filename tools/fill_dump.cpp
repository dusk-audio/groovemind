// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// fill_dump.cpp — the fills the built-in styles play, as JSON, for tools/fill_stats.py.
//
//     GrooveMindFillDump > /tmp/gm-fills.json                                        (made up)
//     GrooveMindFillDump "Expansions/GrooveMind Fills.gmpak" > /tmp/gm-played.json   (with recordings)
//
// For every built-in style: four-bar regions at three complexities and two Fill Complexity
// settings, each bar's fill written as SessionDrummer::compose makes it: its length in beats
// and its notes as beat from the start of the fill, General MIDI note and velocity (0-127).
// With a pack, `recorded` tells the fills that come out of it from the ones still made up.

#include "DrummerModel.hpp"
#include "ExpansionManager.hpp"
#include "GrooveComposer.hpp"
#include "SessionDrummer.hpp"
#include "SongArranger.hpp"
#include "StyleModel.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

using namespace groovemind;

int main(int argc, char** argv)
{
    StyleLibrary styles;
    DrummerLibrary drummers;
    const int builtIn = styles.count();
    ExpansionManager packs;
    if (argc > 1 && !packs.loadMiniPak(argv[1], styles, drummers))
    {
        std::fprintf(stderr, "cannot load %s\n", argv[1]);
        return 1;
    }
    std::printf("{\"source\": \"GrooveMind built-in styles, fills played by SessionDrummer\", \"fills\": [");
    bool first = true;

    for (int s = 0; s < builtIn; ++s)
    {
        const StyleModel& style = styles.get(s);
        const double bpm = 0.5 * (style.tempoMinBpm + style.tempoMaxBpm);
        const double perBeat = style.subdivisions / 4.0;

        for (const float complexity : { 0.25f, 0.55f, 0.85f })
        for (const float fillLength : { 0.35f, 0.65f, 1.00f })
        for (int region = 0; region < 5; ++region)
        {
            CompositionContext base{};
            base.styleIndex         = s;
            base.drummerIndex       = 0;
            base.bpm                = bpm;
            base.complexity         = complexity;
            base.energy             = 0.65f;
            base.fillIntensity      = fillLength;
            base.fillLengthBeats    = 0; // automatic length
            base.session.enabled    = true;
            base.session.fillAmount = 0.80f;
            base.session.regionBars = 4;  // the loop below is four bars: every fourth is a region end
            base.session.timekeeper = TimekeeperFocus::HiHat;
            base.session.brushes    = style.session.brushes || drummers.get(0).brushes;
            const CompositionContext globals = base;

            for (int bar = 0; bar < 4; ++bar)
            {
                CompositionContext ctx = base;
                ctx.barIndex = region * 4 + bar;
                resolveSessionBar(ctx, globals, nullptr, styles, drummers);
                const SessionFill& fill = ctx.session.bar.fill;
                if (!fill.active)
                    continue;
                ComposedBar composed{};
                composed.subdivisions = style.subdivisions;
                composed.clear();
                SessionDrummer::compose(ctx, style, drummers.get(0), composed);

                const double startBeat = static_cast<double>(fill.startStep) / perBeat;
                const double beats     = static_cast<double>(fill.endStep - fill.startStep) / perBeat;
                std::vector<const DrumEvent*> notes;
                for (int i = 0; i < composed.count; ++i)
                {
                    const DrumEvent& ev = composed.events[static_cast<size_t>(i)];
                    if (ev.layer != EventLayer::Fill || ev.muted)
                        continue;
                    const double rel = ev.beatPosition - startBeat;
                    if (rel < 0.0 || rel >= beats)
                        continue;
                    notes.push_back(&ev);
                }
                if (notes.empty())
                    continue;
                std::sort(notes.begin(), notes.end(), [](const DrumEvent* a, const DrumEvent* b) {
                    return a->beatPosition < b->beatPosition;
                });

                std::printf("%s{\"style\": \"%s\", \"recorded\": %s, \"beats\": %g, \"notes\": [", first ? "" : ", ",
                            style.id.c_str(), fill.recording >= 0 ? "true" : "false", beats);
                first = false;
                for (size_t i = 0; i < notes.size(); ++i)
                {
                    const DrumEvent& ev = *notes[i];
                    const int velocity = static_cast<int>(ev.velocity * 127.0f + 0.5f);
                    std::printf("%s%.4f, %d, %d", i ? ", " : "",
                                ev.beatPosition - startBeat,
                                static_cast<int>(pieceToMidiNote(ev.piece)), velocity);
                }
                std::printf("]}");
            }
        }
    }
    std::printf("]}\n");
    return 0;
}
