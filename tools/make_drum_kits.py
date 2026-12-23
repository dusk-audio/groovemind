#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
"""Builds GrooveMind's sampled drum kits from freely usable (CC0 1.0) multi-microphone recordings.

    python3 tools/make_drum_kits.py <folder with the libraries> <output .gmpak> [kit | kit/drum,drum ...]

Which libraries, and where they come from, is in tools/drumkit/recipes.py. Needs numpy, scipy and
soundfile. Drums whose recipe has not changed since the last run are left as they are; notes about
them are kept next to the pack, in <output>.build.

Every hit is mixed the way an engineer would: close microphones and overheads are balanced, lined up,
equalised and compressed into one stereo file for the drum's own bus. The same hit in a room becomes a
second file on the room bus, so that GrooveMind's mixer can blend it. All hits of one drum are brought
to the same loudness, and an SFZ velocity curve decides how loud they play: velocity then moves
smoothly while the tone changes from layer to layer.
"""
import hashlib
import json
import os
import re
import sys
from concurrent.futures import ProcessPoolExecutor

import numpy as np
import soundfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drumkit import dsp, synth                                                # noqa: E402
from drumkit.recipes import CORRECTIONS, DRUMS, KITS, LIBRARIES, SOURCES       # noqa: E402
from drumkit.dsp import RATE, db, lin                                         # noqa: E402

LEAD = 0.0005     # kept in front of the attack, seconds
PACK = dict(id="com.duskaudio.groovemind.kits", name="GrooveMind Drum Kits", version="1.0.0", author="Dusk Audio",
            description="The sampled kits GrooveMind's drummers play.")   # DrumKits.hpp knows it by its id
BUSES = {"kick": 1, "snare": 2, "hat": 3, "tom": 4, "cymbal": 5, "perc": 7}
ROOM_BUS = 6
PLAYED = ("note", "level", "curve", "ringing", "damp", "choke", "reach")   # only write_sfz needs these
CURVE_AT = (1, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 127)


# --- reading the libraries -------------------------------------------------------------------------

def find_takes(root, source, mic):
    """[(layer, round robin, path)] of the recordings one microphone made of one articulation."""
    if source.startswith("synth."):
        return [(vl, rr, (source[6:], vl, rr)) for vl in range(1, synth.LAYERS + 1) for rr in range(1, synth.REPEATS + 1)]
    pattern = SOURCES[source].replace("{mic}", mic)
    folder, name = os.path.split(pattern)
    regex = re.compile(re.escape(name).replace(r"\{vl\}", r"(?P<vl>\d+)", 1).replace(r"\{vl\}", r"\d+")
                       .replace(r"\{rr\}", r"(?P<rr>\d+)") + "$")
    folders = [folder]
    if "{rr}" in folder:
        folders = [folder.replace("{rr}", str(k)) for k in range(1, 17)]
    found = []
    for k, f in enumerate(folders):
        path = os.path.join(root, f)
        for entry in sorted(os.listdir(path)) if os.path.isdir(path) else ():
            m = regex.match(entry)
            if m:
                g = m.groupdict()
                found.append((int(g.get("vl") or 1), int(g.get("rr") or k + 1), os.path.join(path, entry)))
    return found


def read(path, tune):
    if isinstance(path, tuple):
        return synth.take(*path)
    x, rate = soundfile.read(path, dtype="float64", always_2d=True)
    return dsp.resample(x, rate) if not tune else retune(x, rate, tune)


def retune(x, rate, semitones):
    """Plays the recording faster or slower, like a head tightened or let down."""
    from fractions import Fraction
    from scipy import signal
    f = Fraction(RATE / rate / 2.0 ** (semitones / 12.0)).limit_denominator(480)
    return signal.resample_poly(x, f.numerator, f.denominator, axis=0, window=("kaiser", 9.0))


def fit(x, frames):
    return x[:frames] if len(x) >= frames else np.pad(x, ((0, frames - len(x)), (0, 0)))


# --- one hit ---------------------------------------------------------------------------------------

