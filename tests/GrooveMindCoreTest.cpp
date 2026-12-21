// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// GrooveMindCoreTest.cpp — Comprehensive unit, SFZ, 8-bus mixer, playability,
// MIDI export, expansion, and RT zero-allocation tests for GrooveMind v0.2.0.

#include "DrummerEngine.hpp"
#include "DuskDenormals.hpp"
#include "MidiFileReader.hpp"
#include "util/CrashLog.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <csignal>
#endif

// ---------------------------------------------------------------------------
// Real-time heap allocation guard (--wrap=malloc/calloc/realloc + operator new)
// ---------------------------------------------------------------------------
namespace
{
std::atomic<bool> gForbidAlloc{ false };
std::atomic<int>  gUnexpectedAllocCount{ 0 };
}

#if defined(GROOVEMIND_WRAP_MALLOC)
extern "C"
{
void* __real_malloc(size_t size);
void* __real_calloc(size_t nmemb, size_t size);
void* __real_realloc(void* ptr, size_t size);

void* __wrap_malloc(size_t size)
{
    if (gForbidAlloc.load(std::memory_order_relaxed))
        gUnexpectedAllocCount.fetch_add(1, std::memory_order_relaxed);
    return __real_malloc(size);
}

void* __wrap_calloc(size_t nmemb, size_t size)
{
    if (gForbidAlloc.load(std::memory_order_relaxed))
        gUnexpectedAllocCount.fetch_add(1, std::memory_order_relaxed);
    return __real_calloc(nmemb, size);
}

void* __wrap_realloc(void* ptr, size_t size)
{
    if (gForbidAlloc.load(std::memory_order_relaxed))
        gUnexpectedAllocCount.fetch_add(1, std::memory_order_relaxed);
    return __real_realloc(ptr, size);
}
}
#endif

void* operator new(std::size_t size)
{
    if (gForbidAlloc.load(std::memory_order_relaxed))
        gUnexpectedAllocCount.fetch_add(1, std::memory_order_relaxed);
#if defined(GROOVEMIND_WRAP_MALLOC)
    void* p = __real_malloc(size ? size : 1);
#else
    void* p = std::malloc(size ? size : 1);
#endif
    if (!p) throw std::bad_alloc();
    return p;
}

