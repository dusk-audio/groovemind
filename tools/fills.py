#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
"""Recorded fills for a GrooveMind pack: MIDI in, fills/<pool>.json out.

A fill is a short figure of recorded notes that ends on a bar line or on the middle of the
bar (beat 3 of a 4/4 bar). The Session Drummer plays one in place of its own fill when a style
has recorded fills that suit the bar (docs/PackFormat.md, "Recorded fills").

This module is the shared half of tools/make_fills_pack.py (the user's own MIDI) and
tools/make_gmd_fills.py (the Groove MIDI Dataset): it reads Standard MIDI Files, cuts fills
out of a performance and writes the pool JSON.

One fill in a pool's `fills` array:
    beats           length, from the accent the fill ends on back to where it starts
    bpm             tempo the performance was played at
    notes           flat list: beat from the start of the fill, General MIDI note, velocity
Everything else the player wants to know (how busy a fill is, whether it is in triplets) it
works out from the notes: core/RecordedFills.cpp.
"""
import json
import struct
from pathlib import Path

# Fill lengths tried, longest first, on the grid of a quarter of a beat.
FILL_LENGTHS = (4.0, 3.75, 3.5, 3.25, 3.0, 2.75, 2.5, 2.25, 2.0, 1.75, 1.5, 1.25, 1.0, 0.75, 0.5)
POOL_SCHEMA = "groovemind.fills/1"
NANOS = 1e-6


def _vlq(data, i):
    """A MIDI variable-length quantity; returns (value, next index)."""
    value = 0
    for _ in range(4):
        byte = data[i]
        i += 1
        value = (value << 7) | (byte & 0x7F)
        if not byte & 0x80:
            return value, i
    raise ValueError("bad variable-length quantity")


def read_midi(path):
    """Notes, time-signature sections and tempo of a Standard MIDI File.

    Returns (notes, sections, bpm):
      notes     sorted [(beat, note, velocity)] of every note-on, all channels and tracks
      sections  [(first beat, beats per bar)] from the time signature events; 4/4 before the
                first one, a section lasts until the next
      bpm       the first set-tempo in beats per minute (120 when the file has none)
    """
    raw = Path(path).read_bytes()
    if len(raw) < 14 or raw[:4] != b"MThd":
        raise ValueError("%s: not a Standard MIDI File" % path)
    header = int.from_bytes(raw[4:8], "big")
    if header < 6:
        raise ValueError("%s: short MIDI header" % path)
    _fmt, tracks, division = struct.unpack(">HHH", raw[8:14])
    if division & 0x8000:
        raise ValueError("%s: SMPTE time division is not supported" % path)

    notes, tempos, signatures = [], [], []
    pos, order = 8 + header, 0
    for _ in range(tracks):
        if raw[pos:pos + 4] != b"MTrk":
            raise ValueError("%s: expected MTrk at byte %d" % (path, pos))
        length = int.from_bytes(raw[pos + 4:pos + 8], "big")
        p, end, tick, status = pos + 8, pos + 8 + length, 0, 0
        while p < end:
            delta, p = _vlq(raw, p)
            tick += delta
            first = raw[p]
            if first & 0x80:
                status = first
                p += 1
            if status == 0xFF:                      # meta event
                kind = raw[p]
                p += 1
                size, p = _vlq(raw, p)
                body = raw[p:p + size]
                p += size
                if kind == 0x51 and size == 3:
                    tempos.append((tick, 60000000.0 / int.from_bytes(body, "big")))
                elif kind == 0x58 and size >= 2:
                    signatures.append((tick, body[0], 1 << body[1]))
            elif status in (0xF0, 0xF7):            # sysex
                size, p = _vlq(raw, p)
                p += size
            elif status in (0xF1, 0xF3):
                p += 1
            elif status == 0xF2:
                p += 2
            elif status in (0xF6, 0xF8, 0xF9, 0xFA, 0xFB, 0xFC, 0xFE):
                pass
            elif 0x80 <= status <= 0xEF:            # channel message
                kind = status & 0xF0
                if kind in (0xC0, 0xD0):
                    p += 1
                else:
                    a, b = raw[p], raw[p + 1]
                    p += 2
                    if kind == 0x90 and b > 0:      # note-on (velocity 0 is a note-off)
                        notes.append((tick, order, a, b))
                        order += 1
            else:
                raise ValueError("%s: bad status byte 0x%02X at byte %d" % (path, status, p - 1))
        pos = end

    notes.sort(key=lambda n: (n[0], n[1]))
    beats = [(tick / division, note, velocity) for tick, _order, note, velocity in notes]

    sig_at = {}
    for tick, numerator, denominator in signatures:
        sig_at[tick] = (numerator, denominator)
    sig_at.setdefault(0, (4, 4))
    sections = [(tick / division, num * 4.0 / den) for tick, (num, den) in sorted(sig_at.items())]
    bpm = tempos[0][1] if tempos else 120.0
    return beats, sections, bpm


