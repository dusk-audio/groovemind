# GrooveMind Architecture & Design Specification (v2.0)

## 1. Vision & Architectural Shift

GrooveMind is a standalone **DAF** (`dusk-audio/DAF`, zero JUCE) procedural virtual drummer, real-time 3D drum workstation, and multi-output SFZ drum sample player designed both as an independent audio plugin (CLAP, VST3, LV2, JACK, AU) and for seamless future integration as a built-in DAF instrument unit inside **Dusk Studio**.

Unlike loop players or static MIDI-library browsers, GrooveMind composes every bar **in real time** from decoupled **Style Models**, **Drummer Models**, and a **4-Limb Biomechanical Simulator**, layered through a **Feel Engine**, **Part-Based Song Arranger** (with **LiveLoop** and MIDI export), **Limb-Centric Bar Editor**, **dusk-fizz SFZ Drum Sampler**, and an **8-Stereo-Output Drum Mixer**.

---

## 2. End-to-End Signal & Event Pipeline

```
┌────────────────────────────────────────────────────────────────────────────┐
│                        Real-Time Composition Layer                         │
│                                                                            │
│  StyleModel (12 built-in + .gmpak) ──┐                                     │
│  DrummerModel (6 built-in + .gmpak) ─┼─▶ GrooveComposer (Groove + Accent   │
│  SongArranger + LiveLoop + Follow ───┘    + real-time Fill layers)         │
│                                                │                           │
│                                                ▼                           │
│                                   LimbSimulator (RH, LH, RF, LF)           │
│                            [playability, reach time, stroke-rate caps,     │
│                             hi-hat exclusivity, priority arbitration]      │
│                                                │                           │
│                                                ▼                           │
│                                          FeelEngine                        │
│                         [sound-specific pocket delays, push/pull, swing,   │
│                          power & timing variation, GMD stats reference]    │
│                                                │                           │
│                                                ▼                           │
│                                    Limb Bar Editor Overlay                 │
│                           (UserEdit layer overrides procedural hits)       │
└──────────────────────────┬─────────────────────────────────┬───────────────┘
                           │                                 │
                           ▼                                 ▼
              ┌─────────────────────────┐       ┌────────────────────────────┐
              │  MIDI Output (Ch. 10)   │       │  SfzDrumSampler            │
              │  + SMF (.mid) Export    │       │  • DynamicLayerEngine      │
              └─────────────────────────┘       │    (anti-machine-gun)      │
                                                │  • dusk-fizz (sfizz::static│
                                                │    multi-out SFZ + RR)     │
                                                │  • Fallback 4x-RR Synth Kit│
                                                │  • DrumAccumulationEngine  │
                                                │    (cymbal wash, shell     │
                                                │     re-strike, kick duck,  │
                                                │     hat choke, room bleed) │
                                                └─────────────┬──────────────┘
                                                              │ 8 Stereo Buses
                                                              ▼
                                                ┌────────────────────────────┐
                                                │  DrumMixer (8 Stereo Outs) │
                                                │  • 0: Main Mix             │
                                                │  • 1: Kick                 │
                                                │  • 2: Snare                │
                                                │  • 3: Hi-Hat               │
                                                │  • 4: Toms                 │
                                                │  • 5: Overheads            │
                                                │  • 6: Room                 │
                                                │  • 7: Aux / Perc           │
                                                │  Each: 3-Band Drum EQ,     │
                                                │  Compressor + GR, Delay    │
                                                │  Send, Pan/Gain/Mute/Solo  │
                                                └────────────────────────────┘
```

---

## 3. Core Subsystems

### 3.1 Procedural Style & Drummer Modeling (Zero Static Loops)
- **StyleModel (`core/StyleModel.{hpp,cpp}`)**: 12 built-in procedural style grammars (`Rock`, `Pop`, `Funk`, `Soul`, `Jazz`, `Blues`, `Hip-Hop`, `R&B`, `Electronic`, `Latin`, `Country`, `Punk`) plus JSON-loadable `.gmpak` styles. Each style defines:
  - Subdivision grammar (`16th` or `12th` triplet grid), meter weight curves, backbeat placement, kick syncopation affinities, ostinato voice preferences (closed hat, open-hat lift, ride bow/bell, cross-stick), ghost-note pocket zones, accent anchor beats, and fill phrasing grammar.
