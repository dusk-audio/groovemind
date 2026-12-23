# GrooveMind Architecture & Design Specification (v2.0)

## 1. Vision & Architectural Shift

GrooveMind is a standalone **DAF** (`dusk-audio/DAF`, zero JUCE) procedural virtual drummer, real-time 3D drum workstation, and multi-output SFZ drum sample player designed both as an independent audio plugin (CLAP, VST3, LV2, JACK, AU) and for seamless future integration as a built-in DAF instrument unit inside **Dusk Studio**.

Unlike loop players or static MIDI-library browsers, GrooveMind composes every bar **in real time** from decoupled **Style Models**, **Drummer Models**, a region-aware **Session Drummer**, and a **4-Limb Biomechanical Simulator**, layered through a **Feel Engine**, **Part-Based Song Arranger** (with **LiveLoop** and MIDI export), **Limb-Centric Bar Editor**, **dusk-fizz SFZ Drum Sampler**, and an **8-Stereo-Output Drum Mixer**.

---

## 2. End-to-End Signal & Event Pipeline

```
┌────────────────────────────────────────────────────────────────────────────┐
│                        Real-Time Composition Layer                         │
│                                                                            │
│  StyleModel (14 built-in + .gmpak) ──┐                                     │
│  DrummerModel (8 built-in + .gmpak) ─┼─▶ GrooveComposer (Groove + Accent   │
│  SongArranger + LiveLoop + Follow ───┤    + real-time Fill layers)         │
│  SessionDrummer (region plan, seeds) ┘                                     │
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

### 3.1 Procedural Style & Drummer Modeling (No MIDI Loops)
- **StyleModel (`core/StyleModel.{hpp,cpp}`)**: 14 built-in procedural style grammars (`Rock`, `Pop`, `Funk`, `Soul`, `Jazz`, `Blues`, `Hip-Hop`, `R&B`, `Electronic`, `Latin`, `Country`, `Punk`, `Brush Ballad`, `Brush Train`) plus JSON-loadable `.gmpak` styles. Each style defines:
  - Subdivision grammar (`16th` or `12th` triplet grid), meter weight curves, backbeat placement, kick syncopation affinities, ostinato voice preferences (closed hat, open-hat lift, ride bow/bell, cross-stick), ghost-note pocket zones, accent anchor beats, and fill phrasing grammar.
  - **Session traits** (`StyleModel::session`), used only by the Session Drummer: where the style likes its kicks, whether it thinks in eighths or sixteenths, when the hat goes to sixteenths or stays open, how much it ghosts, how often a fill inside a region ends on a crash, how much of a fill is on the toms, how far the timing wanders, when `Auto` tempo feel drops to half-time, whether it is played with brushes and how much they stir, and its **touch**: how hard the kit is played as a whole and the timekeeping hand on the beat, between the beats and on the sixteenths, with separate levels for an open hat and for the ride. A style may also ask for a sampled kit of its own. Expansion styles can set them in a `"session"` object; what they leave out follows from the rest of the style.
- **DrummerModel (`core/DrummerModel.{hpp,cpp}`)**: 8 built-in virtual drummers (`Alex`, `Jordan`, `Sam`, `Riley`, `Casey`, `Morgan`, `Robin`, `Dale`) plus JSON-loadable `.gmpak` drummers. Each drummer defines:
  - Handedness (right/left lead), maximum single-hand & alternating stroke rates, 3D kit reach speed, sound-specific pocket offsets (kick/snare/hi-hat/tom/cymbal/perc in milliseconds), push/pull bias, power & timing variation scales, ghost-note tendency, fill vocabulary (linear, tom cascade, snare roll, syncopated kick-hand), accent bias, how soon the player moves to the ride, whether brushes come along, and which sampled kits the player owns, one for sticks and one for brushes.
- **GrooveComposer (`core/GrooveComposer.{hpp,cpp}`)**: Synthesizes a deterministic-per-bar-index `ComposedBar` (fixed capacity, zero allocations). With Session Drummer on (the default), `SessionDrummer` supplies all three layers from one plan for the region (section 3.11). With it off, the composer runs free and combines three independent, ever-evolving procedural layers:
  1. **`Groove`** — foundational ostinato, kick/snare backbone, ghost notes, and section orchestration (Intro/Verse/Pre-Chorus/Chorus/Bridge/Breakdown/Outro).
  2. **`Accent`** — musical crashes, open-hat lifts, rimshots, and ride bell punches.
  3. **`Fill`** — real-time procedural fills (1 beat, 2 beats, 1 bar, or 2 bars) matched to the active Style + Drummer + intensity + transition context.

### 3.2 In-Depth 4-Limb Biomechanical Simulation (`core/LimbSimulator.{hpp,cpp}`)
Every candidate hit is assigned to one of four limbs: `RightHand (RH)`, `LeftHand (LH)`, `RightFoot (RF)`, `LeftFoot (LF)`.
- **Strict Playability Guarantee**:
  - No limb can strike two distinct pieces simultaneously (except realistic multi-piece sweeps only when intentionally flammed).
  - Minimum re-strike interval per limb (enforcing drummer stroke-rate limits).
  - **3D Kit Reach Travel Time**: Each `DrumPiece` has physical 3D kit coordinates `(x, y, z)` in meters. Moving a limb from piece A to piece B requires `t_travel = dist(A, B) / reachSpeed` seconds; if an incoming event violates travel time or re-strike limits, the simulator first tries reassigning to the opposite free hand (preserving natural alternating sticking!), and if no limb is biomechanically available, resolves conflicts by strict layer priority:
    $$\text{UserEdit} > \text{Fill} > \text{Accent} > \text{Groove}$$
  - **Anchors and Overdubs**: Hits the session player's groove depends on (main snares and the kick under a crash) carry `DrumEvent::anchor` and claim their limb right after `UserEdit`, so no fill or cymbal can cost a backbeat. Percussion carries `DrumEvent::overdub`: a second player performs it, so it takes no limb.
  - **Swirls**: A swirl (`BrushSwirl`) lasts instead of striking, so it does not compete for its hand. Once every hit has its place, `fitSwirls()` lifts the brush for whatever else that hand plays, for as long as it takes to get there and back. Pieces shorter than 0.16 seconds are left out.
  - **Hi-Hat Pedal Physics**: `LeftFoot` controls hi-hat openness; `HiHatPedal` and `HiHatOpen` cannot conflict simultaneously on the same instant, and closed-hat transitions resolve cleanly.
- **Safe Layering**: Because Groove, Accent, and Fill layers are merged *through* the limb simulator, users can stack maximum groove density, accents, and fills simultaneously without ever producing 3-handed hits, impossible warp-speed tom leaps, or unnatural machine overlap.

### 3.3 Advanced Feel Modeling (`core/FeelEngine.{hpp,cpp}`)
- **Sound-Specific Pocket Delays**: Distinct signed millisecond offsets per drum family (e.g., laid-back snare pocket `+4..+10 ms`, forward hi-hat `-3..0 ms`, tight kick `0..-2 ms`), calibrated by drummer profile + user Feel controls + optional Groove MIDI Dataset calibration (`Resources/timing_stats.json` & `Resources/humanizer.json` retained as feel reference data).
- **Push / Pull**: Continuous global timing lean (`-1.0` laid-back behind the beat to `+1.0` pushing ahead of the beat) weighted idiomatically per drum voice.
- **Power & Timing Variations**: Per-hit bounded micro-timing jitter and power/velocity contour curves shaped by metric hierarchy (downbeat, backbeat, offbeat, ghost note), hand alternation (`RH`/`LH` subtle power balance), and energy/loudness parameters.
- **Swing**: Idiomatic 8th- and 16th-note swing delay with coupled offbeat velocity shaping.
- **Session Timing**: With Session Drummer on, Swing runs from straight (0%) to dotted (100%) on the chosen 8th or 16th grid. On the 8th grid, sixteenths in between become triplets from 30% and drop out from 90%. Timing variation (Humanize on the Details tab) becomes a slow drift that hands and feet share, with a little jitter on top, instead of independent jitter per hit. The style scales it: a band breathes, an electronic part stays on the grid. Swirls ignore all of this and stay on the beat. Velocities rise in a straight line with Intensity and are not reshaped by the metric contour, because the session player already gave every hit its weight. Dynamics, and to a smaller degree the drummer's dynamic range, scale the contrast between accents and the hits around them.

### 3.4 Part-Based Song Arranger, LiveLoop & MIDI Export (`core/SongArranger.{hpp,cpp}`, `core/MidiFileWriter.hpp`)
- **Song Parts**: Ordered timeline of up to 32 song parts (`Intro`, `Verse`, `Pre-Chorus`, `Chorus`, `Bridge`, `Breakdown`, `Outro`), each with bar count (`1..32`), per-part energy/complexity/loudness overrides, **Transition Fill** controls (enable, a fixed or automatic length, complexity), and **Repetition Fill** controls (automatic fill every N bars within long sections, e.g., every 4 or 8 bars). With Session Drummer on, each part is one region: Fill Amount places further fills inside it, and the intensity glides towards the next part over the last 1 to 8 beats.
- **LiveLoop Technology**:
  - One-click **LiveLoop** freezes the currently composed performance loop (`1`, `2`, or `4` bars — including all limb assignments, feel offsets, and any bar-editor tweaks) into a pre-allocated RT-safe loop buffer.
  - While LiveLoop is active, the user can audition style/mixer/kit changes or fine-tune hits in the Bar Editor while keeping the exact captured performance locked, or trigger **Re-Roll / Capture** to lock in a fresh procedural take.
- **Standard MIDI File Export (`.mid`)**: Exports Format-0 SMF (480 PPQ, GM/kit drum channel 10, tempo meta event) for the active bar, the current region, the active LiveLoop, or the complete Song Arrangement via DAF's native file browser (`openFileBrowser`) with a fallback modal save dialog.

### 3.5 Limb-Centric Bar Editor
- Displays the active bar across four horizontal limb lanes (`RH`, `LH`, `RF`, `LF`) on a 16th-note (or 12th-note triplet) grid, color-coded by source layer (`Groove`, `Accent`, `Fill`, `UserEdit`).
- Users can click to add/remove hits, change the target drum piece on that limb, drag velocity up/down, nudge micro-timing left/right, or mute individual events directly inside GrooveMind without exporting MIDI to the DAW.
- A swirl runs through the lane of its hand as a wave. Silencing a step lifts the brush off the head for that step.
- Edits flow from UI to DSP via a lock-free SPSC command queue (`UserEdit` overrides) and pass back through `LimbSimulator` playability checks.

### 3.6 Extensive MIDI Controller Mapping (`core/MidiControllerMap.{hpp,cpp}`)
- 128-CC lock-free routing table mapping incoming MIDI CCs (0–127) to Style, Drummer, Section, Complexity, Loudness, Intensity, Pocket, Push/Pull, Swing, Accents, Fill Mode/Complexity/Length/Trigger, the Session Drummer controls (Kick & Snare Pattern, Timekeeper, Timekeeper Pattern, Fill Amount, Ghost Notes, Dynamics, Percussion, Sticks / Brushes, Brush Swirl, Regenerate), LiveLoop Toggle, Arranger Enable, Kit Piece Enables, and Mixer Bus Gains/Mute/Delay Send.
- Built-in **MIDI Learn** (click Learn on any target, move hardware knob/fader) and live incoming **MIDI Note Audition / Trigger** (incoming notes on MIDI input trigger the SFZ drum sampler directly through the dynamic layer and accumulation engines!). Two notes that General MIDI leaves free play brushes: 17 is one sweep, 22 a swirl for as long as it is held.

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
   - New `sfizz_synth_t*` instances are constructed and loaded entirely on a background worker thread, then swapped atomically into the RT audio thread without blocking or stalling playback. The kit before rings out over 80 ms.
   - Which of GrooveMind's own kits plays (section 3.13) is one atomic number that the audio thread sets and the worker follows, so automation of style, drummer or kit needs no lock.
   - `activate()` waits for the kit, so that a host which renders at once gets the right drums from the first beat. When rendering runs far ahead of real time, a block may wait for a kit that is still loading, with a limited budget per bounce; live playback never waits.
   - The worker plays a backbeat on every new kit and sets its gain so that the snare is equally loud in all of them (`measureKit()`), brush kits a little softer.
   - When neither a sampled kit nor an SFZ file is there (or if built without `dusk-fizz`), GrooveMind renders a **built-in multi-velocity, 4x round-robin acoustic drum synth kit** (pre-rendered wave tables + modal/noise physical drum layers, zero runtime heap allocation) so the plugin plays high-quality audio out of the box on all 8 stereo buses.
5. **Dynamic Layer Selection & Scaling (Anti-Machine-Gun)**:
   - Tracks per-piece inter-onset intervals, consecutive identical velocity-bin strikes, and `RH`/`LH` hand alternation.
   - On repeated strikes in the same velocity zone, nudges trigger velocity across neighboring SFZ velocity layers (`sfizz_send_hd_note_on`) while applying inverse compensating gain scaling and subtle hand timbre modulation so loudness remains exact while repetitive "machine-gun" artifacts disappear.
6. **Brush Kits**: A kit whose file or folder has "brush" in its name puts brushes into the drummer's hands. In any kit, notes without a region are played on the nearest drum that has one (`standIns()`); small brush kits often lack a rimshot, a pedal hat or a tom. Sweeps and swirls come from the built-in `BrushKit` (section 3.12), as loud as the kit's own snare asks for; that is measured when the kit loads.
7. **Drum-Type-Aware Sound Accumulation**:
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
  | 2 | 5–6 | `Snare` | Snare, Rimshot, Sidestick, Brush Sweep, Brush Swirl |
  | 3 | 7–8 | `Hi-Hat` | Closed, Loose, Open, Pedal Hi-Hat |
  | 4 | 9–10 | `Toms` | High, Mid, Low, Floor Toms |
  | 5 | 11–12 | `Overheads` | Crash 1/2, Ride, Ride Bell, China, Splash + OH bleed |
  | 6 | 13–14 | `Room` | Dedicated SFZ room bus (`output=6`) or synthesized stereo drum room |
  | 7 | 15–16 | `Aux / Perc` | Clap, Cowbell, Tambourine, Shaker, Congas, Aux perc |
- **Per-Channel Processing**:
  - **Drum-Specific 3-Band EQ** (biquad Low Shelf / Mid Bell / High Shelf with per-bus voiced corner frequencies: e.g., Kick 65 Hz / 320 Hz / 4.2 kHz; Snare 190 Hz / 900 Hz / 6.5 kHz; Hi-Hat 280 Hz HP-shelf / 2.8 kHz / 10 kHz; Toms 110 Hz / 450 Hz / 5 kHz; Overheads 140 Hz / 3 kHz / 11 kHz).
  - **Drum Compressor** (RMS/peak hybrid envelope detector with drum-tuned attack/release, Threshold, Ratio, automatic/manual Makeup, real-time Gain Reduction dB metering).
  - **Gain (dB), Pan (equal-power), Mute, Solo, Route-to-Main toggle, Delay Send, Stereo Peak Meters**. All of it starts flat, because the sampled kits arrive mixed. A soft knee above 0.85 on the main bus catches the loudest downbeats.
- **Shared Tempo-Synced Stereo Feedback Delay**: Pre-allocated delay line (max 2.0 s at current sample rate) supporting `1/16`, `1/8`, `1/8D`, `1/4` subdivisions, Feedback, High/Low damping filters, and Stereo Ping-Pong width.
- **DAF Format Multi-Bus Notes**:
  - **CLAP, VST3, LV2, JACK**: Expose all 8 named stereo output buses natively via DAF `initPortGroup(0..7)` + `groupId` assignment on output pairs `(0,1)..(14,15)`. (Single-bus `DAF_PLUGIN_EXTRA_IO` is intentionally omitted because DAF's VST3 `setBusArrangements` rejects `numOutputs != 1` when `fVariableAudioIO` is enabled.)
  - **Audio Unit (macOS)**: `dusk-audio/DAF`'s `DafPluginAU.cpp` has one output element for all channels, and Logic Pro does not list an instrument that offers only 16 channels at once. The Audio Unit therefore starts in stereo (bus 0, the full mix) and offers the 16 channels as an extra layout (`DafPluginInfo.h`). Separate stereo outputs per drum in Logic Pro need several output elements in `dusk-audio/DAF`.

### 3.9 Expansions & MiniPaks (`core/ExpansionManager.{hpp,cpp}`)
- Supports modular **`.gmpak`** directories (MiniPaks) placed in user or bundle `Expansions/` folders, each with a `manifest.json` declaring any combination of:
  - `styles[]`: JSON procedural `StyleModel` definitions.
  - `drummers[]`: JSON procedural `DrummerModel` definitions.
  - `kits[]`: `.sfz` drum kits (with optional explicit keymap & bus map overrides).
- The pack with the id `com.duskaudio.groovemind.kits` holds GrooveMind's own kits (section 3.13). `stockKits()` finds them by file name, and they are not listed a second time among other packs' kits.
- Seamlessly unified on the **MIDI & Packs** page and in the kit chooser, alongside Dusk Studio's installed SFZ library kits.

### 3.10 Editor (`daf-plugin/GrooveMindUI.cpp`, `daf-plugin/GrooveMindWidgets.hpp`, `daf-plugin/Kit3DView.hpp`)
One page answers the everyday questions: who plays, how busy, how hard, which pattern, how many fills. Everything else is one click away and out of sight until then.
- **Header**: Play and Fill for trying things out while the host is stopped, tempo and position, the kit chooser (`Drummer's Kit`, each sampled kit with a line on its sound, other SFZ kits, an SFZ file from disk) and the **More** menu.
- **Region**: One block per bar with the hits that will be played, fills in amber, the bar numbers of the song, and the playhead. A swirl is a wave with one period per circle. It follows the host's playhead while the transport is stopped, too. Small dots below a bar are the accents of the track the kick goes along with (section 3.14). Next to it Section and Length (or the song part when a song is on) and MIDI export. `DrummerEngine::composeRegion()` supplies the hits; region export writes the same bars.
- **Main**: Style and drummer beside a small moving kit, Regenerate, Complexity and Intensity, then percussion, timekeeper and kick & snare, each with a pattern chooser, and a switch between sticks and brushes. Below the kick & snare pattern it says which bars of another track have been heard. The pattern list previews every choice as dots, composed by `DrummerEngine::previewPattern()` with the current settings. On the right Fill Amount, Lock Fills, Fill Complexity and Swing.
- **Details**: Feel (Ghost Notes, Dynamics, Humanize, Push / Pull, tempo feel), when fills play and how long they are, sticks or brushes and how much they swirl, how the snare and the timekeeper sound, which parts of the kit are in use, and following another track.
- **Manual**: Kick and snare steps over 1, 2 or 4 bars instead of a generated pattern.
- **More** opens the pages for special jobs, each with a way back to the drummer:
  - **Kit & Feel**: The 3D kit to turn, zoom and play by clicking, with recoil, cymbal wobble, a brush going round on the snare and the drummer's hands and feet, plus loudness, accents, Pocket, timing per drum and the switch to free play.
  - **Song**: Add, remove and reorder parts, set bars, complexity, intensity and fills for each, and capture a LiveLoop.
  - **Bar Editor**: One lane per hand and foot to add, move, change or mute hits (section 3.5).
  - **Mixer**: The eight buses with equaliser, compressor and delay.
  - **MIDI & Packs**: Controller assignments with MIDI Learn, installed packs and SFZ kits.
