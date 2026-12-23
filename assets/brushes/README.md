# Brush Recordings

`brushes.wav` holds the sounds of the built-in brush kit (`core/BrushKit.cpp`): 96 sounds back to
back, 69 seconds, mono, 16 bit, 44.1 kHz. `brushes.inc` lists where each one starts. CMake writes the
samples into the binary, so the plug-in needs no files at run time.

## Source and License

The recordings come from **Swirly Drums** by Karoryfer Samples
(<https://github.com/sfzinstruments/karoryfer.swirly-drums>), released under
[CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/). What is made of them here is CC0 1.0
as well.

## What Is in It

| Sound | Layers x round robins | Used for |
|---|---|---|
| `Tap` | 5 x 4 | Snare, struck with the leading hand |
| `Edge` | 3 x 3 | Snare, soft strokes of the other hand |
| `Slap` | 4 x 3 | Rimshots and accents |
| `Kick` | 4 x 3 | Bass drum |
| `HatFoot`, `HatShut`, `HatHalf` | 3 x 3, 3 x 3, 2 x 2 | Hi-hat |
| `Ride`, `Crash` | 3 x 2, 2 x 2 | Cymbals |
| `TomHigh`, `TomFloor` | 2 x 2 each | Toms, tuned to four pitches |
| `Stir` | 3 | Bristles moving on the head, for sweeps and swirls |

Every sound is brought to the same loudness, so that velocity alone decides how loud a stroke is.
The `Stir` textures have no motion of their own: any swell that was in the recording is divided out
and the ends are joined. The motion comes from the song's clock.

## Building Them Again

```bash
git clone https://github.com/sfzinstruments/karoryfer.swirly-drums
python3 tools/make_brush_samples.py karoryfer.swirly-drums/Samples assets/brushes
```

The script needs numpy. Its tables set the balance of the strokes, the bass drum and the bristles.
