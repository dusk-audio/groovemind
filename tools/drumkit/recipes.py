# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
"""What make_drum_kits.py mixes, and how.

A drum is one entry of DRUMS, overridden by the kit's own:

    from           which recordings (SOURCES), all layers and repeats unless `layers`, `repeats` or
                   `pack` say otherwise. `pack` makes repeats out of that many neighbouring layers.
    tune           semitones
    mics           the desk, see below; the first microphone is the reference for the others
    eq             filters as in dsp.equalise
    shape          dB of attack and of sustain; comp, drive: see dsp
    lean           how much louder the right channel is, dB. Left and right are the drummer's.
    length, fade   seconds
    room           dB of the room against the drum itself; `room_mics` for a recorded one
    level          dB of the first 300 ms at full velocity, as it reaches GrooveMind's mixer
    curve          loudness is velocity to the power of this
    ringing, damp  how many strokes ring on together, and how fast (seconds) an older one is cut
    choke          SFZ exclusive groups

A microphone (or two mono ones, "left+right"):

    gain, pan      dB louder than the first one, -1 .. +1 (mono microphones)
    width, swap    how much of a stereo pair's width stays; whether it was set up from the audience's side
    early, flip    milliseconds to advance it and its polarity; found out by itself if not given
    eq             filters
"""

# Folder a library unpacks to: what it is called, who made it, where it is. All of them CC0 1.0.
LIBRARIES = {
    "karoryfer.big-rusty-drums":   dict(title="Big Rusty Drums", by="Karoryfer Samples", url="https://github.com/sfzinstruments/karoryfer.big-rusty-drums"),
    "karoryfer.unruly-drums":      dict(title="Unruly Drums", by="Karoryfer Samples", url="https://github.com/sfzinstruments/karoryfer.unruly-drums"),
    "karoryfer.frankensnare":      dict(title="Frankensnare", by="Karoryfer Samples", url="https://github.com/sfzinstruments/karoryfer.frankensnare"),
    "karoryfer.gogodze-phu-vol-ii": dict(title="Gogodze Phu Vol II", by="Karoryfer Samples", url="https://github.com/sfzinstruments/karoryfer.gogodze-phu-vol-ii"),
    "virtuosity_drums":            dict(title="Virtuosity Drums", by="Versilian Studios and Karoryfer Samples", url="https://github.com/sfzinstruments/virtuosity_drums"),
}

_R = "karoryfer.big-rusty-drums/Samples/"
_U = "karoryfer.unruly-drums/Samples/"
_F = "karoryfer.frankensnare/Samples/"
_G = "karoryfer.gogodze-phu-vol-ii/Samples/{mic}_mic/"
_V = "virtuosity_drums/Samples/"


def _rusty(folder, name):
    return _R + folder + "/{mic}/" + name + "_vl{vl}_rr{rr}.flac"


def _unruly(folder, name):
    return _U + folder + "/{mic}/rr{rr}/" + name + "_vl{vl}_rr{rr}.flac"


def _frank(folder, name):
    return _F + folder + "/{mic}/" + name + "_vl{vl}_rr{rr}.flac"


def _virtu(drum, name, repeats=True):
    return _V + "{mic}/" + drum + "/{mic}_" + drum + "_" + name + "_vl{vl}" + ("_rr{rr}" if repeats else "") + ".flac"


SOURCES = {
    # 24" kick, 14" snare, toms from 14" to 22", heavy cymbals; one player, one room
    "rusty.kick": _rusty("kick_24/kick", "k"), "rusty.kick.open": _rusty("kick_24_nodamp/kick", "k_nodamp"),
    "rusty.snare": _rusty("snare_14/center", "sn_center"), "rusty.rimshot": _rusty("snare_14/rimshot", "sn_rims"),
    "rusty.sidestick": _rusty("snare_14/sidestick", "sn_ss"), "rusty.snare.brush": _rusty("snare_14/brush", "sn_b"),
    "rusty.tom14": _rusty("tom_14/center", "t14"), "rusty.tom15": _rusty("tom_15/center", "t15"),
    "rusty.tom18": _rusty("tom_18/center", "t18"), "rusty.tom22": _rusty("tom_22/center", "t22"),
    "rusty.tom14.brush": _rusty("tom_14/brush", "t14_b"),
    "rusty.hat.tight": _rusty("hihat_14/tc", "ht_tc"), "rusty.hat.shank": _rusty("hihat_14/tc_s", "ht_tc_s"),
    "rusty.hat.closed": _rusty("hihat_14/cl", "ht_cl"), "rusty.hat.open": _rusty("hihat_14/open", "ht_open"),
    "rusty.hat.half": _rusty("hihat_14/ho", "ht_ho"), "rusty.hat.foot": _rusty("hihat_14/chik", "ht_chik"),
    "rusty.hat.brush": _rusty("hihat_14/cl_brush", "ht_cl_b"),
    "rusty.crash": _rusty("crash_17/cr", "cr"), "rusty.crash.brush": _rusty("crash_17/brush", "cr_b"),
    "rusty.crash.sizzle": _rusty("crash_sizzle_17/cr", "crs"), "rusty.china": _rusty("china_18/cn", "cn"),
    "rusty.ride": _rusty("ride_22/rd", "rd"), "rusty.ride.bell": _rusty("ride_22/bl", "rd_bl"),
    "rusty.ride.brush": _rusty("ride_22/brush", "rd_b"),
    # 20" kick, 13", 14" and 22" snares, also with their snares off, as toms
    "unruly.kick": _unruly("k20", "kick_clean"), "unruly.kick.dirty": _unruly("k20", "kick_dirty"),
    "unruly.snare": _unruly("s14", "s14_center"), "unruly.rimshot": _unruly("s14", "s14_rimshot"),
    "unruly.snare.brush": _unruly("s14", "s14_b_center"), "unruly.snare.brushrim": _unruly("s14", "s14_b_rimshot"),
    "unruly.snare.brushdig": _unruly("s14", "s14_b_dig"), "unruly.snare22.brush": _unruly("s22", "s22_b_center"),
    "unruly.tom13": _unruly("s13", "s13_tom_clean"), "unruly.tom14": _unruly("s14", "s14_tom_clean"),
    "unruly.tom22": _unruly("s22", "s22_tom_clean"),
    "unruly.hat.tight": _unruly("h14", "hh_tight_tip"), "unruly.hat.closed": _unruly("h14", "hh_closed_tip"),
    "unruly.hat.open": _unruly("h14", "hh_open_tip"), "unruly.hat.foot": _unruly("h14", "hh_footchik"),
    "unruly.hat.brush": _unruly("h14", "hh_closed_brush"), "unruly.hat.openbrush": _unruly("h14", "hh_open_brush"),
    "unruly.crash": _unruly("c16", "cr_edge"), "unruly.crash.brush": _unruly("c16", "cr_brush"),
    "unruly.ride": _unruly("r20", "ride_bow"), "unruly.ride.bell": _unruly("r20", "ride_bell"),
    "unruly.ride.brush": _unruly("r20", "ride_brush"),
    # a dozen snares
    "maple": _frank("14p_basic", "sn"), "maple.sidestick": _frank("14p_basic", "ss"), "maple.muted": _frank("14p_muted", "sm"),
    "metal": _frank("14a_basic", "sn"), "metal.rimshot": _frank("14a_rimshot", "sr"), "metal.sidestick": _frank("14a_basic", "ss"),
    "birch": _frank("14s_basic", "sn"), "birch.sidestick": _frank("14s_basic", "ss"),
    "slim": _frank("14d_basic", "sn"), "slim.sidestick": _frank("14d_basic", "ss"), "slim.brush": _frank("14d_brush", "sb"),
    "piccolo": _frank("13b_basic", "sn"), "piccolo.rimshot": _frank("13b_rimshot", "sr"),
    # a jazz kit, heard by six microphones
    "jazz.kick": _virtu("kick", "snon"), "jazz.snare": _virtu("snare", "center", False),
    "jazz.rimshot": _virtu("snare", "rimshot", False), "jazz.sidestick": _virtu("snare", "crossstick", False),
    "jazz.tom": _virtu("htom", "center", False), "jazz.floor": _virtu("ltom", "center", False),
    "jazz.hat": _virtu("hh", "closed"), "jazz.hat.half": _virtu("hh", "half"), "jazz.hat.open": _virtu("hh", "open"),
    "jazz.hat.foot": _virtu("hh", "pedal"), "jazz.crash": _virtu("crash", "crash"), "jazz.sizzle": _virtu("crash", "sizzle"),
    "jazz.ride": _virtu("ride", "ride"), "jazz.bell": _virtu("ride", "bell"), "jazz.flatride": _virtu("flatride", "ride"),
    "jazz.tambourine": _V + "perc/{mic}/tambourine/Tamb1_Shake_rr{rr}_Close.wav",
    # an old kit through odd microphones
    "dusty.kick": _G + "ks_vl{vl}_rr{rr}.wav", "dusty.snare": _G + "sc_vl{vl}_rr{rr}.wav", "dusty.edge": _G + "se_vl{vl}_rr{rr}.wav",
    "dusty.sidestick": _G + "ss_vl{vl}_rr{rr}.wav", "dusty.tom1": _G + "th_vl{vl}_rr{rr}.wav", "dusty.tom2": _G + "tm_vl{vl}_rr{rr}.wav",
    "dusty.tom3": _G + "tl_vl{vl}_rr{rr}.wav", "dusty.hat": _G + "ht_vl{vl}_rr{rr}.wav", "dusty.hat.closed": _G + "hc_vl{vl}_rr{rr}.wav",
    "dusty.hat.open": _G + "ho_vl{vl}_rr{rr}.wav", "dusty.hat.foot": _G + "hf_vl{vl}_rr{rr}.wav",
}