void* operator new[](std::size_t size) { return ::operator new(size); }
void  operator delete(void* p) noexcept { std::free(p); }
void  operator delete[](void* p) noexcept { std::free(p); }
void  operator delete(void* p, std::size_t) noexcept { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace groovemind;

namespace
{

int gFailures = 0;

void check(bool cond, const char* msg)
{
    if (!cond)
    {
        std::cerr << "FAIL: " << msg << "\n";
        ++gFailures;
    }
}

// Helper: write a minimal valid 16-bit mono PCM WAV sine burst for SFZ testing.
bool writeTestWav(const std::filesystem::path& path, float freqHz, float durationSec = 0.12f, int sr = 48000)
{
    const int numSamples = std::max(64, static_cast<int>(durationSec * static_cast<float>(sr)));
    const uint32_t dataBytes = static_cast<uint32_t>(numSamples * 2);
    const uint32_t riffSize  = 36 + dataBytes;

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;

    auto writeU16 = [&](uint16_t v) { ofs.write(reinterpret_cast<const char*>(&v), 2); };
    auto writeU32 = [&](uint32_t v) { ofs.write(reinterpret_cast<const char*>(&v), 4); };

    ofs.write("RIFF", 4); writeU32(riffSize);
    ofs.write("WAVE", 4);
    ofs.write("fmt ", 4); writeU32(16);
    writeU16(1);  // PCM
    writeU16(1);  // Mono
    writeU32(static_cast<uint32_t>(sr));
    writeU32(static_cast<uint32_t>(sr * 2));
    writeU16(2);
    writeU16(16);
    ofs.write("data", 4); writeU32(dataBytes);

    for (int i = 0; i < numSamples; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(sr);
        const float env = std::exp(-t * 22.0f);
        const float s = std::sin(6.2831853f * freqHz * t) * env * 0.85f;
        const int16_t pcm = static_cast<int16_t>(std::clamp(s * 32767.0f, -32767.0f, 32767.0f));
        ofs.write(reinterpret_cast<const char*>(&pcm), 2);
    }
    return ofs.good();
}

void testProceduralStylesAndDrummers()
{
    StyleLibrary styles;
    DrummerLibrary drummers;
    FeelEngine feel;
    GrooveComposer composer;

    check(styles.count() == 12, "12 built-in procedural style models exist");
    check(drummers.count() == 6, "6 built-in procedural drummer models exist");

    int distinctAcrossBars = 0;
    for (int s = 0; s < styles.count(); ++s)
    {
        for (int d = 0; d < drummers.count(); ++d)
        {
            CompositionContext ctx{};
            ctx.styleIndex   = s;
            ctx.drummerIndex = d;
            ctx.sectionIndex = 1;
            ctx.complexity   = 0.72f;
            ctx.energy       = 0.75f;
            ctx.bpm          = 124.0;

            ComposedBar b0, b1;
            ctx.barIndex = 0;
            composer.composeBar(ctx, styles, drummers, feel, nullptr, b0);
            ctx.barIndex = 3;
            composer.composeBar(ctx, styles, drummers, feel, nullptr, b1);

            check(b0.count >= 6, "Procedural bar produces playable events for every style x drummer");
            check(LimbSimulator::verifyPlayable(b0, drummers.get(d), ctx.bpm),
                  "Every composed procedural bar satisfies 4-limb playability");

            if (b0.count != b1.count || (b0.count > 0 && b1.count > 0 && std::abs(b0.events[0].velocity - b1.events[0].velocity) > 1e-4f))
                ++distinctAcrossBars;
        }
    }
    check(distinctAcrossBars > 40, "Procedural composition evolves organically across bars without static loops");
}

void testLimbSimulatorPlayabilityAndConflictArbitration()
{
    DrummerLibrary drummers;
    const auto& alex = drummers.get(0);
    LimbSimulator sim;

    // Construct an IMPOSSIBLE candidate bar:
    //  - 3 simultaneous hand hits at beat 0.0 (Groove HiHat, Accent Crash1, Fill TomHigh)
    //  - Simultaneous HiHatOpen + HiHatPedal contradiction at beat 1.0
    //  - Warp-speed impossible reach on the same hand (Crash1 -> TomFloor in 10 ms)
    ComposedBar bad;
    bad.clear();
    bad.barLengthBeats = 4.0;
    bad.subdivisions   = 16;

    auto addCand = [&](double beat, DrumPiece p, EventLayer lyr, float vel) {
        DrumEvent ev;
        ev.beatPosition = beat;
        ev.piece = p;
        ev.layer = lyr;
        ev.velocity = vel;
        bad.add(ev);
    };

    addCand(0.0, DrumPiece::HiHatClosed, EventLayer::Groove, 0.7f);
    addCand(0.0, DrumPiece::Crash1,      EventLayer::Accent, 0.9f);
    addCand(0.0, DrumPiece::TomHigh,     EventLayer::Fill,   0.95f);
    addCand(0.0, DrumPiece::Snare,       EventLayer::Groove, 0.8f); // 4th hand hit at t=0!

    addCand(1.0, DrumPiece::HiHatOpen,   EventLayer::Accent, 0.85f);
    addCand(1.0, DrumPiece::HiHatPedal,  EventLayer::Groove, 0.65f);

    // 20 ms later at 120 BPM (0.04 beats): 3 rapid hand hits across opposite sides of kit
    addCand(2.00, DrumPiece::Crash1,     EventLayer::Fill,   0.9f);
    addCand(2.04, DrumPiece::TomFloor,   EventLayer::Fill,   0.9f);
    addCand(2.08, DrumPiece::Crash2,     EventLayer::Groove, 0.8f);

    // Pre-solve impossible bar MUST fail verifyPlayable!
    check(!LimbSimulator::verifyPlayable(bad, alex, 120.0),
          "Unfiltered stacked candidate bar fails biomechanical playability check");

    ComposedBar solved;
    const auto stats = sim.solve(bad, alex, 120.0, solved);

    check(stats.droppedConflicts >= 3, "LimbSimulator drops impossible simultaneous/reach conflicts");
    check(stats.hatChokeResolved >= 1, "LimbSimulator resolves simultaneous HiHatOpen + HiHatPedal contradiction");
    check(LimbSimulator::verifyPlayable(solved, alex, 120.0),
          "Solved bar strictly passes 4-limb biomechanical verification");

    // Confirm highest-priority layers (Fill + Accent) won beat 0.0 over Groove!
    int beat0Hands = 0;
    bool sawFillAt0 = false;
    bool sawAccentAt0 = false;
    for (int i = 0; i < solved.count; ++i)
    {
        const auto& ev = solved.events[static_cast<size_t>(i)];
        if (std::abs(ev.beatPosition) < 1e-4 && (ev.limb == Limb::RightHand || ev.limb == Limb::LeftHand))
        {
            ++beat0Hands;
            if (ev.layer == EventLayer::Fill) sawFillAt0 = true;
            if (ev.layer == EventLayer::Accent) sawAccentAt0 = true;
        }
    }
    check(beat0Hands == 2, "At most 2 hand hits occur simultaneously at beat 0");
    check(sawFillAt0 && sawAccentAt0, "Priority Fill > Accent > Groove wins limb arbitration");
}

void testRealTimeFillGenerator()
{
    StyleLibrary styles;
    DrummerLibrary drummers;
    FeelEngine feel;
    GrooveComposer composer;

    for (int lenBeats : { 1, 2, 4, 8 })
    {
        CompositionContext ctx{};
        ctx.styleIndex      = 0; // Rock
        ctx.drummerIndex    = 3; // Riley
        ctx.bpm             = 140.0;
        ctx.fillActive      = true;
        ctx.fillLengthBeats = lenBeats;
        ctx.fillIntensity   = 0.85f;
        ctx.barIndex        = 7;

        ComposedBar bar;
        composer.composeBar(ctx, styles, drummers, feel, nullptr, bar);

        int fillEvents = 0;
        for (int i = 0; i < bar.count; ++i)
        {
            if (bar.events[static_cast<size_t>(i)].layer == EventLayer::Fill)
                ++fillEvents;
        }
        check(bar.isFillBar && fillEvents >= 2, "Real-time fill generator produces playable fill events");
        check(LimbSimulator::verifyPlayable(bar, drummers.get(3), ctx.bpm),
              "Generated fill bar remains strictly 4-limb playable");
    }
}

void testFeelEnginePocketPushPullAndSwing()
{
    StyleLibrary styles;
    DrummerLibrary drummers;
    FeelEngine feel;
    feel.loadTimingStats("Resources/timing_stats.json");

    // 1. Push / Pull shifts beat 1.0 earlier when pushing (+1) vs later when pulling (-1).
    auto makeSingleSnareBar = []() {
        ComposedBar b;
        b.barIndex = 1;
        b.subdivisions = 16;
        b.barLengthBeats = 4.0;
        DrumEvent ev;
        ev.beatPosition = 1.0;
        ev.stepIndex = 4;
        ev.piece = DrumPiece::Snare;
        ev.limb = Limb::LeftHand;
        ev.velocity = 0.85f;
        b.add(ev);
        return b;
    };

    FeelSettings pullSet{};
    pullSet.grooveAmount    = 1.0f;
    pullSet.pushPull        = -1.0f;
    pullSet.timingVariation = 0.0f;

    FeelSettings pushSet = pullSet;
    pushSet.pushPull = +1.0f;

    ComposedBar bPull = makeSingleSnareBar();
    ComposedBar bPush = makeSingleSnareBar();
    feel.apply(bPull, styles.get(3), drummers.get(1), pullSet, 120.0);
    feel.apply(bPush, styles.get(3), drummers.get(1), pushSet, 120.0);

    check(bPull.events[0].timingOffsetMs > bPush.events[0].timingOffsetMs + 15.0f,
          "FeelEngine Push/Pull moves laid-back snare later than pushing snare");

    // 2. Sound-specific pocket: Jordan's snare sits further back than his hi-hat.
    ComposedBar pocketBar;
    pocketBar.subdivisions = 16;
    pocketBar.barLengthBeats = 4.0;
    DrumEvent hatEv; hatEv.beatPosition = 1.0; hatEv.stepIndex = 4; hatEv.piece = DrumPiece::HiHatClosed; hatEv.limb = Limb::RightHand; hatEv.velocity = 0.7f;
    DrumEvent snrEv; snrEv.beatPosition = 1.0; snrEv.stepIndex = 4; snrEv.piece = DrumPiece::Snare;       snrEv.limb = Limb::LeftHand;  snrEv.velocity = 0.9f;
    pocketBar.add(hatEv);
    pocketBar.add(snrEv);

    FeelSettings neutral{};
    neutral.grooveAmount = 1.0f;
    neutral.timingVariation = 0.0f;
    feel.apply(pocketBar, styles.get(3), drummers.get(1), neutral, 120.0);

    float hatMs = 0.0f, snrMs = 0.0f;
    for (int i = 0; i < pocketBar.count; ++i)
    {
        if (pocketBar.events[static_cast<size_t>(i)].piece == DrumPiece::HiHatClosed) hatMs = pocketBar.events[static_cast<size_t>(i)].timingOffsetMs;
        if (pocketBar.events[static_cast<size_t>(i)].piece == DrumPiece::Snare)       snrMs = pocketBar.events[static_cast<size_t>(i)].timingOffsetMs;
    }
    check(snrMs > hatMs + 5.0f, "Sound-specific pocket places laid-back snare behind forward hi-hat");

    // 3. Swing delays odd 16th steps.
    ComposedBar swBar;
    swBar.subdivisions = 16;
    swBar.barLengthBeats = 4.0;
    DrumEvent odd16; odd16.beatPosition = 0.25; odd16.stepIndex = 1; odd16.piece = DrumPiece::HiHatClosed; odd16.limb = Limb::RightHand; odd16.velocity = 0.6f;
    swBar.add(odd16);
    FeelSettings swSet{};
    swSet.grooveAmount = 0.0f;
    swSet.swing = 1.0f;
    feel.apply(swBar, styles.get(0), drummers.get(2), swSet, 120.0);
    check(swBar.events[0].playedBeat > 0.30, "Swing delays odd 16th note step");
}

void testArrangerLiveLoopAndMidiExportRoundTrip()
{
    SongArranger arr;
    check(arr.partCount() >= 5, "Default song arrangement has multiple parts");
    check(arr.totalBars() >= 24, "Default song arrangement spans full song");

    // Part 0 is Intro (2 bars, transitionFill=true): bar 1 should trigger transition fill,
    // bar 2 (start of Verse) should crash on downbeat, bar 5 (4th bar of Verse) repetition fill.
    const auto d1 = arr.evaluateBar(1);
    const auto d2 = arr.evaluateBar(2);
    const auto d5 = arr.evaluateBar(5);
    check(d1.triggerFill, "Arranger fires transition fill on final bar of Intro");
    check(d2.partIndex == 1 && d2.crashOnDownbeat, "Arranger transitions cleanly to Verse with downbeat crash");
    check(d5.partIndex == 1 && d5.triggerFill, "Arranger fires repetition fill every 4 bars inside Verse");

    // Export full arrangement to SMF and parse back with MidiFileReader!
    StyleLibrary styles;
    DrummerLibrary drummers;
    FeelEngine feel;
    GrooveComposer composer;
    CompositionContext ctx{};
    ctx.bpm = 128.0;

    const auto bytes = MidiFileWriter::exportArrangement(arr, composer, styles, drummers, feel, ctx, KitKeymap::GM);
    check(bytes.size() > 256, "Exported arrangement SMF contains substantial MIDI data");

    const auto tmpMid = std::filesystem::temp_directory_path() / "groovemind_test_export.mid";
    check(MidiFileWriter::writeBytesToFile(tmpMid, bytes), "SMF writes cleanly to disk");

    std::vector<PatternMidiEvent> parsedEvents;
    double lastSec = 0.0;
    check(MidiFileReader::readNoteEvents(tmpMid, parsedEvents, lastSec), "MidiFileReader parses back exported SMF cleanly");
    check(parsedEvents.size() > 200, "Parsed SMF contains exported drum notes across all song parts");
    // 38 bars at 128 BPM = 38 * 4 * (60/128) = 71.25 seconds
    const double expectedSec = static_cast<double>(arr.totalBars()) * 4.0 * (60.0 / 128.0);
    check(lastSec > expectedSec * 0.90 && lastSec < expectedSec * 1.05, "Parsed SMF duration matches exported BPM and bar count");
    std::error_code ec;
    std::filesystem::remove(tmpMid, ec);

    // LiveLoop capture & playback lock.
    LiveLoopBuffer ll;
    ll.setLengthBars(2);
    ComposedBar bA, bB;
    ctx.barIndex = 10; composer.composeBar(ctx, styles, drummers, feel, nullptr, bA);
    ctx.barIndex = 11; composer.composeBar(ctx, styles, drummers, feel, nullptr, bB);
    ll.storeBar(0, bA);
    ll.storeBar(1, bB);
    ll.setActive(true);
    check(ll.isActive(), "LiveLoop activates cleanly");
    check(ll.getBarForPlayback(4).barIndex == 10 && ll.getBarForPlayback(5).barIndex == 11,
          "LiveLoop repeats exact captured 2-bar performance");
}

void testLimbBarEditorAndMidiControllerMap()
{
    StyleLibrary styles;
    DrummerLibrary drummers;
    FeelEngine feel;
    GrooveComposer composer;

    UserBarEditSet edits;
    UserLimbEdit addRim;
    addRim.step = 6;
    addRim.limb = Limb::LeftHand;
    addRim.piece = DrumPiece::SnareRimshot;
    addRim.velocity = 0.94f;
    addRim.addHit = true;
    addRim.active = true;
    edits.upsert(addRim);

    UserLimbEdit muteKick0;
    muteKick0.step = 0;
    muteKick0.limb = Limb::RightFoot;
    muteKick0.muteProcedural = true;
    muteKick0.active = true;
    edits.upsert(muteKick0);

    CompositionContext ctx{};
    ctx.styleIndex = 0;
    ctx.drummerIndex = 0;
    ComposedBar bar;
    composer.composeBar(ctx, styles, drummers, feel, &edits, bar);

    bool foundUserRim = false;
    bool foundKick0 = false;
    for (int i = 0; i < bar.count; ++i)
    {
        const auto& ev = bar.events[static_cast<size_t>(i)];
        if (ev.stepIndex == 6 && ev.piece == DrumPiece::SnareRimshot && ev.layer == EventLayer::UserEdit)
            foundUserRim = true;
        if (ev.stepIndex == 0 && ev.piece == DrumPiece::Kick && !ev.muted)
            foundKick0 = true;
    }
    check(foundUserRim, "Limb Bar Editor inserts UserEdit hit on exact limb & step");
    check(!foundKick0,  "Limb Bar Editor mutes suppressed procedural hit on RF step 0");

    // MIDI Controller Map + MIDI Learn
    MidiControllerMap mm;
    check(mm.targetForCc(1) == MidiControlTarget::Energy, "Default CC 1 maps to Energy");
    mm.startLearn(MidiControlTarget::Swing);
    const auto learned = mm.handleIncomingCc(88, 96);
    check(learned.target == MidiControlTarget::Swing && mm.ccForTarget(MidiControlTarget::Swing) == 88,
          "MIDI Learn binds incoming CC 88 to Swing cleanly");
}

void testMiniPakExpansionAndSfzRoundRobinSampler()
{
    const auto tmpDir = std::filesystem::temp_directory_path() / "groovemind_test_minipak";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    const auto pakDir = tmpDir / "TestStudio.gmpak";
    std::filesystem::create_directories(pakDir / "styles", ec);
    std::filesystem::create_directories(pakDir / "drummers", ec);
    std::filesystem::create_directories(pakDir / "kits" / "samples", ec);

    // 1. Custom style JSON
    {
        std::ofstream ofs(pakDir / "styles" / "afrobeat.json");
        ofs << R"({
            "id": "afrobeat_exp",
            "name": "Afrobeat Expansion",
            "subdivisions": 16,
            "kick_weights":  [0.95,0,0,0.6, 0,0,0.8,0, 0.9,0,0,0.5, 0,0,0.7,0],
            "snare_weights": [0,0,0,0, 0.95,0,0,0.4, 0,0,0.5,0, 0.95,0,0,0.3],
            "ostinato_weights": [0.95,0.4,0.9,0.4, 0.95,0.4,0.9,0.4, 0.95,0.4,0.9,0.4, 0.95,0.4,0.9,0.4],
            "fill_vocabulary": "latin"
        })";
    }
    // 2. Custom drummer JSON
    {
        std::ofstream ofs(pakDir / "drummers" / "kofi.json");
        ofs << R"({
            "id": "kofi_exp",
            "name": "Kofi - Expansion",
            "max_hand_rate_hz": 14.0,
            "pocket_ms": { "kick": -1.0, "snare": 4.5, "hihat": -2.0 }
        })";
    }
    // 3. Real multi-velocity 2x round-robin WAV + SFZ drum kit (single-output -> auto-routed to 8 buses!)
    check(writeTestWav(pakDir / "kits" / "samples" / "kick_rr1.wav",  62.0f), "Write kick_rr1.wav");
    check(writeTestWav(pakDir / "kits" / "samples" / "kick_rr2.wav",  66.0f), "Write kick_rr2.wav");
    check(writeTestWav(pakDir / "kits" / "samples" / "snare_lo.wav", 190.0f), "Write snare_lo.wav");
    check(writeTestWav(pakDir / "kits" / "samples" / "snare_hi.wav", 240.0f), "Write snare_hi.wav");
    check(writeTestWav(pakDir / "kits" / "samples" / "hat_open.wav", 3200.0f, 0.35f), "Write hat_open.wav");
    check(writeTestWav(pakDir / "kits" / "samples" / "hat_clsd.wav", 4100.0f, 0.05f), "Write hat_clsd.wav");

    const auto sfzFile = pakDir / "kits" / "studio_rr_kit.sfz";
    {
        std::ofstream ofs(sfzFile);
        ofs << R"(
<global>
loop_mode=one_shot

<group> key=36 seq_length=2
<region> seq_position=1 sample=samples/kick_rr1.wav
<region> seq_position=2 sample=samples/kick_rr2.wav

<group> key=38
<region> lovel=1 hivel=64 sample=samples/snare_lo.wav
<region> lovel=65 hivel=127 sample=samples/snare_hi.wav

<group> key=46 group=1 off_by=1
<region> sample=samples/hat_open.wav

<group> key=42 group=1 off_by=1
<region> sample=samples/hat_clsd.wav
)";
    }

    // 4. MiniPak manifest.json
    {
        std::ofstream ofs(pakDir / "manifest.json");
        ofs << R"({
            "id": "com.duskaudio.test-minipak",
            "name": "Test Studio MiniPak",
            "version": "1.0.0",
            "author": "Dusk Audio",
            "styles": ["styles/afrobeat.json"],
            "drummers": ["drummers/kofi.json"],
            "kits": [{ "name": "Studio RR Kit", "sfz": "kits/studio_rr_kit.sfz", "keymap": "gm" }]
        })";
    }

    StyleLibrary styles;
    DrummerLibrary drummers;
    ExpansionManager expMgr;
    const int loadedPaks = expMgr.scanDirectory(tmpDir, styles, drummers);
    check(loadedPaks == 1, "ExpansionManager scans and loads .gmpak MiniPak");
    check(styles.findById("afrobeat_exp") >= 12, "MiniPak adds new procedural StyleModel");
    check(drummers.findById("kofi_exp") >= 6, "MiniPak adds new procedural DrummerModel");

    // Verify SFZ auto multi-out preprocessor injects output=1 (Kick), output=2 (Snare), output=3 (Hi-Hat)!
    const auto prep = SfzDrumSampler::preprocessDrumSfz(sfzFile);
    check(!prep.alreadyMultiOut, "Single-output SFZ detected for automatic multi-out bus routing");
    check(prep.routedSfzText.find("output=1") != std::string::npos
          && prep.routedSfzText.find("output=2") != std::string::npos
          && prep.routedSfzText.find("output=3") != std::string::npos,
          "SFZ preprocessor routes Kick -> bus 1, Snare -> bus 2, Hi-Hat -> bus 3");

    // Load into SfzDrumSampler (dusk-fizz!) and verify multi-out rendering & dynamic scaling!
    SfzDrumSampler sampler;
    sampler.prepare(48000.0, 512);
    std::string err;
    const bool loaded = sampler.loadSfzFileSync(sfzFile, KitKeymap::GM, &err);
    const auto tel = sampler.getTelemetry();

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    check(loaded && tel.sfzLoaded && tel.regionCount == 6,
          "dusk-fizz loads multi-velocity round-robin SFZ drum kit with all 6 regions");
    check(tel.autoRoutedMultiOut, "dusk-fizz auto-routed single-out SFZ across dedicated stereo buses");