def listen(paths, mic, desk, tune):
    """What one microphone, or a pair of them ("left+right"), heard: as stereo, equalised."""
    if "+" in mic:
        left, right = (read(paths[m], tune)[:, :1] for m in mic.split("+"))
        n = min(len(left), len(right))
        x = np.concatenate([left[:n], right[:n]], 1)
    else:
        x = read(paths[mic], tune)
    if x.shape[1] == 1:
        x = dsp.pan(x[:, 0], desk.get("pan", 0.0))
    else:
        x = dsp.width(x[:, ::-1] if desk.get("swap") else x, desk.get("width", 1.0))
    return dsp.equalise(x, desk.get("eq"))


def set_up(hits, mics, tune):
    """Trims, lines up and phases the microphones against the first one, by the hardest hits, so that
    "gain" in a recipe is how much louder or softer than the first microphone one is heard."""
    settings, first = {}, None
    for mic, desk in mics.items():
        heard = [listen(paths, mic, desk, tune) for paths in hits]
        level = np.mean([dsp.loudness(x) for x in heard])
        late, sign = 0, 1.0
        if first is None:
            first = heard
        else:
            late = int(np.median([dsp.onset(x) - dsp.onset(f) for x, f in zip(heard, first)]))
            late = int(desk["early"] * 0.001 * RATE) if "early" in desk else int(np.clip(late, -0.004 * RATE, 0.012 * RATE))
            if "flip" in desk:
                sign = -1.0 if desk["flip"] else 1.0
            else:                                 # whichever leaves more body
                sums = []
                for way in (1.0, -1.0):
                    both = [dsp.equalise(fit(f, 14400) + way * fit(x[max(late, 0):], 14400), [("hp", 70), ("lp", 500)]) for x, f in zip(heard, first)]
                    sums.append(np.mean([dsp.loudness(y, weighted=False) for y in both]))
                sign = 1.0 if sums[0] >= sums[1] else -1.0
        settings[mic] = (sign * float(lin(desk.get("gain", 0.0) - level)), late)
    return settings


def blend(paths, mics, settings, tune):
    """The microphones of one hit, mixed, and the level of the noise they recorded."""
    mix, noise = None, 0.0
    for mic, desk in mics.items():
        gain, late = settings[mic]
        x = listen(paths, mic, desk, tune) * gain
        x = x[late:] if late >= 0 else np.pad(x, ((-late, 0), (0, 0)))
        noise += float((x[-int(0.05 * RATE):] ** 2).mean())
        if mix is None:
            mix = x
        else:
            n = max(len(mix), len(x))
            mix = fit(mix, n) + fit(x, n)
    return mix, np.sqrt(noise)


def strike(kit, drum, paths, desk, room_desk, impulse):
    """One hit: what goes on the drum's own bus and what goes on the room's."""
    tune = drum.get("tune", 0.0)
    x, noise = blend(paths, drum["mics"], desk, tune)
    x = dsp.equalise(x, CORRECTIONS.get(drum["from"]))
    x = dsp.equalise(x, drum.get("eq"))
    x = dsp.shape(x, *drum.get("shape", (0.0, 0.0)))
    if "comp" in drum:
        x = dsp.compress(x, **drum["comp"])
    x = dsp.saturate(x, drum.get("drive", 0.0))
    x = dsp.width(x, drum.get("width", 1.0))
    if "lean" in drum:
        x = dsp.lean(x, drum["lean"])
    start = max(0, dsp.onset(x) - int(LEAD * RATE))
    ramp = np.linspace(0, 1, max(2, int(LEAD * RATE * 0.8)))[:, None]

    wet = None
    if drum.get("room") is not None:
        treat = kit["room"]
        if "room_mics" in drum:
            wet, wet_noise = blend(paths, drum["room_mics"], room_desk, tune)
        else:
            wet, wet_noise = dsp.reverberate(x, impulse), 0.0
        wet = dsp.equalise(wet, list(treat.get("eq", ())) + list(drum.get("room_eq", ())))
        if "comp" in treat:
            wet = dsp.compress(wet, **treat["comp"])
        wet = dsp.saturate(wet, treat.get("drive", 0.0))[start:]
        wet = dsp.finish(wet, drum.get("room_length", kit["room"]["seconds"]), wet_noise, 0.3)
        wet[:len(ramp)] *= ramp

    x = x[start:]
    x[:len(ramp)] *= ramp
    x = dsp.finish(x, drum["length"], noise, drum.get("fade", 0.35 * drum["length"]))
    if wet is not None:
        wet *= lin(dsp.loudness(x, 0.5) - dsp.loudness(wet, 0.5) + drum["room"])
    return x, wet