- **Knobs** follow the other Dusk Audio plug-ins: a shaded round cap with a pointer line, a value ring around it, the name above and the value below. Drag or use the wheel (Shift for small steps), double-click for the default, right-click for a menu that also takes a typed number.
- **Drawing**: The design size of 1000 x 620 is also the smallest window; larger ones scale the whole editor. Host windows report device pixels, so fonts are baked at several sizes up to 42 px and text stays sharp and readable on Retina displays. Labels are 16 px or larger at the smallest size.

### 3.11 Session Drummer (`core/SessionDrummer.{hpp,cpp}`)
Plays a whole region the way one drummer would, instead of rolling every bar anew. A region is an arranger part, or a phrase of 4, 8, 16 or 32 bars when the arranger is off.
- **Two Seeds**: Every choice derives from a groove seed and a fill seed, both saved with the project. The same settings always give the same part. **Regenerate** draws new seeds; **Lock Fills** keeps the fill seed. A new take varies the part instead of replacing it: only steps that matter about the same trade places.
- **Kick & Snare**: 8 pattern roles (`Classic`, `Driving`, `Syncopated`, `Pushed`, `Busy`, `Every Beat`, `Half-Time`, `Double-Time`), each a two-bar weight template coloured by the active Style Model. Every role has a row for styles that think in eighths and one for styles that think in sixteenths; style, role and drummer decide the mix. Drummers add their own favourite spots, so two of them play the same style differently. A take fixes one order in which kicks join, and Complexity only sets how many of them play, so a busier groove always contains the simpler one. The last bar of every four varies.
- **Timekeeper**: Hi-hat, toms, cymbals or snare with 10 patterns and a choice of sounds. `Auto` follows the style, the section and the drummer's taste for the ride. The bell and a ridden crash are colours that only styles and high intensities ask for. The `Style` pattern keeps to eighths or runs in sixteenths from a complexity the style sets, without random holes. The left foot keeps time on the hi-hat when the hands play elsewhere.
- **Fill Amount** decides where fills appear, in this order: end of region, every 8 bars, every 4, every 2, odd bars, and short fills into beat 3 above 85%. **Fill Complexity** decides how dense they are and, with Fill Length on `Auto`, how long.
- **Touch**: Intensity sets how hard everything is played, the style how that spreads over the hands: a rock hat is struck nearly as hard between the beats as on them once it is open, a funk hat plays its sixteenths far below the beats, and on the ride the offbeats step back. Backbeats, kicks off the beat, ghost notes and the strokes of a fill have their own places in that range, and Dynamics widens or narrows it.
- **Landings**: A fill ends on a crash, both crashes, the ride, a louder timekeeper hit, or nothing. Into a new region it always crashes; inside one that depends on the style, the drummer and the intensity. When fills follow each other, the next one waits until the hands are back from the cymbal. The composer checks performed times and removes up to four closing fill hits if no hand would reach the landing.
- **Tempo Feel**: Normal, half-time or double-time. `Auto` drops to half-time at 1.25 times the style's top tempo (never below 160 or above 300 BPM) unless the style names its own tempo; hip-hop does at 112 BPM.
- **Manual Pattern**: Kick and snare steps over 1, 2 or 4 bars replace the generated ones; ghost notes, timekeeper and fills play around them.
- **Follow** takes the kick to the accents of another track (section 3.14). **Percussion** adds an overdubbed backbeat, eighth or sixteenth part.
- **Region Plan**: `resolveSessionBar()` works out the fill that leaves a bar, how the previous fill lands in it, and the glide towards the next part. The region in the editor and the region export use the same function, so they match playback, except for what cannot be known ahead: manually triggered fills, and bars of a followed track that have not been heard yet.