# What a recording needs in any kit: microphones close to a drum hear too much between 300 and 800 Hz
# and too little on top, and some of these drums came with a boom or a ring.
CORRECTIONS = {
    "rusty.kick": [("bell", 180, 3, 1.0), ("high", 2500, 3)],
    "rusty.kick.open": [("bell", 500, -2, 0.7), ("high", 2500, 2)],
    "unruly.kick": [("bell", 50, 4, 1.0), ("bell", 190, -4, 1.0), ("high", 2500, 3)],
    "unruly.kick.dirty": [("bell", 50, 3, 1.0), ("bell", 220, -4, 0.9), ("high", 2500, 2)],
    "jazz.kick": [("bell", 400, -4, 0.7), ("high", 1500, 4)],
    "maple": [("bell", 110, 4, 1.0), ("bell", 480, -9, 0.7), ("high", 3500, 4)],
    "maple.muted": [("bell", 110, 4, 1.0), ("bell", 450, -9, 0.7), ("high", 2500, 5)],
    "metal": [("bell", 500, -5, 0.7), ("high", 3000, 3)],
    "birch": [("bell", 800, -4, 0.7), ("high", 5000, 5)],
    "slim": [("bell", 110, 4, 1.0), ("bell", 450, -8, 0.7), ("high", 3000, 3)],
    "piccolo": [("hp", 110, 3), ("bell", 380, -5, 0.8), ("high", 3500, 6)],
    "rusty.snare": [("hp", 110, 3), ("bell", 190, 3, 1.0), ("bell", 450, -7, 0.7), ("high", 5000, 5)],
    "unruly.snare": [("hp", 100), ("bell", 110, -5, 1.0), ("high", 4000, 5)],
    "jazz.snare": [("bell", 110, 4, 1.0), ("bell", 480, -8, 0.7), ("high", 3000, 6)],
    "dusty.snare": [("bell", 180, 6, 1.0), ("bell", 370, -6, 1.0), ("high", 1500, -4)],
    "metal.rimshot": [("bell", 480, -5, 0.7), ("high", 4000, 6)],
    "rusty.rimshot": [("hp", 100), ("bell", 190, 5, 1.0), ("bell", 370, -5, 1.0), ("high", 4000, 8)],
    "unruly.rimshot": [("hp", 110, 3), ("bell", 500, -4, 0.7), ("high", 4500, 6)],
    "jazz.rimshot": [("bell", 190, 6, 1.0), ("bell", 750, -8, 0.8), ("high", 4500, 6)],
    "dusty.edge": [("hp", 110), ("bell", 180, 4, 1.0), ("bell", 500, -3, 0.7)],
    "maple.sidestick": [("bell", 110, 8, 1.0), ("bell", 420, -8, 0.9), ("high", 3500, 8)],
    "metal.sidestick": [("bell", 150, 6, 1.0), ("bell", 1000, -6, 0.7), ("high", 4000, 8)],
    "birch.sidestick": [("bell", 110, 4, 1.0), ("bell", 450, -5, 0.8), ("high", 4500, 6)],
    "slim.sidestick": [("bell", 120, 8, 1.0), ("bell", 900, -7, 0.7), ("high", 3500, 8)],
    "rusty.sidestick": [("hp", 80), ("high", 5000, 4)],
    "jazz.sidestick": [("bell", 170, 6, 1.0), ("bell", 700, -4, 0.6), ("high", 8000, 3)],
    "dusty.sidestick": [("bell", 180, 4, 1.0)],
    "rusty.hat.tight": [("hp", 260), ("bell", 650, -9, 0.6)],
    "rusty.hat.closed": [("hp", 260), ("bell", 650, -8, 0.6)],
    "rusty.hat.shank": [("hp", 260), ("bell", 600, -9, 0.6)],
    "rusty.hat.open": [("hp", 300, 3), ("bell", 720, -13, 0.8), ("high", 5000, 3)],
    "rusty.hat.foot": [("hp", 200), ("bell", 620, -6, 0.6)],
    "unruly.hat.tight": [("bell", 600, -4, 0.6)],
    "unruly.hat.closed": [("bell", 600, -3, 0.6)],
    "unruly.hat.open": [("hp", 300, 3), ("bell", 720, -11, 0.8), ("high", 5000, 2)],
    "jazz.hat": [("hp", 280, 3), ("bell", 480, -8, 0.6), ("high", 9000, 2)],
    "jazz.hat.open": [("hp", 300, 3), ("bell", 750, -11, 0.7), ("high", 6000, 3)],
    "jazz.hat.foot": [("hp", 200), ("bell", 500, -6, 0.6)],
    "dusty.hat": [("hp", 220, 3)],
    "dusty.hat.open": [("hp", 280, 3), ("bell", 900, -9, 0.6), ("high", 8000, 4)],
    "dusty.hat.foot": [("hp", 200, 3), ("bell", 500, -5, 0.6)],
    "rusty.tom14": [("bell", 650, -8, 0.5), ("high", 3500, 8)],
    "rusty.tom15": [("bell", 450, -6, 0.6), ("high", 2500, 12)],
    "rusty.tom18": [("bell", 360, -5, 0.8), ("high", 2200, 13)],
    "rusty.tom22": [("bell", 360, -4, 0.8), ("high", 2200, 13)],
    "unruly.tom13": [("bell", 700, -5, 0.8), ("high", 2500, 14)],
    "unruly.tom14": [("bell", 200, -3, 1.0), ("high", 2500, 10)],
    "unruly.tom22": [("bell", 500, -10, 0.6), ("high", 4000, 8)],
    "jazz.tom": [("bell", 550, -12, 0.6), ("high", 3000, 8)],
    "jazz.floor": [("bell", 380, -5, 0.7), ("high", 2200, 11)],
    "dusty.tom1": [("bell", 700, -14, 0.5), ("high", 3000, -4)],
    "dusty.tom2": [("bell", 700, -14, 0.5), ("high", 3000, -4)],
    "dusty.tom3": [("bell", 700, -12, 0.5), ("high", 3000, -4)],
    "rusty.crash": [("hp", 200), ("bell", 500, -13, 0.6), ("bell", 3800, 4, 0.6)],
    "rusty.crash.sizzle": [("hp", 200), ("bell", 520, -10, 0.6), ("bell", 3000, 5, 0.7), ("high", 9000, -5)],
    "unruly.crash": [("hp", 260, 3), ("bell", 600, -9, 0.6), ("high", 7500, 6)],
    "jazz.crash": [("hp", 220), ("bell", 550, -8, 0.5), ("high", 5500, 6)],
    "jazz.sizzle": [("hp", 220), ("bell", 550, -9, 0.5), ("high", 4500, 5)],
    "rusty.china": [("hp", 260), ("bell", 900, -8, 0.6), ("high", 4500, 9)],
    "rusty.ride": [("hp", 180), ("bell", 580, -9, 0.7), ("high", 9000, 2)],
    "unruly.ride": [("bell", 355, -7, 1.0), ("bell", 2000, 4, 0.6)],
    "jazz.ride": [("hp", 220), ("bell", 450, -6, 0.6), ("high", 5000, 2)],
    "jazz.flatride": [("hp", 220), ("bell", 330, -6, 0.8), ("bell", 2000, 5, 0.6)],
    "rusty.ride.bell": [("bell", 500, -10, 0.8), ("bell", 1400, 7, 1.0)],
    "unruly.ride.bell": [("bell", 370, -12, 0.9)],
    "jazz.bell": [("hp", 260, 3), ("bell", 400, -9, 0.8), ("bell", 1400, 6, 1.0)],
    "unruly.snare.brush": [("high", 2000, 4)],
    "unruly.snare.brushrim": [("bell", 85, 5, 1.0), ("high", 2500, 4)],
    "unruly.snare.brushdig": [("hp", 70)],
    "slim.brush": [("bell", 85, 8, 1.0), ("bell", 500, -4, 0.7), ("high", 2000, 2)],
    "rusty.snare.brush": [("hp", 70), ("bell", 600, 3, 0.6), ("high", 3000, 3)],
    "rusty.hat.brush": [("hp", 260, 3), ("bell", 450, -7, 0.7)],
    "unruly.hat.brush": [("bell", 370, -6, 0.9)],
    "unruly.hat.openbrush": [("hp", 300, 3), ("bell", 700, -10, 0.8), ("high", 2500, 4)],
    "rusty.crash.brush": [("hp", 260), ("bell", 700, -10, 0.8), ("bell", 3000, 4, 0.8)],
    "unruly.crash.brush": [("hp", 260), ("bell", 700, -6, 0.8), ("bell", 2800, 2, 0.8)],
    "rusty.ride.brush": [("bell", 700, -7, 0.8)],
    "jazz.tambourine": [("bell", 2700, -14, 0.8), ("high", 5000, 4)],
}

