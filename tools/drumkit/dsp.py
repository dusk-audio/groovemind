# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
"""Mixing desk for make_drum_kits.py: filters, dynamics, a room, levels. Everything works on
float arrays of shape (frames, channels) at RATE."""
from math import gcd

import numpy as np
from scipy import signal

RATE = 48000


def db(x):
    return 20.0 * np.log10(np.maximum(np.abs(x), 1e-12))


def lin(decibels):
    return 10.0 ** (np.asarray(decibels, dtype=float) / 20.0)


def resample(x, rate):
    if rate == RATE:
        return x
    g = gcd(rate, RATE)
    return signal.resample_poly(x, RATE // g, rate // g, axis=0, window=("kaiser", 9.0))


# --- filters ---------------------------------------------------------------------------------------

def _rbj(kind, freq, gain=0.0, q=0.7):
    w = 2 * np.pi * min(freq, RATE * 0.49) / RATE
    a, c, s = 10 ** (gain / 40), np.cos(w), np.sin(w)
    alpha = s / (2 * q)
    if kind == "bell":
        b0, b1, b2, a0, a1, a2 = 1 + alpha * a, -2 * c, 1 - alpha * a, 1 + alpha / a, -2 * c, 1 - alpha / a
    elif kind == "low":
        r = 2 * np.sqrt(a) * alpha
        b0, b1, b2 = a * ((a + 1) - (a - 1) * c + r), 2 * a * ((a - 1) - (a + 1) * c), a * ((a + 1) - (a - 1) * c - r)
        a0, a1, a2 = (a + 1) + (a - 1) * c + r, -2 * ((a - 1) + (a + 1) * c), (a + 1) + (a - 1) * c - r
    elif kind == "high":
        r = 2 * np.sqrt(a) * alpha
        b0, b1, b2 = a * ((a + 1) + (a - 1) * c + r), -2 * a * ((a - 1) + (a + 1) * c), a * ((a + 1) + (a - 1) * c - r)
        a0, a1, a2 = (a + 1) - (a - 1) * c + r, 2 * ((a - 1) - (a + 1) * c), (a + 1) - (a - 1) * c - r
    else:
        raise ValueError(kind)
    return np.array([[b0 / a0, b1 / a0, b2 / a0, 1.0, a1 / a0, a2 / a0]])


def equalise(x, bands):
    """bands: ("hp"|"lp", Hz[, order]) or ("low"|"bell"|"high", Hz, dB[, q])."""
    for band in bands or ():
        kind, freq = band[0], band[1]
        if kind in ("hp", "lp"):
            order = band[2] if len(band) > 2 else 2
            sos = signal.butter(order, min(freq, RATE * 0.49), "highpass" if kind == "hp" else "lowpass", fs=RATE, output="sos")
        else:
            sos = _rbj(kind, freq, band[2], band[3] if len(band) > 3 else 0.7)
        x = signal.sosfilt(sos, x, axis=0)
    return x


# --- dynamics --------------------------------------------------------------------------------------

_HOP = 16  # gain is worked out every 16 frames, a third of a millisecond


def _follow(level, attack, release):
    """One-pole follower with separate attack and release, in seconds, over hops."""
    up, down = np.exp(-_HOP / (attack * RATE)), np.exp(-_HOP / (release * RATE))
    out, state = np.empty(len(level)), 0.0
    for i, v in enumerate(level.tolist()):
        state = v + (up if v > state else down) * (state - v)
        out[i] = state
    return out


def _hops(x):
    n = -(-len(x) // _HOP)
    padded = np.zeros(n * _HOP)
    padded[:len(x)] = np.abs(x).max(1)
    return padded.reshape(n, _HOP).max(1)


def _apply(x, gain):
    at = np.arange(len(x))
    return x * np.interp(at, np.arange(len(gain)) * _HOP + _HOP / 2, gain)[:, None]


def compress(x, below_peak, ratio, attack=0.004, release=0.12, mix=1.0):
    """Threshold is `below_peak` dB under the clip's own peak, so that every layer is treated alike."""
    if not len(x) or ratio <= 1.0:
        return x
    env = _follow(_hops(x), attack, release)
    threshold = np.abs(x).max() * lin(-below_peak)
    gain = np.minimum(1.0, (np.maximum(env, 1e-9) / max(threshold, 1e-9)) ** (1.0 / ratio - 1.0))
    wet = _apply(x, gain)
    wet *= np.abs(x).max() / max(np.abs(wet).max(), 1e-9)
    return x * (1.0 - mix) + wet * mix


def shape(x, attack_db=0.0, sustain_db=0.0, fast=0.0008, slow=0.030, tail=0.25):
    """Transient designer: the attack is where a fast follower runs ahead of a slow one."""
    if not attack_db and not sustain_db:
        return x
    level = _hops(x)
    quick, lazy = _follow(level, fast, 0.020), _follow(level, slow, 0.060)
    rise = np.clip((quick - lazy) / np.maximum(quick, 1e-9), 0.0, 1.0)
    held = _follow(level, fast, tail)
    fall = np.clip((held - quick) / np.maximum(held, 1e-9), 0.0, 1.0)
    return _apply(x, lin(attack_db * rise + sustain_db * fall))


def saturate(x, drive_db):
    """Tape-like: soft, odd harmonics, at four times the rate so that nothing folds back."""
    if drive_db <= 0.0:
        return x
    peak = np.abs(x).max()
    if peak < 1e-9:
        return x
    k = lin(drive_db)
    up = signal.resample_poly(x / peak, 4, 1, axis=0)
    down = signal.resample_poly(np.tanh(up * k) / np.tanh(k), 1, 4, axis=0)[:len(x)]
    return down * peak


# --- stereo ----------------------------------------------------------------------------------------

def pan(mono, where):
    """Equal power, -1 left .. +1 right."""
    angle = (where + 1.0) * np.pi / 4
    return np.stack([mono * np.cos(angle), mono * np.sin(angle)], 1) * np.sqrt(2.0)


def width(x, amount):
    mid, side = x.mean(1), (x[:, 0] - x[:, 1]) * 0.5 * amount
    return np.stack([mid + side, mid - side], 1)


def lean(x, right_minus_left):
    """Scales the channels until the right one carries that many dB more than the left."""
    power = (x ** 2).sum(0) + 1e-20
    by = np.clip(right_minus_left - 10 * np.log10(power[1] / power[0]), -9.0, 9.0)
    return x * lin([-by / 2, by / 2])


# --- the room --------------------------------------------------------------------------------------

# How much of the sound each surface throws back, by octave band.
_BANDS = [125, 250, 500, 1000, 2000, 4000, 8000]
WALLS = {
    #          125   250   500    1k    2k    4k    8k
    "dry":   [0.72, 0.62, 0.52, 0.47, 0.44, 0.40, 0.33],
    "warm":  [0.84, 0.80, 0.74, 0.70, 0.64, 0.55, 0.42],
    "wood":  [0.80, 0.82, 0.81, 0.79, 0.76, 0.70, 0.58],
    "live":  [0.84, 0.87, 0.88, 0.88, 0.86, 0.82, 0.72],
    "stone": [0.90, 0.91, 0.92, 0.92, 0.91, 0.88, 0.79],
}


def room(size, source, microphones, walls, seconds, seed=1):
    """What two microphones hear of a click at `source`, in a box of `size` metres.

    Every reflection is the click seen in a mirror (image sources). They are shaken a little, more so
    the older they are, because walls are not flat and a drum is not a point: without it a box this
    regular whistles."""
    size, source = np.asarray(size, float), np.asarray(source, float)
    reach = 343.0 * seconds
    n = [int(np.ceil(reach / (2 * s))) for s in size]
    grid = np.stack(np.meshgrid(*[np.arange(-k, k + 1) for k in n], indexing="ij"), -1).reshape(-1, 3)
    rng = np.random.default_rng(seed)
    reflect = np.asarray(WALLS[walls])
    frames = int(seconds * RATE)
    trains = np.zeros((2, len(_BANDS), frames + 2))
    for flip in range(8):
        p = np.array([(flip >> k) & 1 for k in range(3)])
        image = (1 - 2 * p) * source + 2 * grid * size
        bounces = (np.abs(grid - p) + np.abs(grid)).sum(1)
        near = np.linalg.norm(image - np.asarray(microphones).mean(0), axis=1) < reach + 3
        image, hits = image[near], bounces[near]
        image = image + rng.normal(size=image.shape) * (0.012 * np.minimum(hits, 14))[:, None]
        sign = np.where(rng.random(len(hits)) < np.minimum(0.45, 0.05 * hits), -1.0, 1.0)  # diffusion
        for m, mic in enumerate(microphones):
            distance = np.maximum(np.linalg.norm(image - np.asarray(mic), axis=1), 0.3)
            at = distance / 343.0 * RATE
            keep = at < frames
            whole = at[keep].astype(int)
            part = at[keep] - whole
            for b, r in enumerate(reflect):
                air = np.exp(-distance[keep] * (_BANDS[b] / 1000.0) ** 1.6 * 0.00035)
                level = sign[keep] * r ** hits[keep] / distance[keep] * air
                trains[m, b] += np.bincount(whole, level * (1 - part), frames + 2)
                trains[m, b] += np.bincount(whole + 1, level * part, frames + 2)
    out = np.zeros((frames, 2))
    edges = [np.sqrt(a * b) for a, b in zip(_BANDS[:-1], _BANDS[1:])]
    for b in range(len(_BANDS)):  # split into octaves with linear phase, so the bands add up to one click
        taps = 1023
        if b == 0:
            fir = signal.firwin(taps, edges[0], fs=RATE)
        elif b == len(_BANDS) - 1:
            fir = signal.firwin(taps, edges[-1], fs=RATE, pass_zero=False)
        else:
            fir = signal.firwin(taps, [edges[b - 1], edges[b]], fs=RATE, pass_zero=False)
        for m in range(2):
            out[:, m] += signal.fftconvolve(trains[m, b, :frames], fir)[taps // 2:taps // 2 + frames]
    fade = int(0.25 * frames)
    out[-fade:] *= np.cos(np.linspace(0, np.pi / 2, fade))[:, None] ** 2
    first = np.abs(out).max(1).argmax()
    return out / np.sqrt((out ** 2).sum(0).mean()), first


def reverberate(x, impulse):
    mono = x.mean(1) if x.ndim > 1 else x
    return np.stack([signal.fftconvolve(mono, impulse[:, c]) for c in range(2)], 1)


# --- levels ----------------------------------------------------------------------------------------

_WEIGHT = np.vstack([_rbj("high", 1500, 4.0, 0.7), signal.butter(2, 55, "highpass", fs=RATE, output="sos")])


def loudness(x, seconds=0.3, weighted=True):
    """dB over the first `seconds`, weighted roughly like the ear does (after ITU-R BS.1770)."""
    y = signal.sosfilt(_WEIGHT, x, axis=0) if weighted else x
    n = int(seconds * RATE)
    return 10 * np.log10((y[:n] ** 2).sum() / n + 1e-20)


def onset(x, under_peak=26.0):
    """First frame within `under_peak` dB of the loudest one."""
    level = np.abs(x).max(1)
    return int(np.argmax(level > level.max() * lin(-under_peak)))


def quiet_from(x, noise, floor=66.0):
    """Frame from which on nothing is left but the recording's own noise."""
    hop = 480
    level = np.array([np.sqrt((x[i:i + hop] ** 2).mean()) for i in range(0, len(x), hop)])
    alive = np.nonzero(level > max(level.max() * lin(-floor), noise * 1.5))[0]
    return min(len(x), (alive[-1] + 3) * hop) if len(alive) else len(x)


def finish(x, seconds, noise, fade):
    """Cuts to `seconds`, or earlier where the sound has died away, and fades out over the last `fade`."""
    n = min(len(x), int(seconds * RATE), quiet_from(x, noise))
    x = x[:n].copy()
    k = int(min(0.5 * n, fade * RATE))
    x[n - k:] *= np.cos(np.linspace(0, np.pi / 2, k))[:, None] ** 2
    return x
