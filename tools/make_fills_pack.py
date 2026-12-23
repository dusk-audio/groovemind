#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
"""Build a GrooveMind MiniPak of recorded fills from your own MIDI.

    python3 tools/make_fills_pack.py --midi my-fills.mid --out "My Fills.gmpak" --name "My Fills"

Reads Standard MIDI Files (one fill, a folder of them, or a whole performance), cuts the
figures that end on a bar line or on the middle of the bar (tools/fills.py) and writes a
MiniPak:

    <out>/manifest.json
    <out>/fills/<id>.json         the fills (schema groovemind.fills/1)
    <out>/styles/<id>.json        a style that plays these fills and no others

The groove of that style is the one Pop uses in core/StyleModel.cpp; --from-style copies the
groove fields of another style JSON instead (everything but id, name and category).
With --styles rock,pop there is no style of its own: the fills join those the named styles
have already. Drop the folder into Expansions/ (Expansions/README.md) or ~/Library/Application
Support/Dusk Audio/GrooveMind/Expansions/.

Your own MIDI may be your own playing or regions you exported from your own projects: the
fill pool lives in the pack on your machine and is not GrooveMind's content to give away
(docs/CONTENT_POLICY.md).
"""
import argparse
import json
import re
import sys
from copy import deepcopy
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fills as filllib                                                        # noqa: E402

# A plain Pop groove (the values of the built-in Pop style in core/StyleModel.cpp), so the
# fills have a complete style to sit in. Every key here is a StyleModel field.
STYLE_TEMPLATE = {
    "category": "User Fills",
    "subdivisions": 16,
    "default_swing": 0.0,
    "syncopation_bias": 0.32,
    "ghost_density": 0.22,
    "crash_on_phrase_start": 0.80,
    "tom_accent_bias": 0.25,
    "half_time": False,
    "fill_vocabulary": "tom_cascade",
    "kick_pocket_ms": 0.0,
    "snare_pocket_ms": 1.0,
    "hihat_pocket_ms": -1.0,
    "kick_weights": [0.99, 0.02, 0.18, 0.26, 0.25, 0.04, 0.38, 0.10,
                     0.86, 0.04, 0.44, 0.14, 0.22, 0.06, 0.24, 0.18],
    "snare_weights": [0.00, 0.00, 0.00, 0.02, 0.99, 0.00, 0.04, 0.08,
                      0.02, 0.02, 0.00, 0.04, 0.99, 0.00, 0.08, 0.10],
    "ghost_weights": [0.00, 0.06, 0.04, 0.12, 0.00, 0.10, 0.06, 0.22,
                      0.00, 0.16, 0.04, 0.14, 0.00, 0.10, 0.08, 0.16],
    "ostinato_weights": [0.96, 0.38, 0.94, 0.36, 0.96, 0.38, 0.94, 0.38,
                         0.96, 0.38, 0.94, 0.36, 0.96, 0.38, 0.94, 0.40],
    "open_hat_weights": [0.00, 0.00, 0.22, 0.00, 0.00, 0.00, 0.20, 0.00,
                         0.00, 0.00, 0.26, 0.00, 0.00, 0.00, 0.46, 0.00],
    "perc_weights": [0.08, 0.00, 0.24, 0.00, 0.55, 0.00, 0.20, 0.00,
                     0.10, 0.00, 0.24, 0.00, 0.55, 0.00, 0.24, 0.00],
    "accent_weights": [0.85, 0.00, 0.20, 0.10, 0.80, 0.00, 0.20, 0.00,
                       0.60, 0.00, 0.28, 0.00, 0.82, 0.00, 0.30, 0.10],
    "metric_accent": [1.00, 0.50, 0.76, 0.52, 0.96, 0.50, 0.74, 0.54,
                      0.88, 0.50, 0.76, 0.52, 0.96, 0.52, 0.78, 0.56],
    "session": {
        "kick_weights": [1.00, 0.00, 0.34, 0.06, 0.08, 0.00, 0.66, 0.06,
                         0.56, 0.00, 0.70, 0.06, 0.00, 0.03, 0.42, 0.06],
        "sixteenths": 0.0, "busy_hats": 0.95, "open_hats": 0.94,
        "ghosts": 0.90, "phrase_crash": 0.30, "fill_toms": 0.32, "force": 1.035,
        "time_levels": [0.80, 0.60, 0.35], "time_ride": 0.42,
    },
}


def slugify(text):
    """A lowercase id from a name: letters and digits, runs of anything else become '-'."""
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-") or "fills"


