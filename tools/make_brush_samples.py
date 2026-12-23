#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
"""Builds assets/brushes from the "Swirly Drums" samples by Karoryfer Samples (CC0 1.0).

    git clone https://github.com/sfzinstruments/karoryfer.swirly-drums
    python3 tools/make_brush_samples.py karoryfer.swirly-drums/Samples assets/brushes

Needs numpy. Writes brushes.wav (every sound back to back, mono, 16 bit) and brushes.inc (where each
sound starts, for core/BrushKit.cpp).

  Strokes   On the snare: both microphones mixed, the closed-in top end of the recording opened up,
            levelled, so that velocity alone decides how loud a stroke is, and trimmed to its attack.
  Drums     The rest of the kit, played with the same brushes: levelled and trimmed.
  Textures  Bristles stirring at three speeds. Any swell of their own is taken out and the ends are
            joined: BrushKit gives them the tempo.
"""
import os
import sys
import wave

import numpy as np

RATE = 44100

# Balance the strokes and textures are brought to, in dB by frequency.
STROKE_TARGET = {80: -10, 125: 0, 200: 8, 315: -1, 400: -3, 500: -7, 630: -8, 1000: -7, 1250: -5, 1600: -2,
                 2000: 0, 5000: 2, 6300: 1, 8000: -1, 10000: -3.5, 12500: -7, 16000: -12}
STIR_TARGET = {80: -40, 125: -34, 200: -24, 315: -14, 500: -10, 800: -7, 1000: -5, 1250: -3, 1600: -1.5, 2500: 0,
               5000: 0, 6300: 0, 8000: -1, 10000: -4.5, 12500: -12, 16000: -21}

# name, folder/prefix, velocity layers from soft to hard, round robins, longest in seconds, how much
# louder the wires are as they land (they arrive spread out, which leaves a tap without an edge)
STROKES = [
    ("Tap",   "snare_main/snare_hit",  (2, 5, 7, 9, 11), (1, 2, 3, 4), 0.34, 0.8),
    ("Edge",  "snare_edge/snare_edge", (2, 4, 6),        (1, 2, 3),    0.26, 0.3),
    ("Slap",  "snare_dig/snare_dig",   (3, 4, 5, 6),     (1, 2, 3),    0.36, 0.9),
]
# name, folder/prefix, microphones and their share, velocity layers, round robins, seconds, low cut in Hz
DRUMS = [
    ("Kick",     "marching_kick/marching_kick", {"_beater": 1.0, "_reso": 0.8}, (4, 9, 14, 19), (1, 2, 3), 0.60, 28),
    ("HatFoot",  "hat_foot/hh_foot",            {"": 1.0},                      (2, 5, 8),      (1, 2, 3), 0.30, 260),
    ("HatShut",  "hat_closed/hh_closed",        {"": 1.0},                      (3, 6, 10),     (1, 2, 3), 0.30, 220),
    ("HatHalf",  "hat_half/hh_half",            {"": 1.0},                      (3, 7),         (1, 2),    1.10, 220),
    ("Ride",     "ride/ride",                   {"": 1.0},                      (4, 8, 12),     (1, 2),    2.00, 160),
    ("Crash",    "crash/crash",                 {"": 1.0},                      (4, 9),         (1, 2),    2.40, 160),
    ("TomHigh",  "tom_mhi/tom_mhi",             {"": 1.0},                      (3, 7),         (1, 2),    0.80, 70),
    ("TomFloor", "tom_floor/tom_floor",         {"": 1.0},                      (3, 8),         (1, 2),    1.10, 45),
]
# A marching drum is all fundamental. This makes a bass drum of it: weight below, a little beater above.
KICK_SHAPE = {25: 9, 50: 11, 63: 5.5, 80: 0.5, 100: 5.5, 125: 7, 160: 2, 250: 1, 500: -2, 1500: 0, 3000: 6, 8000: 7}
# On top of that for the hardest layer, which has to carry a train beat.
KICK_HARD = {25: 7, 45: 11, 60: 8, 80: 4, 125: 4, 180: 3, 300: 0}
TEXTURES = [(2, 1), (3, 1), (4, 2)]  # speed layer, round robin
TEXTURE_SECONDS = 3.0


def read(path):
    with wave.open(path) as w:
        assert w.getframerate() == RATE and w.getsampwidth() == 2, path
        return np.frombuffer(w.readframes(w.getnframes()), "<i2").reshape(-1, w.getnchannels()).mean(1) / 32768.0


