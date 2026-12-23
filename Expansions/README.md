# GrooveMind Expansions & MiniPaks (`.gmpak`)

Drop MiniPak folders into `Expansions/` next to the GrooveMind plugin or in
`~/.local/share/Dusk Audio/GrooveMind/Expansions/` (macOS: `~/Library/Application Support/Dusk Audio/GrooveMind/Expansions/`,
Windows: `%APPDATA%/Dusk Audio/GrooveMind/Expansions/`).

GrooveMind also automatically indexes drum SFZ kits installed in **Dusk Studio's**
managed SFZ library (`sfz-library-locations.json` / `packs/*/.dusk-pack.json`).

## MiniPak Folder Layout

```text
MyStudioGrooves.gmpak/
  manifest.json
  styles/
    afrobeat.json
  drummers/
    kofi.json
  kits/
    vintage_kit.sfz
    samples/
      kick_v1_rr1.wav
      ...
```

## Example `manifest.json`

```json
{
  "id": "com.example.studio-grooves",
  "name": "Studio Grooves MiniPak",
  "version": "1.0.0",
  "author": "Dusk Audio",
  "description": "Adds procedural Afrobeat style, custom drummer model, and multi-RR SFZ drum kit.",
  "styles": ["styles/afrobeat.json"],
  "drummers": ["drummers/kofi.json"],
  "kits": [
    {
      "name": "Vintage Studio Kit",
      "sfz": "kits/vintage_kit.sfz",
      "keymap": "gm"
    }
  ]
}
```

## Session Drummer Traits in Styles and Drummers

A style JSON may contain a `session` object that tells the Session Drummer how the style is
played. Every key is optional; what is missing follows from the rest of the style.

| Key | Range | Meaning |
|---|---|---|
| `kick_weights` | 16 or 12 values, 0..1 | How readily a kick lands on each step, compared with the others (1 = first choice, 0 = last) |
| `sixteenths` | 0..1 | Kicks think in eighths (0) or in sixteenths (1) |
| `busy_hats` | 0..1, above 1 = never | Complexity from which the hi-hat runs in sixteenths |
| `open_hats` | 0..1, above 1 = never | Intensity from which the hi-hat stays open |
| `ghosts` | 0..2 | Scales the Ghost Notes setting |
| `phrase_crash` | 0..1 | Chance that a fill inside a region ends on a crash |
| `fill_toms` | 0..1 | Fills stay on the snare (0) or live on the toms (1) |
| `looseness` | 0..1.5 | How far the timing wanders (0 = on the grid) |
| `half_time_bpm` | BPM | Tempo from which the `Auto` tempo feel drops to half-time |
| `brushes` | true or false | Played with brushes unless the user asks for sticks |
| `swirl` | 0..1 | With brushes, how much the free hand stirs the snare (0 = both hands play) |
| `force` | 0..1.25 | How hard the whole kit is played (1 = the usual) |
| `time_levels` | 3 values, 0..1 | How hard the timekeeping hand plays on the beat, between the beats and on the sixteenths |
| `time_open` | 0..1 | The same between the beats while the hi-hat stays open |
| `time_ride` | 0..1 | The same between the beats on the ride |
| `kit` | id of a sampled kit | The kit the style is played on, whoever plays it (see below) |

```json
"session": {
  "sixteenths": 0.8,
  "busy_hats": 0.6,
  "ghosts": 1.2,
  "phrase_crash": 0.5
}
```

A drummer JSON may set `ride_tendency` (0..1): how soon the player moves from the hi-hat to the ride
as intensity rises. With `"brushes": true` the player picks up brushes whatever the style. `kit` and
`brushKit` name the sampled kits the player brings along for sticks and for brushes.

### Recorded fills

A style plays recorded fills in place of its own when a pack brings some that suit the bar. They lie in
the pack's `fills/` folder:

```json
{ "fills": [ { "beats": 1.5, "bpm": 118, "notes": [0.01, 38, 104, 0.49, 48, 96] } ] }
```

