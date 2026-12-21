# GrooveMind

Procedural 4-limb virtual drummer, real-time 3D drum kit, part-based song arranger, 8-stereo-output drum mixer, and multi-velocity round-robin SFZ drum workstation built on **DAF** (`dusk-audio/DAF`) with **zero JUCE** and **dusk-fizz** (`sfizz::static`) SFZ integration shared with **Dusk Studio**.

## Key Features

- **Real-time procedural composition**: 12 built-in Style Models and 6 Drummer Models compose every bar live with zero static patterns or MIDI loops.
- **4-Limb biomechanical simulator (`RH / LH / RF / LF`)**: Enforces stroke-rate caps, 3D kit reach travel times, hi-hat pedal exclusivity, and `UserEdit > Fill > Accent > Groove` conflict arbitration so stacked Groove, Accent, and Fill layers stay 100% humanly playable.
- **Advanced feel modeling**: Sound-specific pocket delays, Push/Pull, Swing, power & timing variations, with optional GMD timing statistics calibration.
- **Real-time style- & drummer-matched fill generator**: 1-beat, 2-beat, 1-bar, and 2-bar procedural fills across 7 idiomatic vocabularies.
- **Interactive 3D Drum Kit & 5-Tab DAF UI**: Orbitable 3D kit with live recoil, cymbal wobble physics, and click-to-audition/select.
- **Part-Based Song Arranger, LiveLoop & MIDI Export**: Unlimited song part flows with transition & repetition fill controls, LiveLoop performance capture/re-roll, and Standard MIDI File (`.mid`) export.
- **Limb-Centric Bar Editor**: Fine-tune hits, velocity, micro-timing, and mutes directly per limb inside the plugin.
- **SFZ Drum Sample Player (`dusk-fizz`)**: Full SFZ v1/v2 multi-velocity layers, round robins, choke groups, WAV/FLAC/OGG/AIFF decoding, automatic 8-bus multi-out routing (including Dusk Studio's managed SFZ library & SM Drums keymap auto-detection), dynamic layer anti-machine-gun scaling, drum-type sound accumulation (cymbal wash, shell re-strike damping, kick sub ducking, studio room ambience), plus a built-in 4x-RR acoustic drum synth fallback kit.
- **8 Stereo Outputs & Built-In Drum Mixer**: Main Mix, Kick, Snare, Hi-Hat, Toms, Overheads, Room, and Aux/Perc buses with per-bus drum-voiced 3-band EQ, drum compressor with GR metering, and tempo-synced stereo delay.
- **MIDI Controller Mapping & MiniPaks (`.gmpak`)**: 128-CC remote control with MIDI Learn + expandable `.gmpak` packs for Styles, Drummers, and SFZ kits.

## Building

Requires sibling checkouts of `dusk-audio/DAF` (`../DAF`) and optionally `dusk-audio/dusk-fizz` (`../dusk-fizz` or `../DuskStudio/external/dusk-fizz`):

```bash
cmake -S . -B build -GNinja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
ctest --test-dir build --output-on-failure
```

## Documentation

See [docs/GrooveMind_Design.md](docs/GrooveMind_Design.md) for the complete architectural specification and [Expansions/README.md](Expansions/README.md) for the `.gmpak` MiniPak schema.