#else
    (void)loaded;
#endif

    // Render kick + snare hits and confirm separate audio arrives on Bus 1 (Kick), Bus 2 (Snare), and Bus 6 (Room)!
    std::array<std::vector<float>, kNumMixerBuses> bL, bR;
    float* pL[kNumMixerBuses];
    float* pR[kNumMixerBuses];
    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        bL[static_cast<size_t>(b)].assign(512, 0.0f);
        bR[static_cast<size_t>(b)].assign(512, 0.0f);
        pL[b] = bL[static_cast<size_t>(b)].data();
        pR[b] = bR[static_cast<size_t>(b)].data();
    }

    sampler.triggerHit(DrumPiece::Kick,  0.90f, Limb::RightFoot, 0);
    sampler.triggerHit(DrumPiece::Snare, 0.85f, Limb::LeftHand,  16);
    sampler.triggerHit(DrumPiece::Snare, 0.85f, Limb::RightHand, 128); // Rapid repeat triggers dynamic scaling!
    sampler.triggerHit(DrumPiece::Crash1, 0.85f, Limb::RightHand, 32); // Triggers cymbal wash accumulation!

    float kickPeak = 0.0f, snarePeak = 0.0f, roomPeak = 0.0f;
    for (int blk = 0; blk < 6; ++blk)
    {
        sampler.renderBlock(pL, pR, 512);
        for (int n = 0; n < 512; ++n)
        {
            kickPeak  = std::max(kickPeak,  std::abs(pL[BUS_KICK][n]));
            snarePeak = std::max(snarePeak, std::abs(pL[BUS_SNARE][n]));
            roomPeak  = std::max(roomPeak,  std::abs(pL[BUS_ROOM][n]));
        }
    }
    check(kickPeak  > 0.01f, "SFZ sampler outputs Kick audio on dedicated Bus 1");
    check(snarePeak > 0.01f, "SFZ sampler outputs Snare audio on dedicated Bus 2");
    check(roomPeak  > 0.001f, "DrumAccumulation synthesizes stereo studio room ambience on Bus 6");
    check(sampler.getTelemetry().cymbalWashLevel > 0.01f, "DrumAccumulation tracks cymbal wash buildup");

    std::filesystem::remove_all(tmpDir, ec);
}