def spectrum(x, size=8192):
    """Power per bin, averaged over half-overlapping windows."""
    if len(x) < size:
        x = np.pad(x, (0, size - len(x)))
    win = np.hanning(size)
    return np.mean([np.abs(np.fft.rfft(x[i:i + size] * win)) ** 2 for i in range(0, len(x) - size + 1, size // 2)], 0)


def smooth(power, octaves=1 / 3):
    f = np.arange(len(power)) + 0.5
    total = np.concatenate([[0], np.cumsum(power)])
    lo = np.clip((f * 2 ** (-octaves / 2)).astype(int), 0, len(power) - 1)
    hi = np.clip((f * 2 ** (octaves / 2)).astype(int) + 1, 1, len(power))
    return (total[hi] - total[lo]) / (hi - lo)


def equaliser(power, target, size, most=16.0):
    """Minimum-phase filter that brings `power` to `target`, both seen relative to 1-6 kHz."""
    f = np.fft.rfftfreq(size, 1 / RATE)
    mid = (f >= 1000) & (f < 6000)
    # Equal energy per octave is flat here, as an ear hears it: bins count by 1/f.
    have = 10 * np.log10(np.interp(f, np.fft.rfftfreq((len(power) - 1) * 2, 1 / RATE), smooth(power)) * np.maximum(f, 20) + 1e-20)
    want = np.interp(np.log(np.maximum(f, 20)), np.log(list(target)), list(target.values()))
    gain = np.clip((want - want[mid].mean()) - (have - have[mid].mean()), -most, most)
    gain[f > 17000] = gain[f <= 17000][-1]
    return minimum_phase(gain, size)


def minimum_phase(gain, size):
    """Filter with `gain` in dB per bin that starts at once instead of ringing ahead of the sound."""
    whole = np.concatenate([gain, gain[-2:0:-1]]) / 20 * np.log(10)
    cep = np.fft.ifft(whole).real
    fold = np.zeros(size)
    fold[0], fold[size // 2] = 1, 1
    fold[1:size // 2] = 2
    return np.exp(np.fft.fft(cep * fold))


def shape(points, size=16384):
    f = np.fft.rfftfreq(size, 1 / RATE)
    return minimum_phase(np.interp(np.log(np.maximum(f, 20)), np.log(list(points)), list(points.values())), size)


def filtered(x, eq):
    """Overlap-free convolution, long enough that nothing wraps around."""
    ir = np.fft.ifft(eq).real[:4096] * np.concatenate([np.ones(2048), np.hanning(4096)[2048:]])
    n = 1 << int(np.ceil(np.log2(len(x) + len(ir))))
    return np.fft.irfft(np.fft.rfft(x, n) * np.fft.rfft(ir, n), n)[:len(x)]


def low_cut(x, hz):
    n = 1 << int(np.ceil(np.log2(len(x) * 2)))
    f = np.fft.rfftfreq(n, 1 / RATE)
    return np.fft.irfft(np.fft.rfft(x, n) * (f / hz) ** 2 / (1 + (f / hz) ** 2), n)[:len(x)]


def attack(x, snap, split=450.0):
    """A clearer edge on top. Below `split` the drum speaks a little later, and for longer."""
    n = 1 << int(np.ceil(np.log2(len(x) * 2)))
    f = np.fft.rfftfreq(n, 1 / RATE)
    low = np.fft.irfft(np.fft.rfft(x, n) / (1 + (f / split) ** 4), n)[:len(x)]
    ms = np.arange(len(x)) / RATE * 1000
    return (x - low) * (1 + snap * np.exp(-ms / 9)) + low * (1 - 0.75 * np.exp(-ms / 12)) * 10 ** (np.minimum(ms, 45) / 45 * 5 / 20)


def tame(x, limit):
    """Rounds off single peaks, leaves everything below half the limit alone."""
    return x / (1 + (np.abs(x) / limit) ** 4) ** 0.25


def onset(x):
    """First sample of the attack: where the level leaves the noise before the stroke."""
    env = np.sqrt(np.convolve(x ** 2, np.ones(32) / 32, "same"))
    return max(0, int(np.argmax(env > env.max() * 0.06)) - 24)


def fade_out(x, seconds):
    n = min(len(x), int(seconds * RATE))
    x[-n:] *= np.cos(np.linspace(0, np.pi / 2, n)) ** 2
    return x


def strokes(samples):
    for name, prefix, layers, robins, longest, snap in STROKES:
        raw = {}
        for layer in layers:
            for rr in robins:
                mics = [read(os.path.join(samples, "%s_vl%d_rr%d_%s.wav" % (prefix, layer, rr, mic))) for mic in ("btm", "top")]
                n = min(map(len, mics))
                raw[layer, rr] = mics[0][:n] + 0.6 * mics[1][:n]
        # One filter per layer: a hard stroke keeps more body than a soft one.
        for li, layer in enumerate(layers):
            cut = {rr: raw[layer, rr][onset(raw[layer, rr]):][:int(longest * RATE)].copy() for rr in robins}
            power = np.mean([spectrum(x[:4096], 4096) / (x[:4096] ** 2).mean() for x in cut.values()], 0)
            eq = equaliser(power, STROKE_TARGET, 8192)
            for ri, rr in enumerate(robins):
                x = attack(low_cut(filtered(cut[rr], eq), 70), snap)
                x = tame(x / np.sqrt((x[:int(0.06 * RATE)] ** 2).mean()), 3.6)
                x /= np.sqrt((x[:int(0.06 * RATE)] ** 2).mean())
                yield "BrushSound::%s" % name, li, ri, fade_out(x, longest * 0.45)


def drums(samples):
    for name, prefix, mics, layers, robins, longest, floor in DRUMS:
        for li, layer in enumerate(layers):
            for ri, rr in enumerate(robins):
                parts = [share * read(os.path.join(samples, "%s_vl%d_rr%d%s.wav" % (prefix, layer, rr, mic))) for mic, share in mics.items()]
                x = sum(p[:min(map(len, parts))] for p in parts)
                x = low_cut(x[onset(x):][:int(longest * RATE)].copy(), floor)
                if name == "Kick":
                    x = filtered(x, shape(KICK_SHAPE))
                    if li == len(layers) - 1:
                        x = filtered(x, shape(KICK_HARD))
                    # The harder it is hit, the longer the head moves.
                    x *= 10 ** (np.minimum(np.arange(len(x)) / RATE, 0.12) / 0.12 * (2 + 1.5 * li) / 20)
                x /= np.sqrt((x[:int(0.06 * RATE)] ** 2).mean())
                if name == "Kick":
                    x = tame(x, 2.3)
                    x /= np.sqrt((x[:int(0.06 * RATE)] ** 2).mean())
                yield "BrushSound::%s" % name, li, ri, fade_out(x, longest * 0.6)


def textures(samples):
    for li, (layer, rr) in enumerate(TEXTURES):
        x = read(os.path.join(samples, "snare_stir/stir_dl%d_rr%d.wav" % (layer, rr)))
        x = low_cut(filtered(x, equaliser(spectrum(x), STIR_TARGET, 8192)), 150)
        n, join = int(TEXTURE_SECONDS * RATE), int(0.12 * RATE)
        # The steadiest stretch, then what is left of the hand's own rhythm divided out.
        env = np.sqrt(np.convolve(x ** 2, np.hanning(int(0.25 * RATE)), "same"))
        edge = int(0.3 * RATE)
        starts = range(edge, len(x) - n - join - edge, RATE // 20)
        at = min(starts, key=lambda s: np.log(env[s:s + n + join]).std())
        x, env = x[at:at + n + join], env[at:at + n + join]
        x = x / env
        t = np.linspace(0, np.pi / 2, join)
        loop = x[:n].copy()
        loop[:join] = x[:join] * np.sin(t) + x[n:n + join] * np.cos(t)
        yield "BrushSound::Stir", li, 0, loop / np.sqrt((loop ** 2).mean())


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    samples, out = sys.argv[1:]
    os.makedirs(out, exist_ok=True)
    pcm, rows, at = [], [], 0
    for sound, layer, robin, x in list(strokes(samples)) + list(drums(samples)) + list(textures(samples)):
        # Stored as loud as 16 bits allow; `level` brings all of them back to the same loudness.
        peak = np.abs(x).max() / 0.985
        pcm.append(np.round(x / peak * 32767).astype("<i2"))
        rows.append("    { %-22s %d, %d, %7d, %6d, %.4ff }," % (sound + ",", layer, robin, at, len(x), peak))
        at += len(x)
    with wave.open(os.path.join(out, "brushes.wav"), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(np.concatenate(pcm).tobytes())
    with open(os.path.join(out, "brushes.inc"), "w") as f:
        f.write("// Written by tools/make_brush_samples.py. Do not edit.\n")
        f.write("// sound, layer (soft to hard, slow to fast), round robin, first frame, frames, level\n")
        f.write("\n".join(rows) + "\n")
    print("%d sounds, %.1f s, %.2f MB" % (len(rows), at / RATE, at * 2 / 1e6))


if __name__ == "__main__":
    main()
