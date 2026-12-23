# GrooveMind

Procedural 4-limb virtual drummer, real-time 3D drum kit, part-based song arranger, 8-stereo-output drum mixer, and multi-velocity round-robin SFZ drum workstation built on **DAF** (`dusk-audio/DAF`) with **zero JUCE** and **dusk-fizz** (`sfizz::static`) SFZ integration shared with **Dusk Studio**.

## Key Features

- **Session Drummer**: Plays a region like one person: a two-bar groove that holds, and fills at the ends of phrases that land on the next downbeat, usually with a crash. Steer it with Complexity and Intensity, 8 kick & snare patterns, a choice of timekeeper (hi-hat, toms, cymbals or snare), Fill Amount and Fill Complexity, Ghost Notes, Dynamics, Humanize, Swing, half-time and double-time feel, percussion, and typed-in kick & snare steps. The same settings always play the same part; Regenerate gives a new take, with the fills locked if you like.
- **Brushes**: One hand stirs swirls on the snare while the other taps, or both roll a train beat. A circle always takes two or four whole beats, so swirls stay with the song at any tempo and through tempo changes. Comes with a sampled brush kit, two brush styles and two brush players. Any style can be played with brushes, and any SFZ brush kit gets swirls even if it has none of its own.
- **Follows another track**: The kick goes along with a bass, a guitar or whatever else you send to the side chain. Choose the track as GrooveMind's side chain and play the song once; from then on the drummer knows the part, shows it, exports it and keeps it in the project. See [Following another track](#following-another-track).
- **A sampled kit for every drummer**: Ten kits: six played with sticks, two with brushes, a worn break kit and a drum machine. Up to 14 velocity layers with four round robins each, a room of its own on a separate bus, and the right one comes up with the drummer or the style. They are one expansion pack that `tools/make_drum_kits.py` builds from CC0 recordings (see [Expansions/README.md](Expansions/README.md#the-sampled-kits)).
- **Real-time procedural composition**: 14 built-in Style Models and 8 Drummer Models compose every bar live, without MIDI loops. Switch Session Drummer off for a free-running drummer that keeps varying from bar to bar.
- **4-Limb biomechanical simulator (`RH / LH / RF / LF`)**: Enforces stroke-rate caps, 3D kit reach travel times, hi-hat pedal exclusivity, and `UserEdit > Fill > Accent > Groove` conflict arbitration so stacked Groove, Accent, and Fill layers stay 100% humanly playable.
- **Advanced feel modeling**: Sound-specific pocket delays, Push/Pull, Swing, power & timing variations, with optional GMD timing statistics calibration.
- **Real-time style- & drummer-matched fill generator**: 1-beat, 2-beat, 1-bar, 2-bar or automatic length, across 7 idiomatic vocabularies.
- **Simple editor**: One page for drummer, complexity, intensity, patterns and fills, with the whole region in view as it will be played. Song, bar editor, mixer, MIDI and a 3D kit you can turn and play sit behind one menu.
- **Part-Based Song Arranger, LiveLoop & MIDI Export**: Unlimited song part flows with transition & repetition fill controls, LiveLoop performance capture/re-roll, and Standard MIDI File (`.mid`) export of a bar, a region, a LiveLoop or the whole arrangement.
- **Limb-Centric Bar Editor**: Fine-tune hits, velocity, micro-timing, and mutes directly per limb inside the plugin.
- **SFZ Drum Sample Player (`dusk-fizz`)**: Full SFZ v1/v2 multi-velocity layers, round robins, choke groups, WAV/FLAC/OGG/AIFF decoding, automatic 8-bus multi-out routing (including Dusk Studio's managed SFZ library & SM Drums keymap auto-detection), dynamic layer anti-machine-gun scaling, drum-type sound accumulation (cymbal wash, shell re-strike damping, kick sub ducking, studio room ambience), plus built-in drums (a 4x-RR drum synth and a small sampled brush kit) that stand in while no kit is installed.
- **8 Stereo Outputs & Built-In Drum Mixer**: Main Mix, Kick, Snare, Hi-Hat, Toms, Overheads, Room, and Aux/Perc buses with per-bus drum-voiced 3-band EQ, drum compressor with GR metering, and tempo-synced stereo delay.
- **MIDI Controller Mapping & MiniPaks (`.gmpak`)**: 128-CC remote control with MIDI Learn + expandable `.gmpak` packs for Styles, Drummers, and SFZ kits.

## Following Another Track

1. Choose the track to follow as the side chain of GrooveMind. In Logic Pro that is the Side Chain menu in the header of the plug-in window. In other hosts, route the track to GrooveMind's input `Follow In`.
2. Play the song once. GrooveMind has to hear the track, because a plug-in cannot read ahead. Dots below the bars show the accents it has found.
3. Done. The kick goes along with these accents, and Complexity decides how many of them it plays. Follow Amount and the switch are on the Details tab.

Play the song again after you have changed the track. If you bounce before GrooveMind has heard it, the drummer goes by what the track has played so far.

## Building

Requires sibling checkouts of `dusk-audio/DAF` (`../DAF`) and optionally `dusk-audio/dusk-fizz` (`../dusk-fizz` or `../DuskStudio/external/dusk-fizz`):

```bash
cmake -S . -B build -GNinja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
ctest --test-dir build --output-on-failure
```

## Documentation

See [docs/GrooveMind_Design.md](docs/GrooveMind_Design.md) for the complete architectural specification and [Expansions/README.md](Expansions/README.md) for the `.gmpak` MiniPak schema.
[docs/PackFormat.md](docs/PackFormat.md) describes how packs bring recorded fills, and
[docs/CONTENT_POLICY.md](docs/CONTENT_POLICY.md) what may go into this repository.