void testEightBusDrumMixer()
{
    DrumMixer mixer;
    mixer.prepare(48000.0, 512);

    std::array<std::vector<float>, kNumMixerBuses> inL, inR, outL, outR;
    float* piL[kNumMixerBuses]; float* piR[kNumMixerBuses];
    float* poL[kNumMixerBuses]; float* poR[kNumMixerBuses];
    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        inL[static_cast<size_t>(b)].assign(512, 0.0f);
        inR[static_cast<size_t>(b)].assign(512, 0.0f);
        outL[static_cast<size_t>(b)].assign(512, 0.0f);
        outR[static_cast<size_t>(b)].assign(512, 0.0f);
        piL[b] = inL[static_cast<size_t>(b)].data();
        piR[b] = inR[static_cast<size_t>(b)].data();
        poL[b] = outL[static_cast<size_t>(b)].data();
        poR[b] = outR[static_cast<size_t>(b)].data();
    }

    // Drive loud impulse into Snare bus with Compressor + Delay Send enabled!
    mixer.setChannelCompEnabled(BUS_SNARE, true);
    mixer.setChannelComp(BUS_SNARE, -18.0f, 6.0f, 0.0f);
    mixer.setChannelDelaySend(BUS_SNARE, 0.85f);
    mixer.setChannelEq(BUS_SNARE, +6.0f, 0.0f, +6.0f);
    MixerDelaySettings ds = mixer.getDelaySettings();
    ds.enabled = true; ds.syncIndex = 0; ds.mix = 0.6f; ds.feedback = 0.45f; // 1/16 note @ 120 BPM = 125ms = 6000 samples
    mixer.setDelaySettings(ds);

    for (int n = 0; n < 512; ++n)
    {
        const float s = std::sin(6.2831853f * 440.0f * static_cast<float>(n) / 48000.0f) * 0.9f;
        piL[BUS_SNARE][n] = s;
        piR[BUS_SNARE][n] = s;
    }

    mixer.process(piL, piR, poL, poR, 512, 120.0);
    const auto snrMeters = mixer.getMeters(BUS_SNARE);
    check(snrMeters.peakL > 0.05f, "Mixer Snare bus produces audio");
    check(snrMeters.grDb > 1.0f, "Mixer drum compressor applies measurable gain reduction");

    // Feed silence for 16 blocks (~170ms) and verify tempo-synced Stereo Delay produces echo in Main Mix!
    std::fill(inL[BUS_SNARE].begin(), inL[BUS_SNARE].end(), 0.0f);
    std::fill(inR[BUS_SNARE].begin(), inR[BUS_SNARE].end(), 0.0f);
    float delayedMainPeak = 0.0f;
    for (int blk = 0; blk < 16; ++blk)
    {
        mixer.process(piL, piR, poL, poR, 512, 120.0);
        if (blk >= 10) // around 6000 samples (125 ms)
        {
            for (int n = 0; n < 512; ++n)
                delayedMainPeak = std::max(delayedMainPeak, std::abs(poL[BUS_MAIN][n]));
        }
    }
    check(delayedMainPeak > 0.01f, "Tempo-synced stereo delay returns audible echo into Main Mix");

    // Verify reset() clears ALL delay & filter state completely even after the circular buffer has wrapped!
    // Fill past the 2.5s circular delay buffer wrap (>120,064 samples) so tail indices hold real energy.
    for (int n = 0; n < 512; ++n)
    {
        const float s = std::sin(6.2831853f * 440.0f * static_cast<float>(n) / 48000.0f) * 0.5f;
        piL[BUS_SNARE][n] = s;
        piR[BUS_SNARE][n] = s;
    }
    for (int blk = 0; blk < 245; ++blk)
        mixer.process(piL, piR, poL, poR, 512, 120.0);

    std::fill(inL[BUS_SNARE].begin(), inL[BUS_SNARE].end(), 0.0f);
    std::fill(inR[BUS_SNARE].begin(), inR[BUS_SNARE].end(), 0.0f);

    mixer.reset();
    float afterResetPeak = 0.0f;
    for (int blk = 0; blk < 16; ++blk)
    {
        mixer.process(piL, piR, poL, poR, 512, 120.0);
        for (int b = 0; b < kNumMixerBuses; ++b)
            for (int n = 0; n < 512; ++n)
                afterResetPeak = std::max(afterResetPeak, std::abs(poL[b][n]));
    }
    check(afterResetPeak < 1e-6f, "DrumMixer::reset() completely clears delay lines and filter states");

    // Verify Solo isolates Kick and silences Snare.
    for (int n = 0; n < 512; ++n)
    {
        piL[BUS_KICK][n]  = 0.5f; piR[BUS_KICK][n]  = 0.5f;
        piL[BUS_SNARE][n] = 0.5f; piR[BUS_SNARE][n] = 0.5f;
    }
    mixer.setChannelSolo(BUS_KICK, true);
    mixer.process(piL, piR, poL, poR, 512, 120.0);
    check(mixer.getMeters(BUS_KICK).peakL > 0.05f && mixer.getMeters(BUS_SNARE).peakL == 0.0f,
          "Mixer Solo isolates Kick bus and mutes non-soloed buses");
}