def style_id_from(text):
    """--style-id as given. It names two files of the pack, so it has to be a plain file name."""
    if not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.-]*", text):
        raise argparse.ArgumentTypeError("%r: use letters, digits, '-', '_' and '.', and no dot in front" % text)
    return text


def midi_files(paths):
    """Every .mid / .midi file named, or every one in a named folder."""
    out = []
    for raw in paths:
        path = Path(raw)
        if path.is_dir():
            out += sorted(p for p in path.iterdir() if p.suffix.lower() in (".mid", ".midi"))
        elif path.is_file():
            out.append(path)
        else:
            raise SystemExit("no such MIDI file or folder: %s" % path)
    return out


def build_style(name, style_id, pool_name, pool, from_style=""):
    """The style JSON: the groove template (or another style's groove) with these fills."""
    style = deepcopy(STYLE_TEMPLATE)
    if from_style:
        base = json.loads(Path(from_style).read_text(encoding="utf-8"))
        for key, value in base.items():
            if key not in ("id", "name", "category"):
                style[key] = value
        style.setdefault("session", {})
    bpms = [f["bpm"] for f in pool]
    lo, hi = min(bpms), max(bpms)
    style["id"] = style_id
    style["name"] = name
    style["category"] = "User Fills"
    style["tempo_min"] = round(max(40.0, min(lo * 0.85, hi * 0.75)))
    style["tempo_max"] = round(min(240.0, max(hi * 1.15, lo * 1.25)))
    style["session"]["recorded_fills"] = pool_name
    return style


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--midi", action="append", required=True,
                    help="a .mid/.midi file or a folder of them (may be given more than once)")
    ap.add_argument("--out", required=True, help="the MiniPak folder to write")
    ap.add_argument("--name", default="My Fills", help="name of the pack and its style")
    ap.add_argument("--style-id", type=style_id_from, default=None, help="style id (default: from --name)")
    ap.add_argument("--id", default="", help="pack id (default: user-fills.<style-id>)")
    ap.add_argument("--bpm", type=float, default=0.0,
                    help="tempo of the recordings (default: the first tempo of each MIDI file)")
    ap.add_argument("--min-notes", type=int, default=2, help="fewest notes a fill may have")
    ap.add_argument("--max-beats", type=float, default=4.0,
                    help="longest fill taken, 0.5 to 4 (default 4)")
    ap.add_argument("--from-style", default="",
                    help="style JSON to take the groove fields from instead of Pop")
    ap.add_argument("--styles", default="",
                    help="give the fills to these styles (ids, comma separated) instead of one of their own")
    args = ap.parse_args(argv)

    files = midi_files(args.midi)
    if not files:
        raise SystemExit("no .mid or .midi files found")
    pool = []
    for path in files:
        notes, sections, bpm = filllib.read_midi(path)
        found = filllib.cut_fills(notes, sections, args.bpm or bpm,
                                  min_notes=args.min_notes, max_beats=args.max_beats)
        if not found:
            print("no fills in %s (%d notes)" % (path, len(notes)), file=sys.stderr)
        pool += found
    if not pool:
        raise SystemExit("no fills found in %d MIDI file(s)" % len(files))

    out = Path(args.out)
    style_id = args.style_id or slugify(args.name)
    pool_name = style_id + ".json"
    filllib.write_pool(out / "fills" / pool_name, pool)
    given_to = [s.strip() for s in args.styles.split(",") if s.strip()]
    manifest = {
        "id": args.id or "user-fills." + style_id,
        "name": args.name,
        "version": "1.0.0",
        "author": "Made with tools/make_fills_pack.py",
        "description": "Recorded fills from the user's own MIDI: %d fills." % len(pool),
    }
    if given_to:
        manifest["fills"] = [{"pool": pool_name, "styles": given_to}]
    else:
        style = build_style(args.name, style_id, pool_name, pool, args.from_style)
        (out / "styles").mkdir(parents=True, exist_ok=True)
        (out / "styles" / (style_id + ".json")).write_text(
            json.dumps(style, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
        manifest["styles"] = ["styles/%s.json" % style_id]
    (out / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")

    beats = sorted({f["beats"] for f in pool})
    print("%d fills from %d MIDI file(s) -> %s" % (len(pool), len(files), out))
    print("  beats %s" % ", ".join("%g" % b for b in beats[:12]) + (" ..." if len(beats) > 12 else ""))
    print("  bpm %.0f .. %.0f" % (min(f["bpm"] for f in pool), max(f["bpm"] for f in pool)))
    print("  for %s, pool fills/%s" % (", ".join(given_to) or "style %s (%s)" % (style_id, args.name), pool_name))
    return 0


if __name__ == "__main__":
    sys.exit(main())
