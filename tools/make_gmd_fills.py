#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
"""Build the GrooveMind Fills pack from the Groove MIDI Dataset (GMD).

    python3 tools/make_gmd_fills.py [--gmd PATH] [--out DIR] [--fetch]

The Groove MIDI Dataset (magenta.tensorflow.org/datasets/groove, Google LLC, CC-BY 4.0) is
13.6 hours of drumming by ten drummers on a Roland TD-11 kit; 647 of its performances are
annotated `beat_type = fill`. This reads them, maps the TD-11's pitches to General MIDI
(the dataset's "Drum Mapping" table), cuts the fills that end on a bar line or on the middle
of the bar (tools/fills.py) and writes one pool per GMD style family:

    <out>/manifest.json               which of GrooveMind's styles plays which pools
    <out>/fills/<family>.json         the recorded fills (schema groovemind.fills/1)

The fills are CC-BY 4.0: DATASETS.md and THIRD_PARTY_LICENSES.md carry the attribution that
requires. The MIDI-only archive groove-v1.0.0-midionly.zip (3.11 MB) is looked for in
.cache/gmd/; --fetch downloads it there and it is checked against its published sha256.
"""
import argparse
import csv
import hashlib
import json
import sys
import urllib.request
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fills as filllib                                                        # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_ZIP = ROOT / ".cache/gmd/groove-v1.0.0-midionly.zip"
DEFAULT_OUT = ROOT / "Expansions/GrooveMind Fills.gmpak"
GMD_URL = "https://storage.googleapis.com/magentadata/datasets/groove/groove-v1.0.0-midionly.zip"
GMD_SHA256 = "651cbc524ffb891be1a3e46d89dc82a1cecb09a57c748c7b45b844c4841dcc1e"

# Pitches of the TD-11 that General MIDI does not name the same way (the dataset's "Drum
# Mapping" table): hi-hat edge hits and the rim of tom 3. Everything else is GM already.
TD11_TO_GM = {22: 42, 26: 46, 58: 43}

# GMD primary style -> the built-in styles that play its fills. Families GrooveMind has no style for
# go to the nearest one. A style only takes the fills that suit the bar (core/RecordedFills.cpp), so
# Blues, which is played in triplets, picks the shuffles out of rock and funk. Electronic has no
# drummer behind it, and nobody played these fills with brushes: those styles make up their own.
FAMILIES = {
    "afrocuban": ("latin",),
    "country": ("country",),
    "funk": ("funk", "blues"),
    "gospel": ("soul", "rnb"),
    "hiphop": ("hiphop", "rnb"),
    "jazz": ("jazz",),
    "latin": ("latin",),
    "neworleans": ("funk",),
    "pop": ("pop",),
    "punk": ("punk",),
    "reggae": ("latin",),
    "rock": ("rock", "pop", "blues"),
    "soul": ("soul", "rnb"),
}


def fetch_zip(dest):
    dest.parent.mkdir(parents=True, exist_ok=True)
    print("downloading %s" % GMD_URL)
    urllib.request.urlretrieve(GMD_URL, dest)


def open_dataset(path):
    """The folder of the dataset (its info.csv and MIDI files); a zip is checked and unpacked."""
    path = Path(path)
    if path.is_dir():
        return path / "groove" if (path / "groove" / "info.csv").exists() else path
    if path.is_file() and path.suffix == ".zip":
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        if digest != GMD_SHA256:
            raise SystemExit("%s is not the GMD MIDI archive (sha256 %s)" % (path, digest))
        target = path.with_suffix("")
        if not (target / "groove" / "info.csv").exists():
            with zipfile.ZipFile(path) as archive:
                archive.extractall(target)
        return target / "groove"
    raise SystemExit("no GMD folder or zip at %s" % path)


def read_fills(gmd_dir):
    """{family: [fill, ...]} from the dataset's performances annotated as fills."""
    pools = {}
    with open(gmd_dir / "info.csv", newline="", encoding="utf-8") as fh:
        for row in csv.DictReader(fh):
            if row["beat_type"] != "fill" or row["time_signature"] != "4-4":
                continue
            family = row["style"].split("/")[0]
            if family not in FAMILIES:
                continue
            bpm = float(row["bpm"])
            notes, sections, _tempo = filllib.read_midi(gmd_dir / row["midi_filename"])
            notes = [(beat, TD11_TO_GM.get(note, note), velocity) for beat, note, velocity in notes]
            pools.setdefault(family, []).extend(filllib.cut_fills(notes, sections, bpm))
    return pools


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--gmd", default=str(DEFAULT_ZIP),
                    help="the GMD MIDI archive or its unpacked folder (default: %s)" % DEFAULT_ZIP)
    ap.add_argument("--out", default=str(DEFAULT_OUT),
                    help="the pack folder to write (default: %s)" % DEFAULT_OUT)
    ap.add_argument("--fetch", action="store_true",
                    help="download the archive into .cache/gmd/ first when it is missing")
    args = ap.parse_args(argv)

    source = Path(args.gmd)
    if not source.exists() and args.fetch and source == DEFAULT_ZIP:
        fetch_zip(source)
    gmd_dir = open_dataset(source)

    pools = read_fills(gmd_dir)
    if not pools:
        raise SystemExit("no fills found in %s" % gmd_dir)

    out = Path(args.out)
    given = []
    for family in sorted(pools):
        pool = pools[family]
        filllib.write_pool(out / "fills" / (family + ".json"), pool)
        given.append({"pool": family + ".json", "styles": list(FAMILIES[family])})
        print("%-11s %4d fills, %3.0f..%3.0f bpm -> %s" % (
            family, len(pool), min(f["bpm"] for f in pool), max(f["bpm"] for f in pool), ", ".join(FAMILIES[family])))

    manifest = {
        "id": "com.duskaudio.groovemind.gmdfills",
        "name": "GrooveMind Fills (GMD)",
        "version": "1.0.0",
        "author": "Dusk Audio; fills from the Groove MIDI Dataset (Google LLC, CC-BY 4.0)",
        "description": "Recorded fills by real drummers, cut from the Groove MIDI Dataset's fill "
                       "performances (CC-BY 4.0, see DATASETS.md), for the built-in styles.",
        "fills": given,
    }
    (out / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
    print("%d fills in %d pools -> %s" % (sum(map(len, pools.values())), len(pools), out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
