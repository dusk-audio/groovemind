# Pack format

`Expansions/README.md` shows how a pack is laid out and what a style or drummer JSON may say. This page
has the details of recorded fills.

## Recorded fills

A pool is a file in the pack's `fills/` folder:

```json
{ "schema": "groovemind.fills/1",
  "fills": [ { "beats": 1.5, "bpm": 118, "notes": [0.01, 38, 104, 0.49, 48, 96] } ] }
```

`beats` (up to 4) is the length. A fill ends on a bar line or on beat 3, so it starts that much earlier.
`bpm` is the tempo it was played at, `notes` a flat list of beat (from the start of the fill), General
MIDI note and velocity. Entries that make no sense are left out, and so are fills of more than 256 notes
and whatever a style would get beyond 2048 fills. The file has to lie in the pack: a link that leads out of it
is not followed.

There are two ways to say who plays a pool, and neither changes how a style plays otherwise:

- In the pack's `manifest.json`, for built-in styles or any other that is loaded already. The fills join
  those a style has, whichever pack they come from:

  ```json
  "fills": [ { "pool": "rock.json", "styles": ["rock", "pop"] } ]
  ```

- In a style JSON of the pack, for that style: `"session": { "recorded_fills": "my-fills.json" }`

The session player plans every fill the same way: where it is, how long, how busy, how it lands. Then it
looks for a recording that is like it (`core/RecordedFills.cpp`):

- What counts is the length, how busy the fill is among all the style has (strokes per beat, so a kick
  under a snare is one stroke), how far its tempo is from the song's, and whether it is in sixteenths or
  triplets like the bar. The closer a recording is, the more likely it is taken.
- It may also take the last one, two or three beats of a longer fill, if something is hit on that beat.
- A length chosen by hand is kept to a quarter of a beat.
- When no recording comes close, or the player holds brushes, the fill is made up.

The timing of a recording is kept, with one exception: where a style in sixteenths plays swung eighths
(Swing at 30% or more, with the swing grid on eighths), the fill moves to the grid and swings with the rest
of the kit. Its velocities count relative to its loudest note, and Intensity and Dynamics work on them as
they do on any fill.