def bar_layout(sections, until_beat):
    """(bar start, beats in the bar) for every bar from beat 0 up to `until_beat`."""
    bars = []
    for i, (start, beats) in enumerate(sections):
        stop = sections[i + 1][0] if i + 1 < len(sections) else until_beat
        position = start
        while position < min(stop, until_beat) - NANOS:
            bars.append((position, beats))
            position += beats
    return bars


def make_fill(beats, notes, bpm):
    """One pool entry from notes at beats relative to the start of the fill."""
    beats = round(float(beats), 4)
    flat = []
    for beat, note, velocity in sorted(notes):
        at = min(round(float(beat), 4), round(beats - 0.0001, 4))  # a note stays inside the fill
        flat += [max(0.0, at), int(note), int(velocity)]
    return {"beats": beats, "bpm": round(float(bpm), 2), "notes": flat}


def cut_fills(notes, sections, bpm=120.0, min_notes=2, max_beats=4.0):
    """The fills of a performance: a window ending on every bar line and half-bar line.

    For each end point the longest window is taken (up to `max_beats` and the length of the
    bar or half bar it ends in) that holds at least `min_notes` notes, whose first note is in
    the first quarter of the window and whose last sounds within a beat of its end: a fill gets
    going at once and leads right up to its accent. Windows do not overlap, and the one on the
    bar line goes first. `notes` is [(beat, note, velocity)]; the result is pool entries
    (make_fill) in the order they were played.
    """
    notes = sorted(notes)
    if not notes:
        return []
    until = notes[-1][0] + 1.0
    fills, cursor = [], 0.0

    def take(end, max_len):
        """The best window ending at `end`: least lead-in before its first note, then longest."""
        best = None  # (key, length, start, end, inside)
        for length in FILL_LENGTHS:
            if length > max_len + NANOS:
                continue
            start = end - length
            if start < cursor - NANOS:
                continue
            inside = [n for n in notes if start - NANOS <= n[0] < end - NANOS]
            if len(inside) < min_notes:
                continue
            first = inside[0][0] - start
            last = inside[-1][0] - start
            if first > 0.25 * length + NANOS:
                continue        # a fill starts early and builds to its end
            if last < length - 1.0 - NANOS:
                continue        # nothing sounds in its last beat
            key = (round(first / length, 3), -length)
            if best is None or key < best[0]:
                best = (key, length, start, end, inside)
        return best

    for bar_start, bar_beats in bar_layout(sections, until):
        # The bar line is tried before the middle of the bar, so a full-bar fill is not cut in two.
        # Where that leaves the first half alone, there may be another fill in it.
        middle = bar_start + 0.5 * bar_beats
        second = take(bar_start + bar_beats, min(max_beats, bar_beats))
        first = take(middle, min(max_beats, 0.5 * bar_beats)) if second is None or second[2] >= middle - NANOS else None
        for best in (first, second):
            if best is None:
                continue
            _key, length, start, end, inside = best
            fills.append(make_fill(length, [(b - start, n, v) for b, n, v in inside], bpm))
            cursor = end
    return fills


def pool_json(fills):
    """The content of a pool file: the schema tag and the fills."""
    return {"schema": POOL_SCHEMA, "fills": fills}


def write_pool(path, fills):
    """Write a pool file the Session Drummer reads (RecordedFillPool::load)."""
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(pool_json(fills), separators=(",", ":")) + "\n", encoding="utf-8")
    return path