def level_of(x, wet):
    """dB of the first 300 ms, both files together, as they reach the mixer."""
    n = int(0.3 * RATE)
    both = fit(x, n) + (fit(wet, n) if wet is not None else 0.0)
    return 10 * np.log10((both ** 2).sum() / n + 1e-20)


# --- one drum --------------------------------------------------------------------------------------

def zones(drum, takes):
    """[(layer names, hits)] from soft to hard. Libraries without round robins have many layers
    instead: neighbours stand in for repeats."""
    layers = {}
    for vl, rr, paths in takes:
        layers.setdefault(vl, []).append((rr, paths))
    wanted = drum.get("layers") or sorted(layers)
    groups = [[(vl, rr, p) for rr, p in sorted(layers[vl], key=lambda t: t[0])] for vl in wanted if vl in layers]
    pack = drum.get("pack")
    if pack:
        flat = [hit for g in groups for hit in g]
        groups = [flat[i:i + pack] for i in range(0, len(flat) - pack // 2, pack)]
    keep = drum.get("repeats")
    return [g[:keep] if keep else g for g in groups]


def recipe(kit_name, name):
    return {**DRUMS[name], **KITS[kit_name]["drums"][name]}


def stamp(kit_name, name):
    """Changes with anything that goes into a drum's recordings."""
    sources = [open(f).read() for f in (os.path.abspath(__file__), dsp.__file__, synth.__file__)]
    drum = {k: v for k, v in recipe(kit_name, name).items() if k not in PLAYED}
    return hashlib.sha1(json.dumps([sources, KITS[kit_name]["room"], drum, CORRECTIONS.get(drum["from"]), SOURCES.get(drum["from"])], sort_keys=True).encode()).hexdigest()


def make_drum(job):
    root, out, kit_name, name = job
    kit = KITS[kit_name]
    drum = recipe(kit_name, name)
    names = sorted({m for desk in (drum["mics"], drum.get("room_mics", {})) for mic in desk for m in mic.split("+")})
    by_take = {}
    for mic in names:
        for vl, rr, path in find_takes(root, drum["from"], mic):
            by_take.setdefault((vl, rr), {})[mic] = path
    takes = [(vl, rr, p) for (vl, rr), p in sorted(by_take.items()) if len(p) == len(names)]
    if not takes:
        raise SystemExit(f"{kit_name}/{name}: nothing found for {drum['from']}")

    impulse = None
    if drum.get("room") is not None and "room_mics" not in drum:
        r = kit["room"]
        impulse, _ = dsp.room(r["size"], drum.get("place", r["places"][drum["bus"]]), r["microphones"], r["walls"], r["seconds"])

    # Every hit as played, then all of them at one loudness.
    zone_list, played, tune = zones(drum, takes), [], drum.get("tune", 0.0)
    hardest = [p for _, _, p in zone_list[-1]]
    desk = set_up(hardest, drum["mics"], tune)
    room_desk = set_up(hardest, drum["room_mics"], tune) if "room_mics" in drum else None
    for hits in zone_list:
        played.append([strike(kit, drum, paths, desk, room_desk, impulse) for _, _, paths in hits])
    natural = [np.mean([dsp.loudness(blend(p, drum["mics"], desk, tune)[0]) for _, _, p in hits]) for hits in zone_list]

    folder = os.path.join(out, "Samples", kit_name, name)
    os.makedirs(folder, exist_ok=True)
    for old in os.listdir(folder):                # an earlier version of this drum may have had more hits
        if old.startswith(name + "_") and old.endswith(".flac"):
            os.remove(os.path.join(folder, old))
    regions, seconds = [], 0.0
    for z, hits in enumerate(played):
        loud = [level_of(*h) for h in hits]
        for k, (x, wet) in enumerate(hits):
            # Repeats keep half of what sets them apart, up to 0.7 dB: nobody strikes twice alike.
            own = np.clip(0.5 * (loud[k] - np.mean(loud)), -0.7, 0.7)
            gain = lin(own - loud[k])
            for stem, y in (("", x), ("_room", wet)):
                if y is None:
                    continue
                y = y * gain
                peak = np.abs(y).max()
                file = f"{name}_{z + 1:02d}_{k + 1}{stem}.flac"
                rng = np.random.default_rng(len(regions))
                pcm = y / peak * 0.89 * 32767 + rng.random(y.shape) - rng.random(y.shape)
                soundfile.write(os.path.join(folder, file), np.round(pcm).clip(-32768, 32767).astype(np.int16), RATE, "PCM_16")
                regions.append((z, k, len(hits), bool(stem), f"{kit_name}/{name}/{file}", float(db(peak / 0.89))))
                seconds += len(y) / RATE

    rel = np.maximum.accumulate(np.array(natural) - max(natural))
    setup = {m: (round(float(db(abs(g))), 1), "-" if g < 0 else "+", round(late * 1000 / RATE, 2)) for m, (g, late) in desk.items()}
    return dict(regions=regions, seconds=seconds, layers=[round(float(r), 1) for r in rel], desk=setup)


# --- the map ---------------------------------------------------------------------------------------

def velocities(layers, reach):
    """Upper velocity of each layer: as hard as it takes to be that loud on the real drum. The
    softest layer belongs to velocity 18 and below, whatever its level."""
    power = np.clip(-layers[0] / 17.0, 0.35, 2.4) * reach
    split = [int(np.clip(round(127 * 10 ** ((a + b) / 2 / (20 * power))), 2, 126)) for a, b in zip(layers[:-1], layers[1:])]
    for i in range(1, len(split)):
        split[i] = max(split[i], split[i - 1] + 1)
    for i in range(len(split)):                      # and room for the layers above
        split[i] = min(split[i], 127 - len(split) + i)
    return [0] + split + [127]


def write_sfz(path, kit_name, made):
    kit = KITS[kit_name]
    drums = {name: recipe(kit_name, name) for name in kit["drums"]}
    titles = sorted({LIBRARIES[SOURCES[d["from"]].split("/")[0]]["title"] for d in drums.values() if d["from"] in SOURCES})
    lines = [f"// {kit['title']}, a GrooveMind drum kit. Built by tools/make_drum_kits.py.",
             f"// Made of CC0 1.0 recordings: {', '.join(titles)}." if titles else "// Computed, not recorded.",
             "", "<control>", "default_path=../Samples/", ""]
    for name, drum in drums.items():
        regions, edges = made[name]["regions"], velocities(made[name]["layers"], drum.get("reach", 1.0))
        bus = BUSES[drum["bus"]]
        opcodes = ["loop_mode=one_shot"]
        if "choke" in drum:
            opcodes.append(drum["choke"])
        opcodes.append(f"note_polyphony={drum['ringing']} off_mode=time off_time={drum['damp']}")
        opcodes.append(" ".join(f"amp_velcurve_{v}={(v / 127.0) ** drum['curve']:.4f}" for v in CURVE_AT))
        lines += [f"// {name}", "<master>", f"key={drum['note']} " + "\n".join(opcodes)]
        # note_polyphony counts by group. The room gets one of its own: a stroke must not find its
        # own close microphone among those that still ring, and cut it off.
        rooms = 100 + int(re.search(r"group=(\d+)", drum.get("choke", "group=0")).group(1))
        for z in sorted({r[0] for r in regions}):
            own = [r for r in regions if r[0] == z]
            lines.append(f"<group> lovel={edges[z] + 1 if z else 1} hivel={edges[z + 1]} seq_length={own[0][2]}")
            for _, k, _, room, file, volume in own:
                where = f"output={ROOM_BUS} group={rooms}" if room else f"output={bus}"
                lines.append(f"<region> seq_position={k + 1} {where} volume={volume + drum['level']:.2f} sample={file}")
        lines.append("")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write("\n".join(lines))


def write_pack(out):
    """What makes a folder of kits an expansion, and who recorded the drums."""
    kits = [dict(name=kit["title"], sfz=f"Kits/{file_name(kit)}", keymap="gm") for kit in KITS.values()]
    kits = [k for k in kits if os.path.exists(os.path.join(out, k["sfz"]))]
    with open(os.path.join(out, "manifest.json"), "w") as f:
        json.dump(dict(PACK, kits=kits), f, indent=2)
        f.write("\n")
    lines = ["The drums in these kits are recordings from the following libraries, whose authors dedicated them to",
             "the public domain under CC0 1.0 (https://creativecommons.org/publicdomain/zero/1.0/). Many thanks!", ""]
    for library in LIBRARIES.values():
        lines += [f"  {library['title']} by {library['by']}", f"  {library['url']}", ""]
    lines += ["GrooveMind's tools/make_drum_kits.py balanced their microphones, tuned, equalised, compressed and trimmed",
              "them, and added a room to most. The Club Machine is computed and contains no recordings.", ""]
    with open(os.path.join(out, "CREDITS.txt"), "w") as f:
        f.write("\n".join(lines))


def file_name(kit):
    return kit["title"].replace(" ", "_") + ".sfz"


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    root, out = sys.argv[1], sys.argv[2]
    wanted = {}
    for a in sys.argv[3:] or KITS:               # "Studio" or "Studio/snare,hat"
        k, _, d = a.partition("/")
        wanted[k] = d.split(",") if d else list(KITS[k]["drums"])
    cache = os.path.normpath(out) + ".build"     # what write_sfz needs of drums that were not rebuilt
    os.makedirs(cache, exist_ok=True)

    def note_of(k, d):
        return os.path.join(cache, f"{k}.{d}.json")

    def fresh(k, d):
        if not os.path.exists(note_of(k, d)):
            return False
        with open(note_of(k, d)) as f:
            made = json.load(f)
        # The samples are elsewhere than the notes on them, and may have been deleted or moved since.
        return made.get("stamp") == stamp(k, d) and all(
            os.path.isfile(os.path.join(out, "Samples", region[4])) for region in made["regions"])

    jobs = [(root, out, k, d) for k, drums in wanted.items() for d in drums if not fresh(k, d)]
    with ProcessPoolExecutor(max_workers=min(8, os.cpu_count() or 4)) as pool:
        for (_, _, k, d), made in zip(jobs, pool.map(make_drum, jobs)):
            with open(note_of(k, d), "w") as f:
                json.dump(dict(made, stamp=stamp(k, d)), f)
            desk = " ".join(f"{m}{sign}{late:g}ms" for m, (_, sign, late) in made["desk"].items())
            print(f"{k:10s} {d:10s} {len(made['regions']):4d} files {made['seconds']:6.1f} s  {desk}  layers at {made['layers']}", flush=True)
    for k in wanted:
        if not all(os.path.exists(note_of(k, d)) for d in KITS[k]["drums"]):
            print(f"{k}: not complete yet")
            continue
        made = {}
        for d in KITS[k]["drums"]:
            with open(note_of(k, d)) as f:
                made[d] = json.load(f)
        write_sfz(os.path.join(out, "Kits", file_name(KITS[k])), k, made)
        size = sum(os.path.getsize(os.path.join(b, f)) for b, _, fs in os.walk(os.path.join(out, "Samples", k)) for f in fs)
        print(f"{k}: {sum(m['seconds'] for m in made.values()):.0f} s of audio, {size / 1e6:.0f} MB")
    write_pack(out)


if __name__ == "__main__":
    main()