# --- what all kits have in common ------------------------------------------------------------------

_HATS = "group=42"
DRUMS = {
    "kick":      dict(note=36, bus="kick", level=-16, curve=0.60, length=1.0, ringing=2, damp=0.10, lean=0.0),
    "snare":     dict(note=38, bus="snare", level=-17.5, curve=1.15, length=1.0, ringing=3, damp=0.10, lean=-0.4),
    "rimshot":   dict(note=40, bus="snare", level=-17.5, curve=0.90, length=1.0, ringing=3, damp=0.10, lean=-0.4),
    "sidestick": dict(note=37, bus="snare", level=-22, curve=0.80, length=0.5, ringing=3, damp=0.08, lean=-0.4),
    "hat":       dict(note=42, bus="hat", level=-40.5, curve=1.40, length=0.5, ringing=3, damp=0.05, lean=-3.0, choke=_HATS),
    "pedal":     dict(note=44, bus="hat", level=-43, curve=1.00, length=0.4, ringing=2, damp=0.05, lean=-3.0, choke=_HATS),
    "open":      dict(note=46, bus="hat", level=-27, curve=1.50, length=3.0, ringing=3, damp=0.06, lean=-3.0, choke="group=46 off_by=42"),
    "tom1":      dict(note=48, bus="tom", level=-18, curve=1.10, length=1.6, ringing=2, damp=0.12, lean=-2.5),
    "tom2":      dict(note=47, bus="tom", level=-18, curve=1.10, length=1.8, ringing=2, damp=0.12, lean=1.0),
    "tom3":      dict(note=45, bus="tom", level=-18, curve=1.10, length=2.0, ringing=2, damp=0.12, lean=3.0),
    "floor":     dict(note=43, bus="tom", level=-18, curve=1.10, length=2.4, ringing=2, damp=0.12, lean=4.0),
    "crash1":    dict(note=49, bus="cymbal", level=-26, curve=1.80, length=4.5, ringing=4, damp=0.20, lean=-4.0),
    "crash2":    dict(note=57, bus="cymbal", level=-26.5, curve=1.80, length=4.5, ringing=4, damp=0.20, lean=3.5),
    "ride":      dict(note=51, bus="cymbal", level=-35.5, curve=1.25, length=3.5, ringing=6, damp=0.20, lean=4.0),
    "bell":      dict(note=53, bus="cymbal", level=-33, curve=1.40, length=3.5, ringing=5, damp=0.20, lean=4.0),
    "tamb":      dict(note=54, bus="perc", level=-38, curve=1.00, length=0.6, ringing=3, damp=0.08, lean=-2.0, repeats=8),
}