void testEndToEndRealTimeZeroAllocation()
{
    DrummerEngine engine;
    engine.prepare(48000.0, 512);
    engine.loadFeelStats("Resources/timing_stats.json");
    engine.setParameter(PARAM_STYLE, 2.0f);        // Funk
    engine.setParameter(PARAM_DRUMMER, 1.0f);      // Jordan
    engine.setParameter(PARAM_ARRANGER_ENABLED, 1.0f);
    engine.setParameter(PARAM_FOLLOW_ENABLED, 1.0f);
    engine.setParameter(PARAM_FOLLOW_AMOUNT, 0.7f);

    std::vector<float> sideL(512, 0.0f), sideR(512, 0.0f);
    std::array<std::vector<float>, kNumMixerBuses> oL, oR;
    float* pL[kNumMixerBuses];
    float* pR[kNumMixerBuses];
    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        oL[static_cast<size_t>(b)].assign(512, 0.0f);
        oR[static_cast<size_t>(b)].assign(512, 0.0f);
        pL[b] = oL[static_cast<size_t>(b)].data();
        pR[b] = oR[static_cast<size_t>(b)].data();
    }

    MidiEventBuffer midiOut;
    const double bpm = 120.0;
    const double beatsPerSample = bpm / (60.0 * 48000.0);

    // Arm strict RT zero-allocation guard!
    gUnexpectedAllocCount.store(0, std::memory_order_relaxed);
    gForbidAlloc.store(true, std::memory_order_release);

    // Verify zero-frame early return.
    engine.processBlock(sideL.data(), sideR.data(), pL, pR, 0, midiOut, true, bpm, 0.0);

    int totalMidiNoteOns = 0;
    float mainPeak = 0.0f;
    float kickBusPeak = 0.0f;
    float snareBusPeak = 0.0f;
    bool allFinite = true;

    // Run 4 full bars (384,000 samples = 750 blocks of 512) crossing bar boundaries, fills & transitions!
    for (int blk = 0; blk < 750; ++blk)
    {
        // Inject periodic follow-mode transient pulse into sidechain input.
        const float pulse = ((blk % 16) == 0) ? 0.6f : 0.0f;
        std::fill(sideL.begin(), sideL.end(), pulse);
        std::fill(sideR.begin(), sideR.end(), pulse);

        const double ppq = static_cast<double>(blk * 512) * beatsPerSample;
        engine.processBlock(sideL.data(), sideR.data(), pL, pR, 512, midiOut, true, bpm, ppq);

        for (int i = 0; i < midiOut.size(); ++i)
        {
            if ((midiOut[i].data[0] & 0xF0u) == 0x90u && midiOut[i].data[2] > 0)
                ++totalMidiNoteOns;
        }
        for (int b = 0; b < kNumMixerBuses; ++b)
        {
            for (int n = 0; n < 512; ++n)
            {
                const float l = pL[b][n];
                const float r = pR[b][n];
                if (!std::isfinite(l) || !std::isfinite(r))
                    allFinite = false;
                if (b == BUS_MAIN)  mainPeak = std::max(mainPeak, std::abs(l));
                if (b == BUS_KICK)  kickBusPeak = std::max(kickBusPeak, std::abs(l));
                if (b == BUS_SNARE) snareBusPeak = std::max(snareBusPeak, std::abs(l));
            }
        }
    }

    gForbidAlloc.store(false, std::memory_order_release);
    const int allocs = gUnexpectedAllocCount.load(std::memory_order_relaxed);

    check(allocs == 0, "Zero heap allocations during 750 RT audio blocks (4 full bars + Follow + Arranger + 8-bus Mixer)");
    check(totalMidiNoteOns >= 40, "Engine emits procedural MIDI drum events across 4 bars");
    check(allFinite, "All 16 audio output channels remain finite (no NaN/Inf)");
    check(mainPeak > 0.05f && kickBusPeak > 0.05f && snareBusPeak > 0.05f,
          "Engine renders simultaneous 8-bus drum audio across Main, Kick, and Snare outputs");
}

void testDuskStudioInstalledSfzDiscovery()
{
    const auto discovered = dusk_sfz::scanDrumSfzKits(true);
    std::cout << "  [DuskStudio SFZ] Discovered " << discovered.size() << " drum SFZ kit(s)\n";
    for (const auto& k : discovered)
    {
        if (k.keymapHint == KitKeymap::SMDrums && k.name.find("kit") != std::string::npos)
        {
            std::cout << "  [DuskStudio SFZ] Verifying live SM Drums kit: " << k.sfzPath.u8string() << "\n";
            const auto prep = SfzDrumSampler::preprocessDrumSfz(k.sfzPath, KitKeymap::Count);
            check(prep.detectedKeymap == KitKeymap::SMDrums,
                  "Auto-detects SM Drums keymap from Dusk Studio installed SM_Drums_kit.sfz");
            check(prep.routedSfzText.find("output=1") != std::string::npos
                  && prep.routedSfzText.find("output=2") != std::string::npos
                  && prep.routedSfzText.find("output=3") != std::string::npos
                  && prep.routedSfzText.find("output=4") != std::string::npos
                  && prep.routedSfzText.find("output=5") != std::string::npos,
                  "SM_Drums_kit.sfz auto-routes across Kick(1), Snare(2), HiHat(3), Toms(4), Overheads(5)");
            break;
        }
    }
}

void testDrumMixerSoftKneeContinuity()
{
    DrumMixer mixer;
    mixer.prepare(48000.0, 256);

    // Disable EQ, compressor, and delay so Main Mix tests the output soft-knee curve directly.
    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        mixer.setChannelEqEnabled(b, false);
        mixer.setChannelCompEnabled(b, false);
        mixer.setChannelGainDb(b, 0.0f);
        mixer.setChannelPan(b, 0.0f);
        mixer.setChannelDelaySend(b, 0.0f);
    }
    MixerDelaySettings ds = mixer.getDelaySettings();
    ds.enabled = false;
    mixer.setDelaySettings(ds);

    constexpr int kN = 128;
    std::array<std::vector<float>, kNumMixerBuses> inL, inR, outL, outR;
    float* piL[kNumMixerBuses]; float* piR[kNumMixerBuses];
    float* poL[kNumMixerBuses]; float* poR[kNumMixerBuses];
    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        inL[static_cast<size_t>(b)].assign(kN, 0.0f);
        inR[static_cast<size_t>(b)].assign(kN, 0.0f);
        outL[static_cast<size_t>(b)].assign(kN, 0.0f);
        outR[static_cast<size_t>(b)].assign(kN, 0.0f);
        piL[b] = inL[static_cast<size_t>(b)].data();
        piR[b] = inR[static_cast<size_t>(b)].data();
        poL[b] = outL[static_cast<size_t>(b)].data();
        poR[b] = outR[static_cast<size_t>(b)].data();
    }

    // Feed a strictly increasing ramp spanning 0.50 .. 1.50 through the Main bus.
    // Specifically test samples straddling 1.0 (0.995, 0.999, 1.000, 1.001, 1.005).
    const float testInputs[7] = { 0.50f, 0.84f, 0.995f, 0.999f, 1.001f, 1.005f, 1.50f };
    for (int i = 0; i < 7; ++i)
    {
        piL[BUS_MAIN][i] = testInputs[i];
        piR[BUS_MAIN][i] = -testInputs[i];
    }

    mixer.process(piL, piR, poL, poR, kN, 120.0);

    const float y050  = poL[BUS_MAIN][0];
    const float y084  = poL[BUS_MAIN][1];
    const float y0999 = poL[BUS_MAIN][3];
    const float y1001 = poL[BUS_MAIN][4];
    const float y150  = poL[BUS_MAIN][6];

    check(std::abs(y050 - 0.50f) < 1e-4f && std::abs(y084 - 0.84f) < 1e-4f,
          "DrumMixer soft-knee limiter is transparent below 0.85 knee");
    check(y1001 > y0999,
          "DrumMixer soft-knee limiter stays strictly monotonic across |x| = 1.0 (no discontinuity drop)");
    check(std::abs(y1001 - y0999) < 0.005f,
          "DrumMixer soft-knee limiter is continuous across |x| = 1.0");
    check(y150 > 0.95f && y150 < 1.0001f,
          "DrumMixer soft-knee limiter asymptotically bounds hot peaks below 1.0");
    check(std::abs(poR[BUS_MAIN][4] + y1001) < 1e-5f,
          "DrumMixer soft-knee limiter is odd-symmetric for negative peaks");
}