- **DrummerModel (`core/DrummerModel.{hpp,cpp}`)**: 6 built-in virtual drummers (`Alex`, `Jordan`, `Sam`, `Riley`, `Casey`, `Morgan`) plus JSON-loadable `.gmpak` drummers. Each drummer defines:
  - Handedness (right/left lead), maximum single-hand & alternating stroke rates, 3D kit reach speed, sound-specific pocket offsets (kick/snare/hi-hat/tom/cymbal/perc in milliseconds), push/pull bias, power & timing variation scales, ghost-note tendency, fill vocabulary (linear, tom cascade, snare roll, syncopated kick-hand), and accent bias.
- **GrooveComposer (`core/GrooveComposer.{hpp,cpp}`)**: Synthesizes a deterministic-per-bar-index, ever-evolving `ComposedBar` (fixed capacity, zero allocations) combining three independent procedural layers:
  1. **`Groove`** — foundational ostinato, kick/snare backbone, ghost notes, and section orchestration (Intro/Verse/Pre-Chorus/Chorus/Bridge/Breakdown/Outro).
  2. **`Accent`** — musical crashes, open-hat lifts, rimshots, ride bell punches, and Follow Mode audio-driven emphasis.
  3. **`Fill`** — real-time procedural fills (1 beat, 2 beats, 1 bar, or 2 bars) matched to the active Style + Drummer + intensity + transition context.

### 3.2 In-Depth 4-Limb Biomechanical Simulation (`core/LimbSimulator.{hpp,cpp}`)
Every candidate hit is assigned to one of four limbs: `RightHand (RH)`, `LeftHand (LH)`, `RightFoot (RF)`, `LeftFoot (LF)`.
- **Strict Playability Guarantee**:
  - No limb can strike two distinct pieces simultaneously (except realistic multi-piece sweeps only when intentionally flammed).
  - Minimum re-strike interval per limb (enforcing drummer stroke-rate limits).
  - **3D Kit Reach Travel Time**: Each `DrumPiece` has physical 3D kit coordinates `(x, y, z)` in meters. Moving a limb from piece A to piece B requires `t_travel = dist(A, B) / reachSpeed` seconds; if an incoming event violates travel time or re-strike limits, the simulator first tries reassigning to the opposite free hand (preserving natural alternating sticking!), and if no limb is biomechanically available, resolves conflicts by strict layer priority:
    $$\text{UserEdit} > \text{Fill} > \text{Accent} > \text{Groove}$$
  - **Hi-Hat Pedal Physics**: `LeftFoot` controls hi-hat openness; `HiHatPedal` and `HiHatOpen` cannot conflict simultaneously on the same instant, and closed-hat transitions resolve cleanly.
- **Safe Layering**: Because Groove, Accent, and Fill layers are merged *through* the limb simulator, users can stack maximum groove density, accents, and fills simultaneously without ever producing 3-handed hits, impossible warp-speed tom leaps, or unnatural machine overlap.

### 3.3 Advanced Feel Modeling (`core/FeelEngine.{hpp,cpp}`)
- **Sound-Specific Pocket Delays**: Distinct signed millisecond offsets per drum family (e.g., laid-back snare pocket `+4..+10 ms`, forward hi-hat `-3..0 ms`, tight kick `0..-2 ms`), calibrated by drummer profile + user Feel controls + optional Groove MIDI Dataset calibration (`Resources/timing_stats.json` & `Resources/humanizer.json` retained as feel reference data).
- **Push / Pull**: Continuous global timing lean (`-1.0` laid-back behind the beat to `+1.0` pushing ahead of the beat) weighted idiomatically per drum voice.
- **Power & Timing Variations**: Per-hit bounded micro-timing jitter and power/velocity contour curves shaped by metric hierarchy (downbeat, backbeat, offbeat, ghost note), hand alternation (`RH`/`LH` subtle power balance), and energy/loudness parameters.
- **Swing**: Idiomatic 8th- and 16th-note swing delay with coupled offbeat velocity shaping.

### 3.4 Part-Based Song Arranger, LiveLoop & MIDI Export (`core/SongArranger.{hpp,cpp}`, `core/MidiFileWriter.hpp`)
- **Song Parts**: Ordered timeline of up to 32 song parts (`Intro`, `Verse`, `Pre-Chorus`, `Chorus`, `Bridge`, `Breakdown`, `Outro`), each with bar count (`1..32`), per-part energy/complexity/loudness overrides, **Transition Fill** controls (enable, length, intensity into the next part), and **Repetition Fill** controls (automatic fill every N bars within long sections, e.g., every 4 or 8 bars).
- **LiveLoop Technology**:
  - One-click **LiveLoop** freezes the currently composed performance loop (`1`, `2`, or `4` bars — including all limb assignments, feel offsets, and any bar-editor tweaks) into a pre-allocated RT-safe loop buffer.
  - While LiveLoop is active, the user can audition style/mixer/kit changes or fine-tune hits in the Limb Editor while keeping the exact captured performance locked, or trigger **Re-Roll / Capture** to lock in a fresh procedural take.