_PLACES = {"kick": (3.5, 2.0, 0.35), "snare": (3.25, 1.7, 0.75), "hat": (2.95, 1.7, 0.95), "tom": (3.6, 1.9, 0.85),
           "cymbal": (3.5, 1.9, 1.45), "perc": (2.9, 1.6, 0.95)}
_MICROPHONES = ((2.4, 4.9, 1.7), (4.6, 5.0, 1.7))


def _room(walls, seconds, size=(7.1, 6.3, 3.3), **more):
    return dict(size=size, walls=walls, seconds=seconds, places=_PLACES, microphones=_MICROPHONES, **more)


def _drum(source, mics, **more):
    return {"from": source, "mics": mics, **more}


# Overheads carry the air of a drum, not its weight: that one comes late, and out of phase.
def _over(gain, hp=220, width=0.8, **more):
    return dict(gain=gain, eq=[("hp", hp)] + more.pop("eq", []), width=width, **more)


def _snare_mics(bottom=-7, over=-8, **more):
    return {"top": dict(), "btm": dict(gain=bottom, eq=[("hp", 250)]), "oh": _over(over, **more)}


def _wide_mics(over=-8, bottom=None, hp=220, width=0.8):
    mics = {"top": dict(), "ohl+ohr": _over(over, hp, width)}
    if bottom is not None:
        mics["btm"] = dict(gain=bottom, eq=[("hp", 250)])
    return mics


_TAMBOURINE = _drum("jazz.tambourine", {"close": dict()}, room=-12)


def _rusty_mics(over=-9, hp=150, pan=0.0):
    return {"cl": dict(pan=pan), "oh": _over(over, hp)}


def _cymbal_mics(side, close=-9):
    return {"oh": dict(), "cl": dict(gain=close, pan=0.4 * side)}


def _jazz_mics(close, over=-3, mid=-9, hp=150):
    return {close: dict(), "oh": _over(over, hp, 0.9, swap=True), "mid": dict(gain=mid, swap=True, eq=[("hp", 120)])}


_JAZZ_ROOM = {"room": dict(swap=True), "mid": dict(gain=-3, swap=True)}
_DUSTY = [("hp", 45), ("lp", 11000, 1)]
_DUSTY_HAT = [("hp", 420, 3), ("lp", 12000, 1)]

# --- the kits --------------------------------------------------------------------------------------