void testAudioAnalyzerChunkScaledSmoothing()
{
    // 1. Verify chunk-rate release & attack match configured 5 ms / 100 ms time constants
    //    at 512-sample blocks once peakEnergy_ is established.
    {
        AudioAnalyzer analyzer;
        analyzer.prepare(48000.0, 512);
        analyzer.setEnergySmoothing(100.0f); // 5 ms attack, 100 ms release

        std::vector<float> loud(512, 0.8f);
        std::vector<float> mid(512, 0.4f);
        std::vector<float> silent(512, 0.0f);

        // Establish peakEnergy_ with 4 loud blocks (~42.7 ms).
        for (int blk = 0; blk < 4; ++blk)
            analyzer.processBlock(loud.data(), loud.data(), 512, 120.0, static_cast<double>(blk) * 0.02);
        check(analyzer.getAnalysis().energy > 0.90f,
              "AudioAnalyzer reaches peak energy during sustained loud signal");

        // Release: 24 silent blocks (~256 ms = 2.56x the 100 ms release time constant -> ~0.077).
        for (int blk = 0; blk < 24; ++blk)
            analyzer.processBlock(silent.data(), silent.data(), 512, 120.0, 1.0 + static_cast<double>(blk) * 0.02);
        const float afterRelease = analyzer.getAnalysis().energy;
        check(afterRelease < 0.15f,
              "AudioAnalyzer release smoothing scales by chunk size (decays below 15% within 256 ms at 512-sample blocks)");

        // Attack: 2 blocks of 0.4 amplitude (~21.3 ms = >4x the 5 ms attack time constant -> ~0.50 of 0.8 peak).
        for (int blk = 0; blk < 2; ++blk)
            analyzer.processBlock(mid.data(), mid.data(), 512, 120.0, 2.0 + static_cast<double>(blk) * 0.02);
        const float afterAttack = analyzer.getAnalysis().energy;
        check(afterAttack > 0.40f,
              "AudioAnalyzer attack smoothing scales by chunk size (recovers >40% within 21 ms at 512-sample blocks)");
    }

    // 2. Verify block-size invariance: identical audio processed in 64-sample vs 1024-sample
    //    blocks produces matching envelope decay after 150 ms of silence.
    {
        AudioAnalyzer a64, a1024;
        a64.prepare(48000.0, 64);
        a1024.prepare(48000.0, 1024);
        a64.setEnergySmoothing(100.0f);
        a1024.setEnergySmoothing(100.0f);

        const int loudSamples   = 4096; // ~85 ms
        const int silentSamples = 7168; // ~149 ms
        std::vector<float> stream(static_cast<size_t>(loudSamples + silentSamples), 0.0f);
        std::fill_n(stream.begin(), loudSamples, 0.8f);

        for (int pos = 0; pos < static_cast<int>(stream.size()); pos += 64)
            a64.processBlock(stream.data() + pos, stream.data() + pos, 64, 120.0, 0.0);
        for (int pos = 0; pos < static_cast<int>(stream.size()); pos += 1024)
            a1024.processBlock(stream.data() + pos, stream.data() + pos, 1024, 120.0, 0.0);

        const float e64   = a64.getAnalysis().energy;
        const float e1024 = a1024.getAnalysis().energy;
        check(std::abs(e64 - e1024) < 0.06f && e64 > 0.10f && e64 < 0.40f,
              "AudioAnalyzer envelope release is block-size invariant across 64- and 1024-sample blocks");
    }
}

void testTransientDetectorSampleRateInvariance()
{
    for (double sr : { 44100.0, 192000.0 })
    {
        TransientDetector det;
        det.prepare(sr, 512);
        det.setSensitivity(0.5f); // Default sensitivity

        const int totalSamples = static_cast<int>(sr * 0.25); // 250 ms
        std::vector<float> audio(static_cast<size_t>(totalSamples), 0.0f);
        const int onsetIdx = static_cast<int>(sr * 0.05); // impulse at 50 ms
        for (int i = onsetIdx; i < totalSamples; ++i)
        {
            const float t = static_cast<float>(i - onsetIdx) / static_cast<float>(sr);
            audio[static_cast<size_t>(i)] = 0.65f * std::exp(-t * 35.0f) * std::sin(6.2831853f * 180.0f * t + 0.5f);
        }

        TransientEvent events[32];
        size_t totalFound = 0;
        for (int pos = 0; pos < totalSamples; pos += 512)
        {
            const int n = std::min(512, totalSamples - pos);
            totalFound += det.processStereo(audio.data() + pos, audio.data() + pos, n, events, 32);
        }
        check(totalFound >= 1,
              sr > 100000.0
                  ? "TransientDetector triggers on normalized [-1, 1] drum impulse at 192 kHz"
                  : "TransientDetector triggers on normalized [-1, 1] drum impulse at 44.1 kHz");
    }
}

void testGrooveExtractorBarOriginStability()
{
    constexpr double kSr  = 48000.0;
    constexpr double kBpm = 120.0; // 24000 samples/beat, 96000 samples/bar
    constexpr int    kBlk = 512;
    const double beatsPerSample = kBpm / (60.0 * kSr);

    FollowModeController ctrl;
    ctrl.prepare(kSr, kBlk);
    ctrl.setEnabled(true);
    ctrl.setTempoSource(1); // Host BPM
    ctrl.setSensitivity(0.65f);

    const int samplesPerBeat = static_cast<int>(kSr * 60.0 / kBpm); // 24000
    const int totalSamples   = samplesPerBeat * 16;                 // 4 full bars = 384000 samples
    std::vector<float> audio(static_cast<size_t>(totalSamples), 0.0f);

    // Place a crisp normalized impulse on EVERY beat (slots 0, 4, 8, 12) across all 4 bars.
    for (int beat = 0; beat < 16; ++beat)
    {
        const int start = beat * samplesPerBeat;
        const int len   = std::min(1200, totalSamples - start);
        for (int i = 0; i < len; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(kSr);
            audio[static_cast<size_t>(start + i)] = 0.85f * std::exp(-t * 60.0f);
        }
    }

    for (int pos = 0; pos < totalSamples; pos += kBlk)
    {
        const int n = std::min(kBlk, totalSamples - pos);
        const double hostBeats = static_cast<double>(pos) * beatsPerSample;
        ctrl.processAudio(audio.data() + pos, audio.data() + pos, n, kBpm, hostBeats);
    }

    const auto& groove = ctrl.getExtractedGroove();
    check(groove.confidence[0]  > 0.10f, "GrooveExtractor populates beat 1 (slot 0) across multi-block bars");
    check(groove.confidence[4]  > 0.10f, "GrooveExtractor populates beat 2 (slot 4) without collapsing to slot 0");
    check(groove.confidence[8]  > 0.10f, "GrooveExtractor populates beat 3 (slot 8) without collapsing to slot 0");
    check(groove.confidence[12] > 0.10f, "GrooveExtractor populates beat 4 (slot 12) without collapsing to slot 0");
}

void testTempoTrackerSub200msAndPhaseOffset()
{
    // 1. Sub-200 ms 16th-note onset stream @ 100 BPM (150 ms between consecutive onsets).
    {
        TempoTracker tracker;
        tracker.prepare(44100.0);
        tracker.clearTempoHint();

        const double stepSamples = 44100.0 * 0.150; // 150 ms (< 200 ms min period)
        for (int i = 0; i < 32; ++i)
        {
            const float strength = (i % 4 == 0) ? 0.95f : 0.65f;
            tracker.addTransient(static_cast<double>(i) * stepSamples, strength, 0);
        }
        const auto est = tracker.getTempoEstimate();
        check(est.confidence > 0.45f,
              "TempoTracker retains tempo evidence from sub-200 ms 16th-note onset intervals");
        check(std::abs(est.bpm - 100.0) < 4.0,
              "TempoTracker converges near 100 BPM from a 150 ms 16th-note stream");
    }

    // 2. Phase-offset beat train: beats at 11025 + n * 22050 (half-beat offset from sample 0 @ 120 BPM).
    {
        TempoTracker tracker;
        tracker.prepare(44100.0);
        tracker.clearTempoHint();

        const double beatPeriod = 22050.0; // 120 BPM @ 44.1 kHz
        const double offset     = 11025.0; // exactly half a beat away from sample 0
        for (int n = 0; n < 20; ++n)
            tracker.addTransient(offset + static_cast<double>(n) * beatPeriod, 0.9f, 0);

        const float onBeatPhase   = tracker.getBeatPhase(offset + 20.0 * beatPeriod);
        const float halfBeatPhase = tracker.getBeatPhase(offset + 20.5 * beatPeriod);
        const float distFromZero  = std::min(onBeatPhase, 1.0f - onBeatPhase);

        check(distFromZero < 0.05f,
              "TempoTracker anchors beat phase to observed onset offset (not sample-0 grid)");
        check(std::abs(halfBeatPhase - 0.5f) < 0.05f,
              "TempoTracker reports phase ~0.5 midway between offset beats");
    }
}

