#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
"""How a body of fills is put together, in figures, and how far it lies from targets.

    python3 tools/fill_stats.py --targets docs/fill_targets.json
    python3 tools/fill_stats.py --compare /tmp/gm-fills.json        (from tools/fill_dump.cpp)

`--targets` measures recorded fills, those of the Groove MIDI Dataset in Expansions/GrooveMind
Fills.gmpak unless --pack names others, and writes the figures into docs/fill_targets.json.
`--compare` measures a fills pack (a .gmpak folder, a pool JSON) or a dump of the fills
GrooveMind plays and prints every figure beside the target and their difference.

A feature is: how the lengths fall (FILL_BINS), notes a beat and strokes a beat (notes that sound
together are one stroke), the shares of the drum families, how far the onsets sit off the
sixteenth grid, the velocity quantiles, the share of loud notes (>= 100) and soft ones (< 70),
the lead-in before the first note and the gap from the last note to the end of the fill (in
beats).
"""
import argparse
import json
import sys
from pathlib import Path

FILL_BINS = (0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0, 2.25, 2.5, 3.0, 3.5, 4.0)
FAMILIES = ("kick", "snare", "hat", "tom", "cymbal", "perc")
QUANTILES = (0.1, 0.25, 0.5, 0.75, 0.9)
TOUCHED = 0.06          # beats: closer than this to an eighth or a sixteenth is on it

TOGETHER = 0.04         # beats: closer than this is one stroke (core/RecordedFills.cpp)

# General MIDI note -> drum family (DrumTypes.hpp midiNoteToPiece).
KICK = {35, 36}
SNARE = {37, 38, 40}
HAT = {42, 44, 46}
TOM = {41, 43, 45, 47, 48, 50}
CYMBAL = {49, 51, 52, 53, 55, 57, 59}


def family_of(note):
    if note in KICK:
        return "kick"
    if note in SNARE:
        return "snare"
    if note in HAT:
        return "hat"
    if note in TOM:
        return "tom"
    if note in CYMBAL:
        return "cymbal"
    return "perc"


def quantile(sorted_values, q):
    if not sorted_values:
        return 0.0
    pos = q * (len(sorted_values) - 1)
    lo = int(pos)
    hi = min(lo + 1, len(sorted_values) - 1)
    return sorted_values[lo] + (sorted_values[hi] - sorted_values[lo]) * (pos - lo)


def notes_of(fill):
    """[(beat, note, velocity)] of a pool entry (flat list) or a dump entry."""
    flat = fill["notes"]
    return [(flat[i], int(flat[i + 1]), flat[i + 2]) for i in range(0, len(flat) - 2, 3)]


def strokes_of(notes):
    count, last = 0, None
    for beat, _note, _velocity in notes:
        if last is None or beat - last > TOGETHER:
            count, last = count + 1, beat
    return count


def features(fills):
    """The aggregate figures of a body of fills (no notes, only counts and sums)."""
    lengths = [0] * len(FILL_BINS)
    strokes, per_beat, firsts, gaps = [], [], [], []
    velocities, on16, on8, families = [], 0, 0, dict.fromkeys(FAMILIES, 0)
    total_notes = 0
    for fill in fills:
        beats = fill["beats"]
        notes = notes_of(fill)
        if not notes or beats <= 0:
            continue
        index = min(range(len(FILL_BINS)), key=lambda i: abs(FILL_BINS[i] - beats))
        lengths[index] += 1
        strokes.append(strokes_of(notes) / beats)
        per_beat.append(len(notes) / beats)
        firsts.append(notes[0][0])
        gaps.append(max(0.0, beats - notes[-1][0]))
        for beat, note, velocity in notes:
            velocities.append(velocity)
            families[family_of(note)] += 1
            off16 = abs(beat * 4.0 - round(beat * 4.0)) / 4.0
            off8 = abs(beat * 2.0 - round(beat * 2.0)) / 2.0
            on16 += off16 <= TOUCHED
            on8 += off8 <= TOUCHED
            total_notes += 1
    count = sum(lengths)
    if count == 0:
        raise SystemExit("no fills to measure")
    velocities.sort()
    return {
        "fills": count,
        "notes": total_notes,
        "beats": {("%g" % b): round(n / count, 4) for b, n in zip(FILL_BINS, lengths)},
        "beats_mean": round(sum(f["beats"] for f in fills if notes_of(f)) / count, 3),
        "strokes_q": [round(quantile(sorted(strokes), q), 2) for q in QUANTILES],
        "per_beat_q": [round(quantile(sorted(per_beat), q), 2) for q in QUANTILES],
        "families": {k: round(v / total_notes, 4) for k, v in families.items()},
        "on_16th": round(on16 / total_notes, 4),
        "on_8th": round(on8 / total_notes, 4),
        "velocity_q": [round(quantile(velocities, q), 1) for q in QUANTILES],
        "loud_share": round(sum(v >= 100 for v in velocities) / total_notes, 4),
        "soft_share": round(sum(v < 70 for v in velocities) / total_notes, 4),
        "lead_in_q": [round(quantile(sorted(firsts), q), 3) for q in QUANTILES],
        "gap_to_end_q": [round(quantile(sorted(gaps), q), 3) for q in QUANTILES],
    }