### 3.12 Brushes (`core/BrushKit.{hpp,cpp}`, `core/SessionDrummer.cpp`, `assets/brushes`)
A recorded swirl only fits the tempo it was recorded at. Here the recording is just the sound of bristles on a coated head, without any motion of its own, and the motion comes from the song's clock.
- **Who Plays With Brushes**: `Sticks / Brushes` on `Auto` picks up brushes when the style (`Brush Ballad`, `Brush Train`), the drummer (`Robin`, `Dale`) or the kit is about them. `Sticks` and `Brushes` overrule that, so every style can be played with either.
- **Two Ways to Play**:
  - *One hand stirs, the other plays.* The swirl keeps time. The free hand taps 2 and 4 with the foot hat along, adds quiet ghost notes, and the kick only hints at the pulse. The stirring hand leans into some beats (pushes): 1 and the offbeat after 2 at first, then 3 and the other offbeats as Complexity rises. When the timekeeper moves to the hi-hat or the ride, the stirring hand plays the backbeats and goes back to its circle.
  - *Both hands play.* `Brush Train` rolls sixteenths: soft strokes on every step, accents on every offbeat with the foot hat, the kick on the beat. In other styles both hands tap quiet eighths once `Swirl` is at 0%.
- **Swirl** scales how hard the hand stirs, next to Intensity. 50% is what the style asks for.
- **Motion**: One circle takes two beats, the way brush players do it, and four above 180 BPM, where the hand would have to race. Its angle is computed from the song position for every block. It therefore follows tempo changes, jumps and loops, and is in the same place whenever the same bar plays. Coming round, the hiss gets brighter and darker, a little louder and softer, and moves slightly from side to side. A faster hand is louder and brighter.
- **Sweeps** are single strokes across the head with a touch, a press and a lift. Pushes use them, and so does the snare as timekeeper with the sound `Sweeps`.
- **Bristles**: Three stirring textures without any swell of their own. About once a second playback fades over to another place in one of them, separately for the middle and the sides, so that no stretch comes round again and the swirl is wide.
- **The Kit**: Taps, edge strokes and slaps on the snare in up to five layers and four round robins, bass drum, hi-hat, ride, crash and two toms. With the sampled kits installed only its bristles are used, under `Soft Brushes`, `Train Brushes` and any other SFZ kit; without them its drums stand in for the brush kits. The recordings are CC0; `tools/make_brush_samples.py` turns them into `assets/brushes`, and CMake writes those into the binary.
- **MIDI**: Sweeps are note 17 and swirls note 22, as long as they sound, in the live output and in exported files. Instruments that do not know these notes stay silent. When playback starts in the middle of a swirl, its note starts there.
- **Free Play** (Session Drummer off) uses the brush kit as well but does not stir.