void testSfzAsyncSampleRateResyncAndPersistedPath()
{
    const auto tmpDir = std::filesystem::temp_directory_path() / "groovemind_test_sfz_async";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);

    check(writeTestWav(tmpDir / "kick.wav", 65.0f, 0.15f, 48000), "Write temp async kick.wav");
    const auto sfzPath = tmpDir / "async_kit.sfz";
    {
        std::ofstream ofs(sfzPath);
        ofs << "<global> loop_mode=one_shot\n<region> key=36 sample=kick.wav\n";
    }

    SfzDrumSampler sampler;
    sampler.prepare(44100.0, 512);
    sampler.loadSfzFileAsync(sfzPath, KitKeymap::GM);

    // Immediately after requesting async load, getPersistedKitPath() MUST return the requested path!
    check(sampler.getPersistedKitPath() == sfzPath.u8string(),
          "SfzDrumSampler::getPersistedKitPath() returns requested path immediately during async load");

    // Change sample rate and block size concurrently while async load is in flight or completing.
    sampler.prepare(96000.0, 256);

    for (int waitMs = 0; waitMs < 3000 && sampler.getTelemetry().loadingInProgress; waitMs += 10)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));

    check(!sampler.getTelemetry().loadingInProgress, "Async SFZ kit load finishes cleanly");
    check(sampler.getPersistedKitPath() == sfzPath.u8string(),
          "Persisted kit path matches loaded kit after async completion");
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    check(sampler.getTelemetry().sfzLoaded && sampler.getTelemetry().regionCount == 1,
          "Async SFZ load activates dusk-fizz backend rather than falling back to built-in synth");
#endif

    // Render with the NEW 256-frame block size and verify audio works cleanly without crashing or NaNs.
    std::array<std::vector<float>, kNumMixerBuses> bL, bR;
    float* pL[kNumMixerBuses];
    float* pR[kNumMixerBuses];
    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        bL[static_cast<size_t>(b)].assign(256, 0.0f);
        bR[static_cast<size_t>(b)].assign(256, 0.0f);
        pL[b] = bL[static_cast<size_t>(b)].data();
        pR[b] = bR[static_cast<size_t>(b)].data();
    }
    sampler.triggerHit(DrumPiece::Kick, 0.9f, Limb::RightFoot, 0);
    float peak = 0.0f;
    bool finite = true;
    for (int blk = 0; blk < 6; ++blk)
    {
        sampler.renderBlock(pL, pR, 256);
        for (int n = 0; n < 256; ++n)
        {
            if (!std::isfinite(pL[BUS_KICK][n])) finite = false;
            peak = std::max(peak, std::abs(pL[BUS_KICK][n]));
        }
    }
    check(finite && peak > 0.01f, "Async-loaded SFZ renders cleanly after concurrent prepare() rate/block change");

    sampler.unloadSfzKit();
    check(sampler.getPersistedKitPath().empty(), "unloadSfzKit() clears persisted kit path");

    std::filesystem::remove_all(tmpDir, ec);
}

