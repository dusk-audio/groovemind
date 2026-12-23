# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
"""The drum machine: every sound of it is computed here. A take is one stroke at one strength, and like
on an analogue machine no two strokes are quite the same."""
import zlib

import numpy as np

from .dsp import RATE, equalise, saturate

LAYERS, REPEATS = 5, 4


def _time(seconds):
    return np.arange(int(seconds * RATE)) / RATE


def _fall(t, seconds):
    """Decay by 60 dB in `seconds`."""
    return 10.0 ** (-3.0 * t / seconds)


def _sweep(t, top, bottom, seconds):
    """A tone that drops from `top` to `bottom` Hz, most of it within `seconds`."""
    return np.sin(2 * np.pi * np.cumsum(bottom + (top - bottom) * np.exp(-t / seconds)) / RATE)


def _metal(t, rng, base, ratios=(1.0, 1.342, 1.481, 1.733, 1.932, 2.546)):
    """Square waves that have nothing to do with one another, as cymbals are faked in hardware."""
    out = np.zeros((len(t), 2))
    for k, r in enumerate(ratios):
        f = base * r * (1 + rng.normal() * 0.004)
        for c in range(2):
            phase = f * (1 + (0.0015 if c else -0.0015) * (k % 3 - 1)) * t + rng.random()
            out[:, c] += np.tanh(6 * np.sin(2 * np.pi * phase))
    return out / len(ratios)


def _noise(t, rng, spread=0.6):
    mid, side = rng.normal(size=len(t)), rng.normal(size=len(t))
    return np.stack([mid + spread * side, mid - spread * side], 1) * 0.35


def _both(mono):
    return np.stack([mono, mono], 1)


def _kick(hard, rng):
    t = _time(0.75)
    body = _sweep(t, 130 + 150 * hard, 47 * (1 + rng.normal() * 0.004), 0.020) * _fall(t, 0.75) * np.minimum(1, t / 0.0006)
    click = equalise(_noise(t, rng, 0.0), [("hp", 1500), ("lp", 7000)]) * _fall(t, 0.018)[:, None] * (0.2 + 0.7 * hard)
    return saturate(_both(body) + click, 3 + 4 * hard)


def _snare(hard, rng):
    t = _time(0.6)
    tone = _sweep(t, 330, 186 * (1 + rng.normal() * 0.004), 0.010) * _fall(t, 0.20) + 0.3 * _sweep(t, 480, 331, 0.008) * _fall(t, 0.11)
    wires = equalise(_noise(t, rng), [("hp", 700), ("lp", 7000, 1), ("high", 9000, -4)]) * _fall(t, 0.32 + 0.14 * hard)[:, None]
    return saturate(_both(0.75 * tone) + wires * (0.6 + 0.6 * hard), 2 + 3 * hard)


def _clap(hard, rng):
    t = _time(0.7)
    hands = np.zeros(len(t))
    for at in (0.0, 0.0105 + rng.normal() * 0.0006, 0.0205 + rng.normal() * 0.0008):
        hands += np.where(t >= at, _fall(np.maximum(t - at, 0), 0.030), 0)
    tail = np.where(t >= 0.029, _fall(np.maximum(t - 0.029, 0), 0.34), 0)
    return equalise(_noise(t, rng, 0.9) * (hands + 0.75 * tail)[:, None], [("hp", 700), ("bell", 1250, 8, 1.0), ("high", 6000, -8 + 3 * hard)])


def _rim(hard, rng):
    t = _time(0.25)
    tone = np.sin(2 * np.pi * 1720 * t) * _fall(t, 0.055) + 0.8 * np.sin(2 * np.pi * 455 * t + 0.4) * _fall(t, 0.075)
    return saturate(_both(tone) + equalise(_noise(t, rng, 0.2), [("hp", 3000)]) * _fall(t, 0.012)[:, None], 5)


def _hat(seconds, base=420.0):
    def play(hard, rng):
        t = _time(max(0.3, seconds * 1.3))
        x = 0.7 * _metal(t, rng, base) + 0.5 * _noise(t, rng, 0.8)
        x = equalise(x, [("hp", 4200 - 900 * hard, 3), ("bell", 7500, 4, 0.7), ("high", 10000, -6)])
        return x * (_fall(t, seconds * (0.8 + 0.3 * hard)) + 0.8 * _fall(t, 0.02))[:, None]
    return play


def _tom(pitch):
    def play(hard, rng):
        t = _time(0.9)
        body = _sweep(t, pitch * (1.5 + 0.5 * hard), pitch * (1 + rng.normal() * 0.004), 0.030) * _fall(t, 0.75)
        skin = equalise(_noise(t, rng, 0.4), [("bell", pitch * 6, 8, 0.8), ("lp", 6000)]) * _fall(t, 0.05)[:, None]
        return saturate(_both(body) + skin * (0.3 + 0.5 * hard), 3)
    return play


def _cymbal(seconds, base, metal, edge, air=1.0):
    def play(hard, rng):
        t = _time(seconds * 1.1)
        x = metal * _metal(t, rng, base) + (1 - metal) * _noise(t, rng, 1.0)
        low = equalise(x, [("hp", edge), ("lp", 7000)]) * _fall(t, seconds * 0.8)[:, None]
        high = equalise(x, [("hp", 7000, 3)]) * _fall(t, seconds)[:, None]
        return (1.6 * low + high * air * (0.5 + 0.4 * hard)) * np.minimum(1, t / 0.001)[:, None]
    return play


def _shaker(hard, rng):
    t = _time(0.25)
    swing = np.exp(-((t - 0.035) / 0.022) ** 2) + 0.35 * np.exp(-((t - 0.10) / 0.030) ** 2)
    return equalise(_noise(t, rng, 0.5), [("hp", 4500, 3), ("bell", 8000, 4, 0.8)]) * swing[:, None]


SOUNDS = {
    "kick": _kick, "snare": _snare, "clap": _clap, "rim": _rim, "hat": _hat(0.22), "foot": _hat(0.16, 380.0), "open": _hat(0.8),
    "tom1": _tom(134.0), "tom2": _tom(110.0), "tom3": _tom(90.0), "floor": _tom(70.0),
    "crash1": _cymbal(3.4, 290.0, 0.35, 1500), "crash2": _cymbal(2.8, 350.0, 0.45, 1800),
    "ride": _cymbal(2.4, 410.0, 0.7, 2000, 2.4), "bell": _cymbal(2.0, 560.0, 0.9, 1100, 3.5), "shaker": _shaker,
}


def take(sound, layer, repeat):
    """Stereo, at RATE. Layers and repeats count from 1."""
    rng = np.random.default_rng(zlib.crc32(f"{sound} {layer} {repeat}".encode()))
    x = SOUNDS[sound]((layer - 1) / (LAYERS - 1), rng)
    return x * 10 ** ((layer - LAYERS) * 4.0 / 20)