def flatten(f):
    out = {"fills": f["fills"], "notes": f["notes"], "beats_mean": f["beats_mean"],
           "on_16th": f["on_16th"], "on_8th": f["on_8th"],
           "loud_share": f["loud_share"], "soft_share": f["soft_share"]}
    for key in ("beats", "families"):
        for name, value in f[key].items():
            out["%s[%s]" % (key, name)] = value
    for key in ("strokes_q", "per_beat_q", "velocity_q", "lead_in_q", "gap_to_end_q"):
        for i, value in enumerate(f[key]):
            out["%s[%d]" % (key, i)] = value
    return out


def compare(target, ours):
    """[(feature, target, measured, difference)] — every figure side by side."""
    flat_t, flat_o = flatten(target), flatten(ours)
    return [(key, a, flat_o.get(key, 0.0), round(flat_o.get(key, 0.0) - a, 4)) for key, a in flat_t.items()]


def load_fills(path):
    """The fills of a .gmpak pack, a pool JSON or a dump written by tools/fill_dump.cpp."""
    path = Path(path)
    files = sorted((path / "fills").glob("*.json")) if path.is_dir() else [path]
    out = []
    for file in files:
        out += json.loads(file.read_text(encoding="utf-8")).get("fills", [])
    return out


ROOT = Path(__file__).resolve().parent.parent


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--targets", default="", help="write the figures of --pack's fills to this file")
    ap.add_argument("--pack", default=str(ROOT / "Expansions/GrooveMind Fills.gmpak"),
                    help="the pack whose fills are the targets (default: %(default)s)")
    ap.add_argument("--compare", default="", help="a .gmpak, a pool JSON or a fill dump to compare with the targets")
    ap.add_argument("--targets-file", default=str(ROOT / "docs/fill_targets.json"),
                    help="the targets to compare with (default: %(default)s)")
    args = ap.parse_args(argv)
    if not args.targets and not args.compare:
        ap.error("nothing to do: --targets or --compare")

    if args.targets:
        feat = features(load_fills(args.pack))
        doc = {
            "schema": "groovemind.fill-targets/1",
            "source": "Figures of the recorded fills in %s, written by tools/fill_stats.py --targets."
                      % Path(args.pack).name,
            "features": feat,
        }
        Path(args.targets).write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")
        print("targets from %d fills, %d notes -> %s" % (feat["fills"], feat["notes"], args.targets))

    if args.compare:
        target = json.loads(Path(args.targets_file).read_text(encoding="utf-8"))["features"]
        ours = features(load_fills(args.compare))
        rows = compare(target, ours)
        print("%-22s %10s %10s %8s" % ("feature", "target", "measured", "diff"))
        for key, a, b, d in rows:
            print("%-22s %10.4g %10.4g %+8.3f" % (key, a, b, d))
        shares = [abs(d) for k, _a, _b, d in rows
                  if k.startswith(("beats[", "families["))
                  or k in ("on_16th", "on_8th", "loud_share", "soft_share")]
        print("%d fills. share distance (lengths, families, grid, loudness): %.4f"
              % (ours["fills"], sum(shares) / len(shares)))
        print("Grid and velocities of a dump are there to read, not to chase: it is taken before feel "
              "and at one intensity.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