### 3.13 Sampled Kits (`core/DrumKits.hpp`, `tools/make_drum_kits.py`, `tools/drumkit`)
Every drummer owns a kit that suits the way they play, recorded from real drums. `Drummer's Kit`, the default, follows the drummer and the style; choosing a kit by name keeps it, and an SFZ file of the user's own overrules both.
- **Ten Kits**: `Studio Maple`, `Dry Vintage`, `Open Road`, `Warehouse`, `Precision` and `Jazz Club` for sticks, `Soft Brushes` and `Train Brushes`, `Dusty Breaks` for hip-hop and `Club Machine` for electronic music. [Expansions/README.md](../Expansions/README.md#the-sampled-kits) lists who plays what.
- **Source**: CC0 multi-microphone libraries by Karoryfer Samples and Versilian Studios. The drum machine is computed (`tools/drumkit/synth.py`).
- **Mixed Offline**: For every hit the builder lines up the close and overhead microphones to the sample, balances them, equalises, compresses and trims the result, and writes one stereo file for the drum's own bus. The same hit in a room becomes a second file on the room bus. That costs two voices per hit instead of up to six, and the mixer still has every drum and the room to itself.
- **Layers and Round Robins**: Three to fourteen layers per drum with three or four round robins each, so no two strokes in a row are the same recording. The velocity a layer belongs to comes from how loud it was played. All files of one drum are then brought to the same loudness, and an SFZ velocity curve sets the level: the volume follows the velocity without steps while the tone changes from layer to layer.
- **Ringing**: Struck again, a drum or a cymbal lets a few earlier strokes ring on and fades older ones, and the open hat is choked by the closed one and the foot.
- **A Pack of Its Own**: About 560 MB of FLAC, installed as an expansion next to the plug-in. While it is missing the built-in drums stand in, and the kit chooser says so.

### 3.14 Following Another Track (`core/TrackFollower.{hpp,cpp}`, `core/OnsetDetector.{hpp,cpp}`)
The kick can play along with a bass, a guitar or any other track that arrives on the side chain. A plug-in has no way to read that track ahead of time, so it listens while the song plays and remembers. After one pass it knows the whole part, and from then on the region in the editor, playback and MIDI export agree on what the kick does.
- **Hearing** (`OnsetDetector`, `TrackListener`): Rising energy in narrow bands, eight to an octave, marks where a note begins and how loud it is. Every onset is filed under its bar of the song, on a grid that sixteenths and triplets both fall on. The result does not depend on the block size, and jumps, cycles and tempo changes are allowed for. While the side chain is silent this costs nothing.
- **Remembering** (`HeardTrack`): Up to 1024 bars, saved with the project. Playing a bar again replaces what was known about it, so an edited track only has to be played once more. A side chain that has gone quiet, because it is muted or no longer connected, erases nothing. Silence counts as a rest only when the music goes on after it, and that includes the end of a cycle. A longer silence before a jump tells nothing: some hosts start over without ever saying that they have stopped. `Forget what was heard` clears everything.
- **Accents** (`FollowedRegion`): A note counts by how loud it is and by how far it stands out from the notes within a beat of it, more so after a pause. It is measured mostly by the loud notes of its own bar, so a soft passage has accents of its own, though they weigh a little less than those of a loud one. Fret noise and the like, far below everything else in the region, is ignored. The grid includes the swing. Bars that go alike share one set of accents, so the groove does not change with every small difference in playing.
- **First Pass**: A bar that has not been heard yet is expected to go the way the music went the last time it got to this point. With nothing to go by, the drummer plays the pattern of the region.
- **The Kick** (`followWithKick()`): Accents come first and the kicks of the pattern second, with none of them right next to an accent. Complexity still decides how many kicks a bar has, and the drummer's taste which of many accents matter. An accent just before a barline takes the kick away from the downbeat, unless the bar before it ends in a fill: then the downbeat keeps it. Where a run of accents is too fast for one foot, the snare may take one of them. Backbeats, hi-hat and fills stay as they are, and a bar without accents keeps the pattern.
- **Grooves that Stand on a Pulse**, such as four on the floor or a train beat, keep all of their kicks. The accents come on top.
- **Amount** goes from the drummer's own pattern (0%) to the full effect (100%). Follow is on by default, so choosing a side chain is all it takes.

### 3.15 Recorded Fills (`core/RecordedFills.{hpp,cpp}`, `tools/fills.py`, `tools/fill_stats.py`, `tools/fill_dump.cpp`)
A style can play fills somebody recorded in place of the ones it makes up. A fill is a length in beats, a tempo, and notes as beat, General MIDI note and velocity (`docs/PackFormat.md`).
- **One plan for both**: `SessionDrummer::planFill` decides where a fill is, how long, how busy and how it lands. `chooseRecordedFill` then draws among the recordings that are like it, weighted by `exp(-distance²)` over length, place among the pool's fills by strokes per beat, tempo (slower is easier than faster) and straight or triplet feel. Too far off in total and the fill is made up. The last one to three beats of a longer fill count as well where something is hit on that beat, since most recordings fill a whole bar.
- **From the Groove MIDI Dataset** (`Expansions/GrooveMind Fills.gmpak`, CC-BY 4.0, 901 fills): `tools/make_gmd_fills.py` cuts the dataset's 647 fill performances with `tools/fills.py` — every window that ends on a bar line or on the middle of the bar (the bar line is tried first, and the first half of the bar where that leaves it alone), at most 4 beats, first note within a quarter of the window, last within a beat of its end — and maps the TD-11's edge hits and tom rim to General MIDI. The manifest gives the 13 pools to the 11 built-in styles played with sticks; families without a style of their own go to the nearest (Afro-Cuban and reggae to Latin, New Orleans to Funk, gospel to Soul and R&B; Blues takes the shuffles out of rock and funk).
- **From your own MIDI**: `tools/make_fills_pack.py --midi <file or folder> --out <pack>` writes a pack with a style that plays these fills only, or with `--styles rock,pop` adds them to styles that are there.
- **Made-up fills, measured against the recorded ones**: `docs/fill_targets.json` holds the figures of the Groove fills (`tools/fill_stats.py --targets`), `tools/fill_dump.cpp` (target `GrooveMindFillDump`, `EXCLUDE_FROM_ALL`) dumps what the built-in styles play, with or without a pack, and `fill_stats.py --compare` prints both side by side.
- **Calibration** (2026-12-23, 1,764 fills), share of notes, recorded / made up: kick 11.4 / 10.3 %, snare 43.8 / 55.9 %, toms 28.0 / 30.4 %, hi-hat 14.2 / 3.4 %. The kick sounds under the beats of runs and rolls in the tom and punk styles only; Soul, Latin, Country and Punk spend less time on the toms; linear figures go round the hi-hat. Half of the hi-hat in the recordings is the foot, which plays on under a made-up fill as part of the groove and is not counted there. Lengths are not a target: the recordings are cut as long as they come, up to a bar (mean 2.72 beats), while the player picks a length for the place (mean 1.73). Nor are grid and velocities, as a dump is taken before feel and at one intensity.

---

## 4. Real-Time Safety & Verification Guarantees
- `DuskAudio::ScopedFlushDenormals` at the top of `run()`; immediate early return when `frames == 0`.
- **Zero heap allocation, zero locks, zero file I/O** on the audio thread in `run()` (verified by `GrooveMindCoreTest` linking with `-Wl,--wrap=malloc/calloc/realloc` plus global `operator new` instrumentation).
- Each audio block continues exactly where the last one ended, and a hit belongs to the block that holds its nearest sample, so none is lost or played twice at a block border, even when the host's position is off by a rounding error. A jump of more than a sixteenth starts over from the new place. Hosts send positions before bar 1 during a count-in; nothing plays there.
- `CycleTracker` (`core/CycleTracker.hpp`) learns the host's cycle from its first jump back and from then on turns around at the right sample inside a block. Some hosts only report the jump in the block after it, and the format wrappers do not pass loop points on. A block longer than a sixteenth leaves several places where the cycle may begin: the tracker takes the likeliest, a beat, and every further turn narrows the choice.
- `SessionDrummerTest` covers the session player: repeatable takes, nested complexity, fill placement and landings, playability across styles, drummers and tempos, swirls that stay with the song and make room for hits, host transport including rounded positions and cycles that end inside a block, the touch of every style, and project state. `GrooveMindCoreTest` covers the kits: who gets which, changes while playing, bounces that begin before a kit is loaded, projects whose own kit is missing, and equal loudness. `TrackFollowerTest` covers following: onsets found at any block size and level, jumps, cycles and count-ins, what is remembered and saved, and how the kick responds.
- Every DSP buffer sized in `prepare()` / `sampleRateChanged()`; every state variable cleared in `reset()`.
- All integer/enum/bool parameters snapped at entry via `normalizeParamValue()`.
- Released numbers stay: parameter indices and symbols, menu entries (kits, fill lengths) and MIDI targets are saved in projects and host automation, so new ones go to the end. The editor lists kits in an order of its own (`kStockKitsInOrder`). Follow Sensitivity has no effect any more and is hidden, but keeps its place. Project state opens both ways between 0.2.0 and this version; what 0.2.0 does not know (session, further MIDI targets, automatic fill lengths) is kept in keys it passes over. A project that uses new styles, drummers or drums in a LiveLoop or in bar edits needs this version.
- Lock-free SPSC queues for UI->DSP commands (Bar Editor edits, Arranger edits, Kit audition hits, MIDI Learn arming) and relaxed atomics for real-time 3D kit recoil, limb activity, mixer peak/GR meters, and voice telemetry.