- **Standard MIDI File Export (`.mid`)**: Exports Format-0 SMF (480 PPQ, GM/kit drum channel 10, tempo meta event) for the active bar, active LiveLoop, or the complete Song Arrangement via DAF's native file browser (`openFileBrowser`) with a fallback modal save dialog.

### 3.5 Limb-Centric Bar Editor
- Displays the active bar across four horizontal limb lanes (`RH`, `LH`, `RF`, `LF`) on a 16th-note (or 12th-note triplet) grid, color-coded by source layer (`Groove`, `Accent`, `Fill`, `UserEdit`).
- Users can click to add/remove hits, change the target drum piece on that limb, drag velocity up/down, nudge micro-timing left/right, or mute individual events directly inside GrooveMind without exporting MIDI to the DAW.
- Edits flow from UI to DSP via a lock-free SPSC command queue (`UserEdit` overrides) and pass back through `LimbSimulator` playability checks.

### 3.6 Extensive MIDI Controller Mapping (`core/MidiControllerMap.{hpp,cpp}`)
- 128-CC lock-free routing table mapping incoming MIDI CCs (0–127) to Style, Drummer, Section, Complexity, Loudness, Energy, Groove/Feel, Push/Pull, Swing, Fill Mode/Intensity/Length/Trigger, LiveLoop Toggle, Arranger Enable, Kit Piece Enables, and Mixer Bus Gains/Mute/Delay Send.
- Built-in **MIDI Learn** (click Learn on any target, move hardware knob/fader) and live incoming **MIDI Note Audition / Trigger** (incoming notes on MIDI input trigger the SFZ drum sampler directly through the dynamic layer and accumulation engines!).

### 3.7 SFZ Drum Sample Player & Dusk Studio Compatibility (`core/SfzDrumSampler.{hpp,cpp}`, `core/DuskSfzLibrary.hpp`)
GrooveMind's SFZ architecture is built to align directly with **Dusk Studio** (`github.com/dusk-audio/dusk-studio`):
1. **Shared Engine (`dusk-fizz` / `sfizz::static`)**:
   - Uses Dusk Audio's maintained `sfizz` hard fork (`dusk-fizz`, BSD-2-Clause), auto-discovered at `../dusk-fizz` or `../DuskStudio/external/dusk-fizz` (or `-DDUSK_FIZZ_PATH=...`).
   - Built library-only (`SFIZZ_SHARED=OFF`, `SFIZZ_USE_SNDFILE=OFF`, bundled `st_audiofile` supporting WAV, FLAC, OGG, AIFF, WavPack, disk streaming + preloading).
   - When GrooveMind is later embedded inside Dusk Studio (`duskstudio_add_daf_builtin_library`), CMake detects the already-existing `sfizz::static` target and shares it with zero duplication or symbol conflicts.
   - Supports full SFZ v1/v2 drum opcodes: `seq_length`/`seq_position`, `lorand`/`hirand`, `lovel`/`hivel`, `xfin_*`/`xfout_*`, `group`/`off_by`/`off_mode`, `<curve>`, `*_oncc`/`*_curvecc`, `#include`, `#define`, `output=0..7`.
2. **Dusk Studio Managed SFZ Library Discovery (`core/DuskSfzLibrary.hpp`)**:
   - Automatically reads Dusk Studio's `sfz-library-locations.json`, scans `packs/*/.dusk-pack.json` receipts and `defaultLibraryRoots()`, classifies drum/percussion kits using Dusk Studio's `SfzInstrumentCategory` rules, and filters internal helper sub-mappings so installed Dusk Studio drum kits (such as **SM Drums**) appear ready-to-load in GrooveMind's Kit Browser.