KITS = {
    # Big, clean and even: a maple snare, a punchy kick, open toms, bright cymbals.
    "Studio": dict(title="Studio Maple", room=_room("wood", 0.65, eq=[("hp", 90)]), drums={
        "kick": _drum("unruly.kick", {"in": dict(), "out": dict(gain=-3), "oh": _over(-20, 300)}, tune=-1.5, room=-14, eq=[("hp", 30), ("bell", 420, -8, 0.6), ("bell", 4500, 5, 0.7)],
                      shape=(1, 4), comp=dict(below_peak=12, ratio=2.5, attack=0.012, release=0.10)),
        "snare": _drum("maple", _snare_mics(), tune=-3, room=-10, eq=[("hp", 65), ("bell", 220, 3, 1.0), ("bell", 400, -4, 1.0)], shape=(0, 5)),
        "rimshot": _drum("maple", _snare_mics(), layers=[8, 9, 10, 11], tune=-3, room=-9, eq=[("hp", 80), ("bell", 220, 3, 1.0), ("bell", 950, 5, 1.4), ("high", 4000, 4)], shape=(3, 7)),
        "sidestick": _drum("maple.sidestick", _snare_mics(-12, -8), room=-12, eq=[("hp", 70)]),
        "hat": _drum("rusty.hat.tight", _rusty_mics(-4, 300, -0.3), room=-16, eq=[("high", 9000, 1)]),
        "pedal": _drum("rusty.hat.foot", _rusty_mics(-4, 300, -0.3), room=-16),
        "open": _drum("rusty.hat.open", _rusty_mics(-3, 300, -0.3), room=-16, eq=[("bell", 740, -6, 0.8)]),
        "tom1": _drum("rusty.tom14", _rusty_mics(), tune=5, room=-11, eq=[("hp", 60), ("bell", 380, -8, 0.8)], shape=(-1, 9), comp=dict(below_peak=18, ratio=3, attack=0.015, release=0.25)),
        "tom2": _drum("rusty.tom14", _rusty_mics(), tune=1.5, room=-11, eq=[("hp", 50), ("bell", 340, -9, 0.8), ("high", 2500, -3)], shape=(-1, 9), comp=dict(below_peak=18, ratio=3, attack=0.015, release=0.25)),
        "tom3": _drum("rusty.tom15", _rusty_mics(), tune=-0.5, room=-11, eq=[("hp", 45), ("bell", 330, -7, 0.8), ("bell", 1500, -4, 0.6)], shape=(-1, 8), comp=dict(below_peak=18, ratio=3, attack=0.015, release=0.25)),
        "floor": _drum("rusty.tom22", _rusty_mics(), tune=5, room=-11, eq=[("hp", 36)], shape=(-1, 8), comp=dict(below_peak=18, ratio=3, attack=0.015, release=0.25)),
        "crash1": _drum("rusty.crash", _cymbal_mics(-1)),
        "crash2": _drum("unruly.crash", _cymbal_mics(1)),
        "ride": _drum("rusty.ride", _rusty_mics(-2, 250, 0.3)),
        "bell": _drum("rusty.ride.bell", _rusty_mics(-2, 250, 0.3)),
        "tamb": _TAMBOURINE,
    }),
    # Tea towels on the heads and a dead little room: old soul and funk.
    "Vintage": dict(title="Dry Vintage", room=_room("dry", 0.30, size=(5.2, 4.8, 2.6), eq=[("hp", 120), ("high", 6000, -3)]), drums={
        "kick": _drum("unruly.kick", {"out": dict(), "in": dict(gain=-4), "oh": _over(-18, 300)}, tune=-2.5, level=-15, room=-15, length=0.7, eq=[("hp", 35), ("bell", 300, -3, 0.8), ("lp", 9000, 1)], drive=3),
        "snare": _drum("maple.muted", _snare_mics(-9, -9), tune=-2, room=-12, length=0.6, eq=[("hp", 70), ("bell", 200, 3, 1.0), ("bell", 340, -5, 1.0)], shape=(0, 2), drive=3),
        "rimshot": _drum("unruly.rimshot", _wide_mics(-10, -10), room=-12, length=0.6, eq=[("hp", 90)], shape=(0, -2), drive=2),
        "sidestick": _drum("maple.sidestick", _snare_mics(-12, -9), tune=-1, room=-13, eq=[("hp", 70), ("high", 8000, -2)]),
        "hat": _drum("unruly.hat.tight", {"cl": dict(pan=-0.3), "ohl+ohr": _over(-5, 300, 0.6)}, room=-18, length=0.4, eq=[("high", 9000, -3)]),
        "pedal": _drum("unruly.hat.foot", {"cl": dict(pan=-0.3), "ohl+ohr": _over(-5, 300, 0.6)}, room=-18, eq=[("high", 9000, -4)]),
        "open": _drum("unruly.hat.open", {"cl": dict(pan=-0.3), "ohl+ohr": _over(-4, 300, 0.7)}, room=-18, length=2.4, eq=[("high", 9000, -2)]),
        "tom1": _drum("unruly.tom13", _wide_mics(-10, None, 150), tune=-4, room=-14, length=1.0, eq=[("hp", 60), ("high", 7000, -2)], shape=(0, 2), drive=2),
        "tom2": _drum("unruly.tom14", _wide_mics(-10, None, 150), tune=-4, room=-14, length=1.1, eq=[("hp", 55), ("high", 7000, -2)], shape=(0, 4), drive=2),
        "tom3": _drum("rusty.tom15", _rusty_mics(-10), room=-14, length=1.2, eq=[("hp", 48), ("high", 7000, -3)], shape=(0, 4), drive=2),
        "floor": _drum("rusty.tom18", _rusty_mics(-10), tune=1.5, room=-14, length=1.2, eq=[("hp", 40), ("high", 7000, -3)], shape=(0, 3), drive=2),
        "crash1": _drum("unruly.crash", _cymbal_mics(-1), length=3.2, eq=[("high", 9000, -2)]),
        "crash2": _drum("jazz.crash", {"oh": dict(swap=True), "mid": dict(gain=-8, swap=True)}, length=3.2),
        "ride": _drum("unruly.ride", _rusty_mics(-3, 250, 0.3), length=2.8, eq=[("high", 9000, -3)]),
        "bell": _drum("unruly.ride.bell", _rusty_mics(-3, 250, 0.3), length=2.8, eq=[("high", 9000, -3)]),
        "tamb": _TAMBOURINE,
    }),
    # Dark, round and unhurried, in a wooden room: country, folk, songwriters.
    "Road": dict(title="Open Road", room=_room("warm", 0.55, eq=[("hp", 80), ("high", 6000, -2)]), drums={
        "kick": _drum("rusty.kick.open", {"kick": dict(), "oh": _over(-18, 300, 0.5)}, room=-13, eq=[("hp", 28), ("bell", 55, 2, 1.0), ("bell", 600, 3, 0.7)], shape=(0, 3)),
        "snare": _drum("birch", _snare_mics(-9, -8), tune=-1, room=-12, length=0.8, curve=1.35, eq=[("hp", 65), ("bell", 400, -2, 0.8)]),
        "rimshot": _drum("rusty.rimshot", _snare_mics(-9, -8), room=-11, length=0.9, eq=[("hp", 80), ("bell", 1200, -3, 0.8)], shape=(0, 4)),
        "sidestick": _drum("birch.sidestick", _snare_mics(-12, -8), room=-12, eq=[("hp", 70), ("bell", 380, -5, 0.9)]),
        "hat": _drum("rusty.hat.closed", _rusty_mics(-4, 300, -0.3), level=-42, room=-17, eq=[("high", 8000, -3)]),
        "pedal": _drum("rusty.hat.foot", _rusty_mics(-4, 300, -0.3), level=-40, room=-17, eq=[("high", 8000, -3)]),
        "open": _drum("rusty.hat.open", _rusty_mics(-3, 300, -0.3), level=-30, room=-17, eq=[("high", 8000, -3)]),
        "tom1": _drum("rusty.tom14", _rusty_mics(-10), tune=3, room=-12, length=1.4, eq=[("hp", 60), ("high", 5000, -2)], shape=(0, 7)),
        "tom2": _drum("rusty.tom14", _rusty_mics(-10), room=-12, length=1.5, eq=[("hp", 50), ("high", 5000, -2)], shape=(0, 6)),
        "tom3": _drum("rusty.tom15", _rusty_mics(-10), tune=-1, room=-12, length=1.5, eq=[("hp", 45), ("high", 5000, -2)], shape=(0, 4)),
        "floor": _drum("rusty.tom18", _rusty_mics(-10), room=-12, length=1.7, eq=[("hp", 36), ("high", 5000, -2)], shape=(0, 4)),
        "crash1": _drum("rusty.crash", _cymbal_mics(-1), length=3.5, eq=[("high", 8000, -3)]),
        "crash2": _drum("rusty.crash.sizzle", _cymbal_mics(1), length=3.5, eq=[("high", 8000, -3)]),
        "ride": _drum("rusty.ride", _rusty_mics(-2, 220, 0.3), length=3.0, eq=[("high", 9000, -2)]),
        "bell": _drum("rusty.ride.bell", _rusty_mics(-2, 220, 0.3), length=3.0, eq=[("high", 9000, -2)]),
        "tamb": _TAMBOURINE,
    }),
    # Heavy drums in a big live hall, compressed until the walls join in: rock, blues-rock, garage.
    "Warehouse": dict(title="Warehouse", room=_room("live", 1.0, size=(11.0, 8.6, 4.8), eq=[("hp", 70)], comp=dict(below_peak=16, ratio=4, attack=0.003, release=0.14)), drums={
        "kick": _drum("rusty.kick", {"kick": dict(), "oh": _over(-16, 300)}, room=-9, eq=[("hp", 28), ("bell", 60, 2, 1.0), ("bell", 350, -4, 0.9), ("bell", 3800, 5, 0.8)], shape=(1, 6), drive=2),
        "snare": _drum("rusty.snare", _snare_mics(-8, -6), room=-7, tune=-3, eq=[("bell", 80, -10, 1.0), ("bell", 200, 7, 1.0), ("bell", 380, -8, 0.9), ("bell", 1500, -3, 0.8), ("high", 5000, 2)], shape=(1, 4), drive=2),
        "rimshot": _drum("rusty.rimshot", _snare_mics(-8, -6), room=-6, tune=-3, eq=[("hp", 80), ("bell", 200, 6, 1.0), ("bell", 380, -6, 1.0), ("high", 5000, 4)], shape=(1, 6), drive=2),
        "sidestick": _drum("rusty.sidestick", _snare_mics(-12, -7), room=-10),
        "hat": _drum("rusty.hat.shank", _rusty_mics(-3, 300, -0.3), room=-14, length=0.7),
        "pedal": _drum("rusty.hat.foot", _rusty_mics(-3, 300, -0.3), room=-14),
        "open": _drum("rusty.hat.open", _rusty_mics(-2, 300, -0.3), room=-14, level=-26, eq=[("bell", 740, -5, 0.8)]),
        "tom1": _drum("rusty.tom14", _rusty_mics(-8), tune=3.5, level=-20, room=-8, eq=[("hp", 55), ("bell", 380, -5, 0.8)], shape=(0, 8), drive=2, comp=dict(below_peak=18, ratio=3, attack=0.015, release=0.25)),
        "tom2": _drum("rusty.tom14", _rusty_mics(-8), level=-19, room=-8, eq=[("hp", 50)], shape=(0, 7), drive=2, comp=dict(below_peak=18, ratio=3, attack=0.015, release=0.25)),
        "tom3": _drum("rusty.tom15", _rusty_mics(-8), tune=-2, level=-19, room=-8, eq=[("hp", 42)], shape=(0, 7), drive=2, comp=dict(below_peak=18, ratio=3, attack=0.015, release=0.25)),
        "floor": _drum("rusty.tom22", _rusty_mics(-8), tune=2.5, level=-19, room=-8, eq=[("hp", 32)], shape=(0, 7), drive=2, comp=dict(below_peak=18, ratio=3, attack=0.015, release=0.25)),
        "crash1": _drum("rusty.crash", _cymbal_mics(-1), tune=-1, level=-26.5),
        "crash2": _drum("rusty.crash.sizzle", _cymbal_mics(1), level=-25.5),
        "ride": _drum("rusty.ride", _rusty_mics(-1, 250, 0.3)),
        "bell": _drum("rusty.ride.bell", _rusty_mics(-1, 250, 0.3)),
        "tamb": _TAMBOURINE,
    }),
    # Small, fast and exact: a metal snare, a hard kick, tight toms and hats: funk, punk, fusion.
    "Precision": dict(title="Precision", room=_room("warm", 0.40, size=(5.6, 5.0, 2.8), eq=[("hp", 110)]), drums={
        "kick": _drum("unruly.kick", {"in": dict(), "out": dict(gain=-5), "oh": _over(-22, 300)}, room=-17, length=0.6, eq=[("hp", 32), ("bell", 48, 3, 1.0), ("bell", 350, -5, 0.9), ("bell", 4200, 7, 0.7)], shape=(3, -2),
                      comp=dict(below_peak=14, ratio=3, attack=0.008, release=0.08)),
        "snare": _drum("metal", _snare_mics(-7, -9), room=-13, length=0.7, eq=[("hp", 90), ("high", 5000, 2)], shape=(2, 0)),
        "rimshot": _drum("metal.rimshot", _snare_mics(-8, -9), room=-12, length=0.8, eq=[("hp", 90), ("bell", 200, 4, 1.0), ("high", 5000, 1)], shape=(1, 3)),
        "sidestick": _drum("metal.sidestick", _snare_mics(-12, -9), level=-25, room=-14, eq=[("hp", 80)]),
        "hat": _drum("unruly.hat.tight", {"cl": dict(pan=-0.3), "ohl+ohr": _over(-5, 300, 0.7)}, tune=1.5, room=-18, length=0.35, shape=(1, -4)),
        "pedal": _drum("unruly.hat.foot", {"cl": dict(pan=-0.3), "ohl+ohr": _over(-5, 300, 0.7)}, tune=1.5, room=-18, length=0.35, shape=(1, -3)),
        "open": _drum("unruly.hat.open", {"cl": dict(pan=-0.3), "ohl+ohr": _over(-4, 300, 0.8)}, tune=1, level=-30, room=-18, length=2.2),
        "tom1": _drum("unruly.tom13", _wide_mics(-9, None, 150), tune=-3, room=-13, length=1.0, eq=[("hp", 70), ("bell", 4000, 3, 0.8)], shape=(2, 2)),
        "tom2": _drum("unruly.tom14", _wide_mics(-9, None, 150), tune=-1, room=-13, length=1.0, eq=[("hp", 60), ("bell", 4000, 3, 0.8)], shape=(2, 5)),
        "tom3": _drum("rusty.tom15", _rusty_mics(), tune=2, room=-13, length=1.1, eq=[("hp", 50), ("bell", 4000, 3, 0.8)], shape=(2, 3)),
        "floor": _drum("rusty.tom18", _rusty_mics(), tune=3, room=-13, length=1.2, eq=[("hp", 42), ("bell", 4000, 3, 0.8)], shape=(2, 3)),
        "crash1": _drum("unruly.crash", _cymbal_mics(-1), tune=1.5, level=-28, length=3.0, eq=[("high", 8000, 2)]),
        "crash2": _drum("rusty.crash", _cymbal_mics(1), tune=2, level=-28.5, length=3.0),
        "ride": _drum("unruly.ride", _rusty_mics(-3, 250, 0.3), level=-36.5, length=3.0),
        "bell": _drum("unruly.ride.bell", _rusty_mics(-3, 250, 0.3), level=-36, length=3.0),
        "tamb": _TAMBOURINE,
    }),
    # A small kit, tuned high and left to ring, heard mostly from above: jazz, blues, latin.
    "Jazz": dict(title="Jazz Club", room=dict(size=(8, 7, 3), walls="warm", seconds=1.2, places=_PLACES, microphones=_MICROPHONES), drums={
        "kick": _drum("jazz.kick", _jazz_mics("kickmic", -12, -14, 60), tune=-2, room=-9, room_mics=_JAZZ_ROOM, eq=[("hp", 32), ("bell", 52, 5, 1.0), ("bell", 370, -5, 0.9)], shape=(1, -3)),
        "snare": _drum("jazz.snare", _jazz_mics("snaremic"), pack=4, room=-9, room_mics=_JAZZ_ROOM, eq=[("bell", 200, 3, 1.0), ("bell", 340, -10, 1.0)]),
        "rimshot": _drum("jazz.rimshot", _jazz_mics("snaremic"), pack=3, level=-19, room=-9, room_mics=_JAZZ_ROOM, eq=[("high", 3500, 4)], shape=(0, -3)),
        "sidestick": _drum("jazz.sidestick", _jazz_mics("snaremic"), pack=4, level=-24, room=-9, room_mics=_JAZZ_ROOM),
        "hat": _drum("jazz.hat", _jazz_mics("snaremic", 0, -8, 250), room=-11, room_mics=_JAZZ_ROOM),
        "pedal": _drum("jazz.hat.foot", _jazz_mics("snaremic", 0, -8, 250), level=-41, room=-11, room_mics=_JAZZ_ROOM),
        "open": _drum("jazz.hat.open", _jazz_mics("snaremic", 0, -8, 250), room=-11, room_mics=_JAZZ_ROOM, shape=(-6, 2)),
        "tom1": _drum("jazz.tom", _jazz_mics("snaremic"), pack=4, tune=-3, level=-20.5, room=-9, room_mics=_JAZZ_ROOM),
        "tom2": _drum("jazz.tom", _jazz_mics("snaremic"), pack=4, tune=-5.5, level=-20.5, room=-9, room_mics=_JAZZ_ROOM),
        "tom3": _drum("jazz.floor", _jazz_mics("kickmic"), pack=4, tune=0.5, level=-20.5, room=-9, room_mics=_JAZZ_ROOM),
        "floor": _drum("jazz.floor", _jazz_mics("kickmic"), pack=4, tune=-3, level=-20, room=-9, room_mics=_JAZZ_ROOM),
        "crash1": _drum("jazz.crash", {"oh": dict(swap=True), "mid": dict(gain=-6, swap=True)}, room=-10, room_mics={"room": dict(swap=True)}),
        "crash2": _drum("jazz.sizzle", {"oh": dict(swap=True), "mid": dict(gain=-6, swap=True)}, room=-10, room_mics={"room": dict(swap=True)}),
        "ride": _drum("jazz.ride", {"oh": dict(swap=True), "mid": dict(gain=-6, swap=True)}, room=-10, room_mics={"room": dict(swap=True)}),
        "bell": _drum("jazz.bell", {"oh": dict(swap=True), "mid": dict(gain=-6, swap=True)}, room=-10, room_mics={"room": dict(swap=True)}),
        "tamb": _TAMBOURINE,
    }),
    # Wire brushes on a deep snare, a round kick: ballads and slow pop.
    "SoftBrush": dict(title="Soft Brushes", room=_room("wood", 0.70, eq=[("hp", 90), ("high", 7000, -2)]), drums={
        "kick": _drum("rusty.kick.open", {"kick": dict(), "oh": _over(-18, 300, 0.5)}, room=-13, eq=[("hp", 30), ("lp", 5000, 1)], shape=(-2, 0), level=-19.5),
        "snare": _drum("unruly.snare.brush", _wide_mics(-7, -9), room=-10, eq=[("bell", 95, -4, 1.0)], level=-18.5, curve=1.8),
        "rimshot": _drum("unruly.snare.brushrim", _wide_mics(-7, -9), room=-10, level=-18, curve=1.4),
        "sidestick": _drum("birch.sidestick", _snare_mics(-12, -8), room=-11, level=-20, eq=[("hp", 70), ("bell", 380, -5, 0.9)]),
        "hat": _drum("unruly.hat.brush", {"cl": dict(pan=-0.3), "ohl+ohr": _over(-4, 300, 0.7)}, room=-15, level=-45, curve=1.7, length=0.45, shape=(0, -12)),
        "pedal": _drum("unruly.hat.foot", {"cl": dict(pan=-0.3), "ohl+ohr": _over(-4, 300, 0.7)}, level=-37, room=-15),
        "open": _drum("unruly.hat.openbrush", {"cl": dict(pan=-0.3), "ohl+ohr": _over(-3, 300, 0.8)}, level=-24.5, room=-15),
        "tom1": _drum("rusty.tom14.brush", _rusty_mics(-8), layers=[1, 2, 4, 5], tune=4, room=-11, eq=[("hp", 60)], shape=(0, 6)),
        "tom2": _drum("rusty.tom14.brush", _rusty_mics(-8), layers=[1, 2, 4, 5], tune=1, room=-11, eq=[("hp", 50)], shape=(0, 6)),
        "tom3": _drum("rusty.tom14.brush", _rusty_mics(-8), layers=[1, 2, 4, 5], tune=-2, room=-11, eq=[("hp", 42)], shape=(0, 5)),
        "floor": _drum("rusty.tom14.brush", _rusty_mics(-8), layers=[1, 2, 4, 5], tune=-6, room=-11, eq=[("hp", 36)], shape=(0, 4)),
        "crash1": _drum("unruly.crash.brush", _cymbal_mics(-1), level=-23.5),
        "crash2": _drum("rusty.crash.brush", _cymbal_mics(1), level=-23.5, eq=[("high", 8000, -4)]),
        "ride": _drum("unruly.ride.brush", _rusty_mics(-2, 250, 0.3), level=-31),
        "bell": _drum("unruly.ride.bell", _rusty_mics(-2, 250, 0.3), layers=[1, 2, 3, 4], level=-30),
        "tamb": _TAMBOURINE,
    }),
    # Brushes that drive: a bright, shallow snare, close and quick: train beats, folk, rockabilly.
    "TrainBrush": dict(title="Train Brushes", room=_room("warm", 0.45, size=(5.8, 5.2, 2.8), eq=[("hp", 100), ("high", 6000, -2)]), drums={
        "kick": _drum("unruly.kick", {"out": dict(), "in": dict(gain=-8), "oh": _over(-18, 300)}, tune=-3, room=-14, eq=[("hp", 32), ("bell", 50, 2, 1.0), ("bell", 550, -8, 0.6), ("lp", 6000, 1)], shape=(-1, 3), level=-14),
        "snare": _drum("slim.brush", _snare_mics(-9, -8), room=-12, length=0.6, eq=[("bell", 190, 3, 1.0), ("high", 6000, -4)], level=-17.4, curve=2.3),
        "rimshot": _drum("unruly.snare.brushdig", _wide_mics(-8, -9), room=-12, length=0.6, eq=[("bell", 90, -6, 1.0)], level=-17.5, curve=1.8),
        "sidestick": _drum("slim.sidestick", _snare_mics(-12, -8), room=-12, eq=[("hp", 70)]),
        "hat": _drum("rusty.hat.brush", _rusty_mics(-4, 300, -0.3), room=-17, level=-36, curve=1.7, length=0.30, shape=(6, -12)),
        "pedal": _drum("rusty.hat.foot", _rusty_mics(-4, 300, -0.3), level=-39.5, room=-16),
        "open": _drum("unruly.hat.openbrush", {"cl": dict(pan=-0.3), "ohl+ohr": _over(-4, 300, 0.7)}, room=-16, length=2.4),
        "tom1": _drum("rusty.tom14.brush", _rusty_mics(-9), layers=[1, 2, 4, 5], tune=5, level=-20, room=-13, length=1.0, eq=[("hp", 65)], shape=(0, 3)),
        "tom2": _drum("rusty.tom14.brush", _rusty_mics(-9), layers=[1, 2, 4, 5], tune=2, level=-19.5, room=-13, length=1.1, eq=[("hp", 55)], shape=(0, 3)),
        "tom3": _drum("rusty.tom14.brush", _rusty_mics(-9), layers=[1, 2, 4, 5], tune=-1, level=-20.5, room=-13, length=1.2, eq=[("hp", 45)], shape=(0, 3)),
        "floor": _drum("rusty.tom14.brush", _rusty_mics(-9), layers=[1, 2, 4, 5], tune=-5, level=-20.5, room=-13, length=1.3, eq=[("hp", 38)], shape=(0, 3)),
        "crash1": _drum("rusty.crash.brush", _cymbal_mics(-1), level=-24.5, length=3.2, eq=[("high", 8000, -3)]),
        "crash2": _drum("unruly.crash.brush", _cymbal_mics(1), level=-24.5, length=3.2),
        "ride": _drum("rusty.ride.brush", _rusty_mics(-2, 250, 0.3), length=3.0, shape=(6, 0)),
        "bell": _drum("rusty.ride.bell", _rusty_mics(-2, 250, 0.3), length=3.0, layers=[1, 2, 3]),
        "tamb": _TAMBOURINE,
    }),
    # A worn kit through old microphones and tape, cut short: hip-hop, lo-fi, neo soul.
    "Dusty": dict(title="Dusty Breaks", room=_room("dry", 0.30, size=(4.6, 4.0, 2.5), eq=[("hp", 150), ("lp", 7000)]), drums={
        "kick": _drum("dusty.kick", {"kick": dict(), "retro": dict(gain=-8)}, tune=-1, room=-16, length=0.6, level=-14, eq=_DUSTY + [("bell", 60, 3, 1.0), ("bell", 190, -4, 1.0)], drive=5),
        "snare": _drum("dusty.snare", {"snare": dict(), "retro": dict(gain=-5), "oh": _over(-8)}, tune=-1, room=-13, length=0.5, eq=_DUSTY + [("high", 3500, 6)], drive=5, curve=1.3),
        "rimshot": _drum("dusty.edge", {"snare": dict(), "retro": dict(gain=-5), "oh": _over(-8)}, tune=-1, level=-18.5, room=-13, length=0.6, eq=_DUSTY + [("high", 3500, 4)], drive=5),
        "sidestick": _drum("dusty.sidestick", {"snare": dict(), "retro": dict(gain=-6)}, tune=-1, room=-13, eq=_DUSTY, drive=3),
        "hat": _drum("dusty.hat", {"oh": dict(width=0.7), "snare": dict(gain=-6)}, tune=-1, level=-30, room=-18, length=0.35, eq=_DUSTY_HAT, shape=(-8, 5), drive=6),
        "pedal": _drum("dusty.hat.foot", {"oh": dict(width=0.7), "snare": dict(gain=-6)}, tune=-1, level=-33, room=-18, eq=_DUSTY_HAT, shape=(-6, 3), drive=6),
        "open": _drum("dusty.hat.open", {"oh": dict(width=0.7), "snare": dict(gain=-6)}, tune=-1, level=-25.5, room=-18, length=1.6, eq=_DUSTY_HAT, drive=3),
        "tom1": _drum("dusty.tom1", {"oh": dict(width=0.6), "retro": dict(gain=-4)}, tune=-4, level=-22.5, room=-14, length=0.8, eq=_DUSTY, drive=4),
        "tom2": _drum("dusty.tom2", {"oh": dict(width=0.6), "retro": dict(gain=-4)}, tune=-4, level=-23, room=-14, length=0.8, eq=_DUSTY, drive=4),
        "tom3": _drum("dusty.tom3", {"oh": dict(width=0.6), "retro": dict(gain=-4)}, tune=-3, level=-23, room=-14, length=0.9, eq=_DUSTY, drive=4),
        "floor": _drum("dusty.tom3", {"oh": dict(width=0.6), "retro": dict(gain=-4)}, tune=-7, level=-22, room=-14, length=1.0, eq=_DUSTY, drive=4),
        "crash1": _drum("jazz.crash", {"oh": dict(swap=True)}, tune=-1, level=-29, length=2.4, eq=[("lp", 9000)], drive=3),
        "crash2": _drum("jazz.sizzle", {"oh": dict(swap=True)}, tune=-1, level=-29.5, length=2.4, eq=[("lp", 9000)], drive=3),
        "ride": _drum("jazz.ride", {"oh": dict(swap=True)}, tune=-1, level=-33.5, length=2.2, eq=[("lp", 10000)], drive=3),
        "bell": _drum("jazz.bell", {"oh": dict(swap=True)}, tune=-1, length=2.2, eq=[("lp", 10000)], drive=3),
        "tamb": _TAMBOURINE,
    }),
    # The drum machine: house, techno, electro-pop. The rimshot is a clap.
    "Club": dict(title="Club Machine", room=_room("dry", 0.25, size=(4.6, 4.0, 2.5), eq=[("hp", 300)]), drums={
        "kick": _drum("synth.kick", {"out": dict()}, length=0.7, eq=[("bell", 240, -3, 0.8)]),
        "snare": _drum("synth.snare", {"out": dict()}, level=-20.5, curve=0.7, room=-16),
        "rimshot": _drum("synth.clap", {"out": dict()}, level=-19.5, room=-14),
        "sidestick": _drum("synth.rim", {"out": dict()}, room=-16),
        "hat": _drum("synth.hat", {"out": dict()}, level=-38, length=0.3),
        "pedal": _drum("synth.foot", {"out": dict()}, length=0.3),
        "open": _drum("synth.open", {"out": dict()}, level=-25, length=0.9),
        "tom1": _drum("synth.tom1", {"out": dict()}, level=-21, room=-18),
        "tom2": _drum("synth.tom2", {"out": dict()}, level=-21, room=-18),
        "tom3": _drum("synth.tom3", {"out": dict()}, level=-21, room=-18),
        "floor": _drum("synth.floor", {"out": dict()}, level=-21, room=-18),
        "crash1": _drum("synth.crash1", {"out": dict()}, length=3.2),
        "crash2": _drum("synth.crash2", {"out": dict()}, length=2.8),
        "ride": _drum("synth.ride", {"out": dict()}, length=1.8),
        "bell": _drum("synth.bell", {"out": dict()}, length=1.6),
        "tamb": _drum("synth.shaker", {"out": dict()}, level=-32),
    }),
}