void testEngineArrangerLoudnessLiveLoopAndPostSolveMute()
{
    // 1. Arranger loudnessOverride must propagate into FeelEngine (not just candidate velocities).
    {
        DrummerEngine engQuiet, engLoud;
        engQuiet.prepare(48000.0, 512);
        engLoud.prepare(48000.0, 512);
        engQuiet.setParameter(PARAM_ARRANGER_ENABLED, 1.0f);
        engLoud.setParameter(PARAM_ARRANGER_ENABLED, 1.0f);
        engQuiet.setParameter(PARAM_LOUDNESS, 0.50f);
        engLoud.setParameter(PARAM_LOUDNESS, 0.50f);

        SongPart quietPart{};
        quietPart.sectionIndex = 1;
        quietPart.bars = 4;
        quietPart.loudnessOverride = 0.05f;
        quietPart.transitionFill = false;
        quietPart.repetitionFillEvery = 0;

        SongPart loudPart = quietPart;
        loudPart.loudnessOverride = 0.98f;

        EngineCommand cmdQ{};
        cmdQ.kind = EngineCommandKind::UpdateArrangerPart;
        cmdQ.a = 0;
        cmdQ.songPart = quietPart;
        engQuiet.postCommand(cmdQ);

        EngineCommand cmdL = cmdQ;
        cmdL.songPart = loudPart;
        engLoud.postCommand(cmdL);

        std::array<std::vector<float>, kNumMixerBuses> oL, oR;
        float* pL[kNumMixerBuses]; float* pR[kNumMixerBuses];
        for (int b = 0; b < kNumMixerBuses; ++b)
        {
            oL[static_cast<size_t>(b)].assign(512, 0.0f);
            oR[static_cast<size_t>(b)].assign(512, 0.0f);
            pL[b] = oL[static_cast<size_t>(b)].data();
            pR[b] = oR[static_cast<size_t>(b)].data();
        }
        MidiEventBuffer m;
        engQuiet.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 0.0);
        engLoud.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 0.0);

        const auto barQ = engQuiet.getDisplayBarSnapshot();
        const auto barL = engLoud.getDisplayBarSnapshot();
        double avgQ = 0.0, avgL = 0.0;
        for (int i = 0; i < barQ.count; ++i) avgQ += barQ.events[static_cast<size_t>(i)].velocity;
        for (int i = 0; i < barL.count; ++i) avgL += barL.events[static_cast<size_t>(i)].velocity;
        if (barQ.count > 0) avgQ /= barQ.count;
        if (barL.count > 0) avgL /= barL.count;

        check(avgL > avgQ + 0.12,
              "Arranger loudnessOverride propagates through FeelEngine to noticeably scale velocities");
    }

    // 2. LiveLoopBuffer sparse write guard & contiguous background capture when starting at bar 3.
    {
        LiveLoopBuffer ll;
        ll.setLengthBars(4);
        ll.clear();
        ComposedBar dummy{};
        dummy.barIndex = 99;
        DrumEvent ev{};
        ev.piece = DrumPiece::Kick;
        ev.velocity = 0.8f;
        dummy.add(ev);

        ll.storeBar(3, dummy); // Sparse store at slot 3 while slots 0..2 are empty
        check(ll.capturedBars() == 0,
              "LiveLoopBuffer::storeBar(3, ...) after clear() does not claim uninitialized slots 0..2");

        DrummerEngine eng;
        eng.prepare(48000.0, 512);
        std::array<std::vector<float>, kNumMixerBuses> oL, oR;
        float* pL[kNumMixerBuses]; float* pR[kNumMixerBuses];
        for (int b = 0; b < kNumMixerBuses; ++b)
        {
            oL[static_cast<size_t>(b)].assign(512, 0.0f);
            oR[static_cast<size_t>(b)].assign(512, 0.0f);
            pL[b] = oL[static_cast<size_t>(b)].data();
            pR[b] = oR[static_cast<size_t>(b)].data();
        }
        MidiEventBuffer m;
        // Start playback at bar 3 (ppq=12.0), then bar 4 (ppq=16.0), then flip LiveLoop ON.
        eng.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 12.0);
        eng.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 16.0);
        eng.setParameter(PARAM_LIVELOOP_ENABLED, 1.0f);
        eng.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 20.0);
        const auto bar5 = eng.getDisplayBarSnapshot();
        eng.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 24.0);
        const auto bar6 = eng.getDisplayBarSnapshot();
        check(bar5.count > 0 && bar6.count > 0,
              "Background LiveLoop capture stays contiguous with zero empty bars when starting at bar 3");

        // Starting playback at bar 0 after prepare() must deduplicate bar 0 so bar 1 is captured into slot 1.
        DrummerEngine eng0;
        eng0.prepare(48000.0, 512);
        eng0.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 0.0); // bar 0
        eng0.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 4.0); // bar 1
        eng0.setParameter(PARAM_LIVELOOP_ENABLED, 1.0f);
        eng0.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 8.0);  // replays slot 0 (bar 0)
        const auto replay0 = eng0.getDisplayBarSnapshot();
        eng0.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 12.0); // replays slot 1 (bar 1)
        const auto replay1 = eng0.getDisplayBarSnapshot();
        check(replay0.barIndex == 0 && replay1.barIndex == 1,
              "Background LiveLoop deduplicates bar 0 recomposition so bar 1 is captured into slot 1");
    }

    // 3. Post-LimbSimulator muteProcedural catches procedural hits reassigned onto a user-muted limb.
    {
        StyleLibrary styles;
        DrummerLibrary drummers;
        FeelEngine feel;
        GrooveComposer composer;

        CompositionContext ctx{};
        ctx.styleIndex   = 0;
        ctx.drummerIndex = 0;
        ctx.complexity   = 0.90f;
        ctx.energy       = 0.90f;
        ctx.accentAmount = 1.0f;
        ctx.barIndex     = 2;

        ComposedBar baseline;
        composer.composeBar(ctx, styles, drummers, feel, nullptr, baseline);

        // Pick a solved LeftHand hit (often reassigned from a RightHand accent/fill candidate)
        // and mute ALL solved LeftHand hits in this bar via muteProcedural.
        UserBarEditSet edits;
        int mutedSteps = 0;
        for (int i = 0; i < baseline.count; ++i)
        {
            const auto& ev = baseline.events[static_cast<size_t>(i)];
            if (ev.limb == Limb::LeftHand)
            {
                UserLimbEdit ed{};
                ed.step           = ev.stepIndex;
                ed.limb           = Limb::LeftHand;
                ed.muteProcedural = true;
                ed.addHit         = false;
                ed.active         = true;
                edits.upsert(ed);
                ++mutedSteps;
            }
        }
        check(mutedSteps > 0, "Baseline bar contains solved LeftHand events to test post-solve mute");

        ComposedBar mutedBar;
        composer.composeBar(ctx, styles, drummers, feel, &edits, mutedBar);

        int remainingLeftHandOnMutedStep = 0;
        for (int i = 0; i < mutedBar.count; ++i)
        {
            const auto& ev = mutedBar.events[static_cast<size_t>(i)];
            if (ev.limb == Limb::LeftHand && edits.find(ev.stepIndex, Limb::LeftHand) != nullptr)
                ++remainingLeftHandOnMutedStep;
        }
        check(remainingLeftHandOnMutedStep == 0,
              "Post-LimbSimulator muteProcedural suppresses procedural hits even after limb reassignment");
    }

    // 4. Concurrent RT processBlock + UI snapshot & arrangement MIDI export (TripleBuffer + atomic export context).
    {
        DrummerEngine eng;
        eng.prepare(48000.0, 256);
        eng.setParameter(PARAM_ARRANGER_ENABLED, 1.0f);

        std::atomic<int> validExports{ 0 };
        std::atomic<int> validSnapshots{ 0 };

        // Bounded loop without early stop guarantees all 40 UI iterations execute regardless of thread scheduling.
        std::thread uiThread([&]() {
            for (int iter = 0; iter < 40; ++iter)
            {
                const auto bar = eng.getDisplayBarSnapshot();
                const auto arr = eng.getArrangerSnapshot();
                if (bar.count >= 0 && arr.partCount() > 0)
                    validSnapshots.fetch_add(1, std::memory_order_relaxed);
                if ((iter % 10) == 0)
                {
                    const auto smf = eng.exportArrangementMidi();
                    if (smf.size() > 64 && smf[0] == 'M' && smf[1] == 'T' && smf[2] == 'h' && smf[3] == 'd')
                        validExports.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });

        std::array<std::vector<float>, kNumMixerBuses> oL, oR;
        float* pL[kNumMixerBuses]; float* pR[kNumMixerBuses];
        for (int b = 0; b < kNumMixerBuses; ++b)
        {
            oL[static_cast<size_t>(b)].assign(256, 0.0f);
            oR[static_cast<size_t>(b)].assign(256, 0.0f);
            pL[b] = oL[static_cast<size_t>(b)].data();
            pR[b] = oR[static_cast<size_t>(b)].data();
        }
        MidiEventBuffer m;
        for (int blk = 0; blk < 200; ++blk)
            eng.processBlock(nullptr, nullptr, pL, pR, 256, m, true, 120.0, static_cast<double>(blk) * 0.01);

        uiThread.join();
        check(validSnapshots.load() == 40 && validExports.load() == 4,
              "Concurrent RT audio + TripleBuffer UI snapshots + exportArrangementMidi succeed cleanly");
    }
}

#if !defined(_WIN32)
namespace
{
std::atomic<int> gTestSigSysCount{ 0 };
void testSigSysHandler(int) noexcept
{
    gTestSigSysCount.fetch_add(1, std::memory_order_relaxed);
}
} // namespace

void testCrashLogPosixSemantics()
{
    // Point HOME to an isolated temp directory before first install() so test crash
    // records never touch the user's real ~/.config/Dusk Audio/crash.log.
    const char* origHome = std::getenv("HOME");
    const std::string savedHome = origHome ? std::string(origHome) : std::string();
    const auto tmpHome = std::filesystem::temp_directory_path() / "groovemind_test_crashlog_home";
    std::error_code ec;
    std::filesystem::remove_all(tmpHome, ec);
    std::filesystem::create_directories(tmpHome, ec);
    ::setenv("HOME", tmpHome.c_str(), 1);

    struct sigaction savedSys{};
    ::sigaction(SIGSYS, nullptr, &savedSys);

    // 1. SA_RESTART omitted on host handler -> CrashLog MUST NOT force SA_RESTART.
    {
        struct sigaction hostAct{};
        hostAct.sa_handler = &testSigSysHandler;
        sigemptyset(&hostAct.sa_mask);
        hostAct.sa_flags = 0; // Explicitly NO SA_RESTART
        ::sigaction(SIGSYS, &hostAct, nullptr);

        DuskCrashLog::install("GrooveMindTest", "0.2.0");
        struct sigaction cur{};
        ::sigaction(SIGSYS, nullptr, &cur);
        check((cur.sa_flags & SA_RESTART) == 0,
              "CrashLog preserves omitted SA_RESTART flag on host signal handler");
        DuskCrashLog::uninstall("GrooveMindTest", "0.2.0");
    }

    // 2. SA_RESTART set on host handler -> CrashLog MUST preserve SA_RESTART.
    {
        struct sigaction hostAct{};
        hostAct.sa_handler = &testSigSysHandler;
        sigemptyset(&hostAct.sa_mask);
        hostAct.sa_flags = SA_RESTART;
        ::sigaction(SIGSYS, &hostAct, nullptr);

        DuskCrashLog::install("GrooveMindTest", "0.2.0");
        struct sigaction cur{};
        ::sigaction(SIGSYS, nullptr, &cur);
        check((cur.sa_flags & SA_RESTART) != 0,
              "CrashLog preserves host SA_RESTART flag when set");
        DuskCrashLog::uninstall("GrooveMindTest", "0.2.0");
    }

    // 3. SA_RESETHAND one-shot host handler: fires once, and uninstall() restores SIG_DFL.
    {
        gTestSigSysCount.store(0, std::memory_order_relaxed);
        struct sigaction hostAct{};
        hostAct.sa_handler = &testSigSysHandler;
        sigemptyset(&hostAct.sa_mask);
        hostAct.sa_flags = SA_RESETHAND;
        ::sigaction(SIGSYS, &hostAct, nullptr);

        DuskCrashLog::install("GrooveMindTest", "0.2.0");
        ::raise(SIGSYS);
        check(gTestSigSysCount.load(std::memory_order_relaxed) == 1,
              "CrashLog chains once to SA_RESETHAND host handler");

        DuskCrashLog::uninstall("GrooveMindTest", "0.2.0");
        struct sigaction afterUninstall{};
        ::sigaction(SIGSYS, nullptr, &afterUninstall);
        check(afterUninstall.sa_handler == SIG_DFL,
              "CrashLog uninstall() restores SIG_DFL after a SA_RESETHAND handler has fired");
    }

    ::sigaction(SIGSYS, &savedSys, nullptr);
    if (!savedHome.empty())
        ::setenv("HOME", savedHome.c_str(), 1);
    std::filesystem::remove_all(tmpHome, ec);
}
#endif

} // namespace

int main()
{
    std::cout << "Running GrooveMind v0.2.0 Core Test Suite...\n";
    testProceduralStylesAndDrummers();
    testLimbSimulatorPlayabilityAndConflictArbitration();
    testRealTimeFillGenerator();
    testFeelEnginePocketPushPullAndSwing();
    testArrangerLiveLoopAndMidiExportRoundTrip();
    testLimbBarEditorAndMidiControllerMap();
    testMiniPakExpansionAndSfzRoundRobinSampler();
    testDuskStudioInstalledSfzDiscovery();
    testEightBusDrumMixer();
    testDrumMixerSoftKneeContinuity();
    testAudioAnalyzerChunkScaledSmoothing();
    testTransientDetectorSampleRateInvariance();
    testGrooveExtractorBarOriginStability();
    testTempoTrackerSub200msAndPhaseOffset();
    testSfzAsyncSampleRateResyncAndPersistedPath();
    testEngineArrangerLoudnessLiveLoopAndPostSolveMute();
    testEndToEndRealTimeZeroAllocation();
#if !defined(_WIN32)
    testCrashLogPosixSemantics();
#endif

    if (gFailures == 0)
    {
        std::cout << "GrooveMindCoreTest (v0.2.0): ALL 18 TEST SUITES PASSED\n";
        return 0;
    }
    std::cerr << "GrooveMindCoreTest: " << gFailures << " FAILURE(S)\n";
    return 1;
}