3. **Automatic Multi-Output Routing & Keymap Detection**:
   - Native multi-out SFZ kits declaring `output=0..7` load verbatim via `sfizz_load_file()`.
   - Single-output drum SFZ kits (e.g., `SM_Drums_kit.sfz`) are preprocessed off-thread to inject `output=<bus>` per `<group>`/`<region>` according to each piece's drum family (`Kick -> 1`, `Snare -> 2`, `Hi-Hat -> 3`, `Toms -> 4`, `Overheads/Cymbals -> 5`, `Aux/Perc -> 7`) and loaded via `sfizz_load_string(synth, originalPath, routedText)` so relative `sample=` paths remain intact.
   - Auto-detects **GM Standard** vs **SM Drums** keymaps (and allows manual override) so GrooveMind's drummer hits every articulation accurately.
4. **Glitch-Free Background Loading & Built-In Fallback Kit**:
   - New `sfizz_synth_t*` instances are constructed and loaded entirely on a background worker thread, then swapped atomically into the RT audio thread without blocking or stalling playback.
   - When no SFZ file is loaded (or if built without `dusk-fizz`), GrooveMind renders a **built-in multi-velocity, 4x round-robin acoustic drum synth kit** (pre-rendered wave tables + modal/noise physical drum layers, zero runtime heap allocation) so the plugin plays high-quality audio out of the box on all 8 stereo buses.
5. **Dynamic Layer Selection & Scaling (Anti-Machine-Gun)**:
   - Tracks per-piece inter-onset intervals, consecutive identical velocity-bin strikes, and `RH`/`LH` hand alternation.
   - On repeated strikes in the same velocity zone, nudges trigger velocity across neighboring SFZ velocity layers (`sfizz_send_hd_note_on`) while applying inverse compensating gain scaling and subtle hand timbre modulation so loudness remains exact while repetitive "machine-gun" artifacts disappear.
6. **Drum-Type-Aware Sound Accumulation**:
   - **Cymbals (Overheads & Open Hat)**: Resonant metallic wash accumulation network with energy-tracked shimmer buildup and transient-to-wash blending.
   - **Membrane Shells (Snare & Toms)**: Re-strike drumhead damping (momentary body dip when striking an already-ringing shell) + subtle snare-wire sympathy.
   - **Kick**: Sub-bass (<120 Hz) membrane re-strike ducking on rapid double kicks so low end stays punchy instead of booming.
   - **Hi-Hat Choke & Room Bleed**: Smooth open-hat damping on closed/pedal hat hits plus realistic stereo room & overhead bleed synthesis when the SFZ kit lacks dedicated room mics.

### 3.8 Built-In 8-Stereo-Output Drum Mixer (`core/DrumMixer.{hpp,cpp}`)
- **Bus Layout (`DAF_PLUGIN_NUM_OUTPUTS 16`)**:
  | Bus | Channels | Port Group Name | Default Sources |
  |-----|----------|-----------------|-----------------|
  | 0 | 1–2 | `Main Mix` | Sum of enabled buses + Stereo Delay return |
  | 1 | 3–4 | `Kick` | Kick close mic |
  | 2 | 5–6 | `Snare` | Snare, Rimshot, Sidestick |
  | 3 | 7–8 | `Hi-Hat` | Closed, Loose, Open, Pedal Hi-Hat |
  | 4 | 9–10 | `Toms` | High, Mid, Low, Floor Toms |
  | 5 | 11–12 | `Overheads` | Crash 1/2, Ride, Ride Bell, China, Splash + OH bleed |
  | 6 | 13–14 | `Room` | Dedicated SFZ room bus (`output=6`) or synthesized stereo drum room |
  | 7 | 15–16 | `Aux / Perc` | Clap, Cowbell, Tambourine, Shaker, Congas, Aux perc |
- **Per-Channel Processing**:
  - **Drum-Specific 3-Band EQ** (biquad Low Shelf / Mid Bell / High Shelf with per-bus voiced corner frequencies: e.g., Kick 65 Hz / 320 Hz / 4.2 kHz; Snare 190 Hz / 900 Hz / 6.5 kHz; Hi-Hat 280 Hz HP-shelf / 2.8 kHz / 10 kHz; Toms 110 Hz / 450 Hz / 5 kHz; Overheads 140 Hz / 3 kHz / 11 kHz).
  - **Drum Compressor** (RMS/peak hybrid envelope detector with drum-tuned attack/release, Threshold, Ratio, automatic/manual Makeup, real-time Gain Reduction dB metering).
  - **Gain (dB), Pan (equal-power), Mute, Solo, Route-to-Main toggle, Delay Send, Stereo Peak Meters**.