`beats` (up to 4) is the length; a fill always ends on a bar line or on beat 3. `notes` is a flat list of
beat, General MIDI note and velocity. The pack's `manifest.json` says which styles play them, built-in
ones included:

```json
"fills": [ { "pool": "my-fills.json", "styles": ["rock", "pop"] } ]
```

A style JSON can name a pool for itself: `"session": { "recorded_fills": "my-fills.json" }`.
`docs/PackFormat.md` describes how a fill is chosen.

#### Where recorded fills come from

- **GrooveMind Fills** (`Expansions/GrooveMind Fills.gmpak`, in the repository): 901 fills cut from the
  647 fill performances of the Groove MIDI Dataset (CC-BY 4.0 — see `DATASETS.md` and
  `THIRD_PARTY_LICENSES.md`) by `tools/make_gmd_fills.py`. All built-in styles that are played with sticks
  use them: Rock, Pop, Funk, Soul, Jazz, Blues, Hip-Hop, R&B, Latin, Country and Punk. Electronic and the
  brush styles make up their own. Rebuild the pack with `python3 tools/make_gmd_fills.py --fetch`.
- **Your own MIDI**: `python3 tools/make_fills_pack.py --midi <file or folder> --out "<name>.gmpak"
  --name "<name>"` cuts fills out of Standard MIDI Files — your own playing, or regions you exported
  from your own projects — and writes a pack with a style that plays these fills and no others.
  `--from-style <style.json>` takes the groove of another style instead of the built-in Pop one, and
  `--styles rock,pop` gives the fills to those styles instead, on top of the ones they have. The fills
  stay on your machine; see `docs/CONTENT_POLICY.md`.

## The Sampled Kits

GrooveMind's own kits are one MiniPak, **GrooveMind Kits.gmpak** (`com.duskaudio.groovemind.kits`). Every
drummer has one of them; `Drummer's Kit` in the kit chooser picks it. While the pack is not installed the
built-in drums stand in.

| Id | Kit | Sound | Played by |
|---|---|---|---|
| `studio` | Studio Maple | Big, clean and even | Alex |
| `vintage` | Dry Vintage | Tea towels on the heads, a dead room | Jordan |
| `road` | Open Road | Dark and round, in a wooden room | Sam, Dale |
| `warehouse` | Warehouse | Heavy drums in a big live hall | Riley |
| `precision` | Precision | Small, fast and exact | Casey |
| `jazz` | Jazz Club | Tuned high, open, heard from above | Morgan, Robin |
| `softbrushes` | Soft Brushes | Wire brushes on a deep snare | Alex, Jordan, Casey, Morgan and Robin with brushes, and `Brush Ballad` |
| `trainbrushes` | Train Brushes | Bright brushes, close and quick | Sam, Riley and Dale with brushes, and `Brush Train` |
| `dusty` | Dusty Breaks | Worn drums on tape | `Hip-Hop`, whoever plays it |
| `club` | Club Machine | A drum machine | `Electronic`, whoever plays it |

Kick, snare and closed hi-hat have 4 to 14 velocity layers with four round robins each. All kits use General
MIDI notes and send their drums to outputs 1 to 7, with the room on 6.

The pack is about 560 MB and therefore not part of this repository. To build it, put the CC0 libraries
listed in `tools/drumkit/recipes.py` next to each other in a folder and run

```bash
python3 tools/make_drum_kits.py <folder with the libraries> "GrooveMind Kits.gmpak"
```

(Python 3 with numpy, scipy and soundfile). Then move the pack to the `Expansions/` folder above.

## Brush Kits

An SFZ kit counts as a brush kit when its file or its folder has "brush" in the name. The drummer
then plays with brushes unless the user asks for sticks, and drums the kit has no sample for are played on the
nearest one it does have. Sweeps and swirls always come from GrooveMind, at the level of the kit's
own snare, so the kit needs none.

## Loudness of SFZ Kits

GrooveMind plays every SFZ kit so that a backbeat on its snare is equally loud, whatever the kit's own
level (brush kits a little softer). The balance between the drums of a kit stays as its author made it.