- **Shared Tempo-Synced Stereo Feedback Delay**: Pre-allocated delay line (max 2.0 s at current sample rate) supporting `1/16`, `1/8`, `1/8D`, `1/4` subdivisions, Feedback, High/Low damping filters, and Stereo Ping-Pong width.
- **DAF Format Multi-Bus Notes**:
  - **CLAP, VST3, LV2, JACK**: Expose all 8 named stereo output buses natively via DAF `initPortGroup(0..7)` + `groupId` assignment on output pairs `(0,1)..(14,15)`. (Single-bus `DAF_PLUGIN_EXTRA_IO` is intentionally omitted because DAF's VST3 `setBusArrangements` rejects `numOutputs != 1` when `fVariableAudioIO` is enabled.)
  - **Audio Unit (macOS) Caveat**: `dusk-audio/DAF`'s `DafPluginAU.cpp` currently creates one output element (`DAF_AU_OUTPUT_ELEMENT`) with `mChannelsPerFrame = DAF_PLUGIN_NUM_OUTPUTS` (a 16-channel bus rather than 8 separate stereo AU elements). Multi-out stereo AU routing in Logic Pro requires a future multi-bus output-element enhancement in `dusk-audio/DAF`.

### 3.9 Expansions & MiniPaks (`core/ExpansionManager.{hpp,cpp}`)
- Supports modular **`.gmpak`** directories (MiniPaks) placed in user or bundle `Expansions/` folders, each with a `manifest.json` declaring any combination of:
  - `styles[]`: JSON procedural `StyleModel` definitions.
  - `drummers[]`: JSON procedural `DrummerModel` definitions.
  - `kits[]`: `.sfz` drum kits (with optional explicit keymap & bus map overrides).
- Seamlessly unified in the **Paks & Kits** browser alongside Dusk Studio's installed SFZ library kits.

### 3.10 Streamlined Interface with Real-Time 3D Drum Kit (`daf-plugin/Kit3DView.hpp`, `daf-plugin/GrooveMindUI.cpp`)
- **Persistent Header**: Dusk Audio nameplate, Active Kit selector / Browse SFZ button, LiveLoop toggle, Export MIDI button, Transport / Bar / Active Part badge, Tab strip.
- **5 Focused Tabs**:
  1. **Play & 3D Kit**: Interactive orbitable/tiltable real-time 3D perspective drum kit rendered cleanly over OpenGL/ImGui DrawLists with realistic depth sorting, perspective projection, lighting/shading, dynamic stick/beater strike recoil, cymbal wobble physics, hit velocity glow rings, and click-to-audition/select drum pieces — paired with Style, Drummer, Feel/Pocket/Push-Pull/Swing, Fill controls, Complexity×Loudness XY pad, Follow Mode, and 4-limb (`RH/LH/RF/LF`) activity LEDs.
  2. **Arranger**: Part-based song structure timeline, add/remove/reorder parts, per-part bar count & energy/complexity, transition fill & repetition fill controls, LiveLoop bar length/capture/re-roll, and MIDI export (Current Bar / LiveLoop / Full Arrangement).
  3. **Limb Editor**: 4-lane (`RH`, `LH`, `RF`, `LF`) interactive bar grid color-coded by layer (`Groove` / `Accent` / `Fill` / `UserEdit`) with piece selector, velocity editing, micro-timing nudge, mute, and clear edits.
  4. **Mixer & SFZ**: 8-bus stereo mixer console (Gain faders, Pan, Mute/Solo/Main routing, 3-band Drum EQ, Compressor + GR meters, Tempo-synced Stereo Delay) + SFZ kit/voice/round-robin/dynamic-scaling telemetry.
  5. **MIDI Map & Paks**: Interactive 128-CC routing table with MIDI Learn + MiniPak / Dusk Studio SFZ Kit browser.

---

## 4. Real-Time Safety & Verification Guarantees
- `DuskAudio::ScopedFlushDenormals` at the top of `run()`; immediate early return when `frames == 0`.
- **Zero heap allocation, zero locks, zero file I/O** on the audio thread in `run()` (verified by `GrooveMindCoreTest` linking with `-Wl,--wrap=malloc/calloc/realloc` plus global `operator new` instrumentation).
- Every DSP buffer sized in `prepare()` / `sampleRateChanged()`; every state variable cleared in `reset()`.
- All integer/enum/bool parameters snapped at entry via `normalizeParamValue()`.
- Lock-free SPSC queues for UI->DSP commands (Limb Editor edits, Arranger edits, Kit audition hits, MIDI Learn arming) and relaxed atomics for real-time 3D kit recoil, limb activity, mixer peak/GR meters, and voice telemetry.
