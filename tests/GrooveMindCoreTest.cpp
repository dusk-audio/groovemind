// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// GrooveMindCoreTest.cpp — Comprehensive unit, SFZ, 8-bus mixer, playability,
// MIDI export, expansion, and RT zero-allocation tests for GrooveMind v0.3.0.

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
#include <limits>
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
bool writeTestWav(const std::filesystem::path& path, float freqHz, float durationSec = 0.12f, int sr = 48000, float decay = 22.0f)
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
        const float env = std::exp(-t * decay);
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

    check(styles.count() == kNumStyles, "Every style name has a built-in style model");
    check(drummers.count() == kNumDrummers, "Every drummer name has a built-in drummer model");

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
                  "Every composed procedural bar satisfies nominal 4-limb playability");
            check(LimbSimulator::verifyPlayablePerformed(b0, drummers.get(d), ctx.bpm),
                  "Every composed procedural bar satisfies performed-clock 4-limb playability");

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
        check(LimbSimulator::verifyPlayablePerformed(bar, drummers.get(3), ctx.bpm),
              "Generated fill bar remains strictly 4-limb playable on performed clock");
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

void testSessionDrummerZeroAllocation()
{
    DrummerEngine engine;
    const int ballad = engine.styles().findById("brush_ballad"), train = engine.styles().findById("brush_train");
    check(ballad >= 0 && train >= 0, "There are styles for brushes");
    engine.prepare(48000.0, 512);
    engine.setParameter(PARAM_FILL_AMOUNT, 1.0f);
    engine.setParameter(PARAM_FILL_COMPLEXITY, 1.0f);
    engine.setParameter(PARAM_COMPLEXITY, 1.0f);

    std::array<std::array<float, 512>, kNumMixerBuses> oL{}, oR{};
    float* pL[kNumMixerBuses];
    float* pR[kNumMixerBuses];
    for (size_t b = 0; b < kNumMixerBuses; ++b)
    {
        pL[b] = oL[b].data();
        pR[b] = oR[b].data();
    }
    MidiEventBuffer midiOut;
    int noteOns = 0;

    gUnexpectedAllocCount.store(0, std::memory_order_relaxed);
    gForbidAlloc.store(true, std::memory_order_release);
    for (int blk = 0; blk < 900; ++blk)
    {
        // What a player or an automation lane may do while the drummer plays.
        switch (blk)
        {
            case 100: engine.setParameter(PARAM_PERCUSSION, 3.0f); engine.setParameter(PARAM_SWING, 0.6f); break;
            case 200: engine.setParameter(PARAM_REGENERATE, 1.0f); engine.setParameter(PARAM_TIMEKEEPER, 2.0f); break;
            case 300: engine.setParameter(PARAM_TEMPO_FEEL, 2.0f); engine.setParameter(PARAM_KICK_SNARE_PATTERN, 4.0f); break;
            case 400: engine.setManualBars(2); engine.setManualStep(false, 3, true); engine.setManualStep(true, 20, true); break;
            case 401: engine.setParameter(PARAM_MANUAL_PATTERN, 1.0f); break;
            case 500: engine.setParameter(PARAM_ARRANGER_ENABLED, 1.0f); engine.triggerManualFill(); break;
            case 600: engine.setParameter(PARAM_LIVELOOP_ENABLED, 1.0f); break;
            case 650: engine.setParameter(PARAM_LIVELOOP_ENABLED, 0.0f); engine.setParameter(PARAM_ARRANGER_ENABLED, 0.0f); break;
            case 660: engine.setParameter(PARAM_BRUSHES, 2.0f); engine.setParameter(PARAM_SWIRL, 0.8f); break;
            case 700: engine.setParameter(PARAM_STYLE, static_cast<float>(ballad)); break;
            case 750: engine.handleIncomingMidiNote(pieceToMidiNote(DrumPiece::BrushSwirl), 90, 100); break;
            case 780: engine.handleIncomingMidiNote(pieceToMidiNote(DrumPiece::BrushSwirl), 0, 200); break;
            case 800: engine.setParameter(PARAM_STYLE, static_cast<float>(train)); break;
            default: break;
        }
        engine.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, true, 180.0, blk * 512 * 180.0 / (60.0 * 48000.0));
        for (int i = 0; i < midiOut.size(); ++i)
            noteOns += (midiOut[i].data[0] & 0xF0u) == 0x90u && midiOut[i].data[2] > 0 ? 1 : 0;
    }
    gForbidAlloc.store(false, std::memory_order_release);

    check(gUnexpectedAllocCount.load(std::memory_order_relaxed) == 0, "Session player allocates nothing on the audio thread");
    check(noteOns > 100, "Session player keeps playing through live changes"); // seven bars
}

// ---------------------------------------------------------------------------
// Brushes
// ---------------------------------------------------------------------------
void testBrushKit()
{
    constexpr double kRate   = 48000.0;
    constexpr int    kFrames = 480;
    std::array<std::array<float, kFrames>, kNumMixerBuses> l{}, r{};
    std::array<float, kFrames> swirlL{}, swirlR{};
    float* pL[kNumMixerBuses];
    float* pR[kNumMixerBuses];
    for (size_t b = 0; b < kNumMixerBuses; ++b)
    {
        pL[b] = l[b].data();
        pR[b] = r[b].data();
    }
    BrushKit kit;
    kit.prepare(kRate);
    auto render = [&]() {
        for (size_t b = 0; b < kNumMixerBuses; ++b)
        {
            l[b].fill(0.0f);
            r[b].fill(0.0f);
        }
        swirlL.fill(0.0f);
        swirlR.fill(0.0f);
        kit.render(pL, pR, swirlL.data(), swirlR.data(), kFrames);
    };
    auto energy = [](const auto& x) {
        double sum = 0.0;
        for (const float v : x)
            sum += static_cast<double>(v) * static_cast<double>(v);
        return sum;
    };

    // 1. The hand goes round with the beat, at any tempo and while the tempo changes. Every circle
    //    takes it from one side to the other and back: over many of them that adds up only where
    //    the clock of the circles is the song's.
    const SwirlSpan always{ -1.0, 1.0e6, 0.8f };
    auto sway = [&](double bpm, double glide, double turnBeats) {
        double beat = 0.0, along = 0.0, across = 0.0, total = 0.0;
        for (int block = 0; block < 6000; ++block) // a minute
        {
            const double step = (bpm + glide * beat) / (60.0 * kRate);
            kit.setSwirl(&always, 1, beat, step, 0.0f);
            render();
            for (size_t n = 0; n < kFrames; ++n)
            {
                const double phase = (beat + static_cast<double>(n) * step) / turnBeats * 2.0 * 3.14159265358979;
                const double a = swirlL[n], b = swirlR[n];
                along  += (b * b - a * a) * std::cos(phase);
                across += (b * b - a * a) * std::sin(phase);
                total  += a * a + b * b;
            }
            beat += kFrames * step;
        }
        return std::pair{ along / total, across / total };
    };
    for (const double bpm : { 60.0, 84.0, 100.0, 133.0, 160.0, 180.0, 220.0 })
    {
        kit.reset();
        const double turn = bpm < 200.0 ? 2.0 : 4.0;
        check(swirlTurnBeats(bpm) == turn, "A circle takes two beats, only at racing tempos four");
        const auto [along, across] = sway(bpm, 0.0, turn);
        check(along > 0.05 && std::abs(across) < 0.02, ("The swirl turns with the beat at " + std::to_string(static_cast<int>(bpm)) + " BPM").c_str());
    }
    {
        kit.reset();
        const auto [along, across] = sway(100.0, 0.4, 2.0);
        check(along > 0.05 && std::abs(across) < 0.02, "The swirl stays with the beat while the tempo rises");
        const auto [other, side] = sway(100.0, 0.0, 3.0);
        check(std::abs(other) < 0.02 && std::abs(side) < 0.02, "It does not turn at any other rate");
    }

    // 2. It keeps its level, starts and ends where it is told to and is silent otherwise.
    {
        kit.reset();
        const double step = 100.0 / (60.0 * kRate);
        const SwirlSpan bar{ 4.0, 8.0, 0.8f };
        double softest = 1e9, loudest = 0.0, before = 0.0, after = 0.0;
        for (int block = 0; block < 800; ++block) // 13.3 beats
        {
            const double beat = block * kFrames * step;
            kit.setSwirl(&bar, 1, beat, step, 0.0f);
            double sum = 0.0;
            render();
            sum = energy(swirlL) + energy(swirlR);
            if (beat + kFrames * step <= 4.0)
                before += sum;
            else if (beat > 4.3 && beat < 7.9)
            {
                softest = std::min(softest, sum);
                loudest = std::max(loudest, sum);
            }
            else if (beat > 8.8)
                after += sum;
        }
        check(before == 0.0 && after < 1e-6 * loudest && !kit.isSounding(), "A swirl sounds only while it is asked for");
        check(softest > 0.12 * loudest, "The level of a swirl hardly moves");
    }

    // 3. Every drum plays on its own bus, on time, and louder when it is hit harder.
    for (int p = 0; p < kNumDrumPieces; ++p)
    {
        const auto piece = static_cast<DrumPiece>(p);
        if (!BrushKit::plays(piece))
            continue;
        const std::string name = getPieceInfo(piece).name;
        double last = 0.0;
        for (const float velocity : { 0.1f, 0.3f, 0.5f, 0.8f, 1.0f })
        {
            kit.reset();
            kit.setSwirl(nullptr, 0, 0.0, 0.0, 0.0f);
            kit.strike(piece, velocity, false, 0, 0.0f, 0.0f, 100);
            render();
            const auto own = static_cast<size_t>(pieceToMixerBus(piece));
            check(std::all_of(l[own].begin(), l[own].begin() + 100, [](float v) { return v == 0.0f; }), (name + " waits for its moment").c_str());
            for (size_t b = 0; b < kNumMixerBuses; ++b)
                check(b == own || energy(l[b]) + energy(r[b]) == 0.0, (name + " stays on its own bus").c_str());
            double sum = 0.0;
            for (int block = 0; block < 20; ++block)
            {
                sum += energy(l[own]) + energy(r[own]);
                render();
            }
            check(sum > 1.2 * last, (name + " gets louder with velocity").c_str());
            last = sum;
        }
    }
    for (const auto piece : { DrumPiece::Kick, DrumPiece::Snare, DrumPiece::HiHatPedal, DrumPiece::Ride, DrumPiece::Crash1, DrumPiece::TomFloor })
        check(BrushKit::plays(piece), "The brush kit has the drums a brush player uses");

    // 4. The foot shuts a hat that still rings, and every sound comes to an end.
    {
        auto ringing = [&](bool shut) {
            kit.reset();
            kit.strike(DrumPiece::HiHatOpen, 0.8f, false, 0, 0.0f, 0.0f, 0);
            for (int block = 0; block < 20; ++block)
                render();
            if (shut)
                kit.strike(DrumPiece::HiHatPedal, 0.02f, false, 0, 0.0f, 0.0f, 0);
            for (int block = 0; block < 10; ++block)
                render();
            return energy(l[BUS_HIHAT]);
        };
        check(ringing(true) < 0.05 * ringing(false), "The foot shuts an open hat");
        for (int i = 0; i < 100; ++i) // more than there are voices
            kit.strike(DrumPiece::Snare, 0.5f, (i & 1) != 0, i, 0.0f, 0.0f, i);
        kit.sweep(0.8f, 0.4f, 0.0f, 0);
        for (int block = 0; block < 300; ++block)
            render();
        check(kit.activeVoices() == 0 && !kit.isSounding(), "Every stroke comes to an end");
    }
}

// Sweeps and swirls are the plug-in's own in every kit; everything else is the kit's.
void testBrushesInSfzKits()
{
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    const auto tmpDir = std::filesystem::temp_directory_path() / "groovemind_test_brush_kits";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir / "Country Brushes", ec);
    std::filesystem::create_directories(tmpDir / "Sticks", ec);
    auto writeKit = [&](const std::filesystem::path& file, const std::string& text) {
        for (const char* sample : { "kick 1.wav", "tap 1.wav", "hat 1.wav", "tom 1.wav" })
            check(writeTestWav(tmpDir / file.parent_path() / sample, 220.0f, 0.10f), "Write brush kit sample");
        std::ofstream ofs(tmpDir / file);
        ofs << text;
        return tmpDir / file;
    };
    const std::string snareAt = "<global> loop_mode=one_shot\n<region> lokey=36 hikey=36 sample=kick 1.wav\n<region> lokey=38 hikey=38 volume=";
    const std::string others  = " sample=tap 1.wav\n<region> lokey=42 hikey=42 sample=hat 1.wav\n<region> lokey=41 hikey=41 sample=tom 1.wav\n";
    const auto brushes = writeKit(std::filesystem::path("Country Brushes") / "kit.sfz", snareAt + "0" + others);
    const auto quiet   = writeKit(std::filesystem::path("Sticks") / "quiet.sfz", snareAt + "-10" + others);
    const auto loud    = writeKit(std::filesystem::path("Sticks") / "loud.sfz", snareAt + "0" + others);
    const auto unheard = writeKit(std::filesystem::path("Sticks") / "unheard.sfz", "<region> key=36 sample=gone.wav\n<region> key=38 sample=gone too.wav\n");

    constexpr int kFrames = 512;
    std::array<std::array<float, kFrames>, kNumMixerBuses> l{}, r{};
    float* pL[kNumMixerBuses];
    float* pR[kNumMixerBuses];
    for (size_t b = 0; b < kNumMixerBuses; ++b)
    {
        pL[b] = l[b].data();
        pR[b] = r[b].data();
    }
    auto energy = [&](SfzDrumSampler& sampler, int blocks) {
        double sum = 0.0;
        for (int block = 0; block < blocks; ++block)
        {
            sampler.renderBlock(pL, pR, kFrames);
            for (size_t b = 0; b < BUS_ROOM; ++b)
                for (size_t n = 0; n < kFrames; ++n)
                    sum += static_cast<double>(l[b][n]) * static_cast<double>(l[b][n]);
        }
        return sum;
    };

    // 1. Drums a kit does not have are played on the ones that come closest.
    {
        SfzDrumSampler sampler;
        sampler.prepare(48000.0, kFrames);
        check(sampler.loadSfzFileSync(brushes, KitKeymap::GM), "A kit with spaces in its sample names loads");
        for (const auto piece : { DrumPiece::Kick, DrumPiece::Snare, DrumPiece::SnareRimshot, DrumPiece::HiHatClosed, DrumPiece::HiHatPedal,
                                  DrumPiece::HiHatOpen, DrumPiece::Ride, DrumPiece::TomHigh, DrumPiece::TomFloor })
        {
            sampler.reset();
            sampler.triggerHit(piece, 0.8f, Limb::RightHand, 0);
            check(energy(sampler, 8) > 1e-3, (std::string("A small kit still answers to ") + getPieceInfo(piece).name).c_str());
        }
        sampler.reset();
        sampler.triggerHit(DrumPiece::AuxPerc, 0.8f, Limb::RightHand, 0);
        check(energy(sampler, 8) < 1e-9, "But nothing stands in for percussion");
        check(sampler.isBrushKit() && sampler.getTelemetry().brushKit, "A kit from a folder of brushes is a brush kit");
        check(sampler.loadSfzFileSync(loud, KitKeymap::GM) && !sampler.isBrushKit(), "Any other is not");
    }

    // 2. However loud a kit was recorded, its snare plays at one level, and swirls sit under that.
    {
        auto levelsOf = [&](const std::filesystem::path& file) {
            SfzDrumSampler sampler;
            sampler.prepare(48000.0, kFrames);
            check(sampler.loadSfzFileSync(file, KitKeymap::GM), "Kit loads");
            sampler.triggerHit(DrumPiece::Snare, 0.66f, Limb::RightHand, 0);
            const double snare = energy(sampler, 28);
            sampler.reset();
            const SwirlSpan span{ -1.0, 100.0, 0.8f };
            sampler.setSwirl(&span, 1, 0.0, 100.0 / (60.0 * 48000.0));
            return std::make_pair(snare, energy(sampler, 60));
        };
        const auto fromLoud = levelsOf(loud), fromQuiet = levelsOf(quiet);
        check(std::abs(10.0 * std::log10(fromLoud.first / fromQuiet.first)) < 0.5, "Kits 10 dB apart play equally loud");
        check(fromLoud.second > 1e-6 && std::abs(10.0 * std::log10(fromLoud.second / fromQuiet.second)) < 0.5, "And so do the swirls in them");
    }

    // 3. A kit whose samples are all missing says so and leaves the old one in place.
    {
        SfzDrumSampler sampler;
        sampler.prepare(48000.0, kFrames);
        check(sampler.loadSfzFileSync(loud, KitKeymap::GM), "Kit loads");
        std::string error;
        check(!sampler.loadSfzFileSync(unheard, KitKeymap::GM, &error) && error.find("samples") != std::string::npos
                  && sampler.getTelemetry().kitPath == loud.u8string(), "A kit without its samples is refused");
    }
    std::filesystem::remove_all(tmpDir, ec);
#endif
}

// Two microphones hear every stroke of GrooveMind's own kits. A soft stroke must not take its own
// close microphone for an older stroke that has rung long enough, see tools/make_drum_kits.py.
void testStrokesEnd()
{
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    const auto tmpDir = std::filesystem::temp_directory_path() / "groovemind_test_strokes";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    check(writeTestWav(tmpDir / "close.wav", 110.0f, 0.40f) && writeTestWav(tmpDir / "room.wav", 110.0f, 0.40f), "Write drum samples");
    const auto file = tmpDir / "kit.sfz";
    {
        std::ofstream ofs(file);
        ofs << "<master> key=36 loop_mode=one_shot note_polyphony=2 off_mode=time off_time=0.1\n"
               "<region> output=1 sample=close.wav\n<region> output=6 group=100 sample=room.wav\n";
    }

    constexpr int kFrames = 512;
    std::array<std::array<float, kFrames>, kNumMixerBuses> l{}, r{};
    float* pL[kNumMixerBuses];
    float* pR[kNumMixerBuses];
    for (size_t b = 0; b < kNumMixerBuses; ++b)
    {
        pL[b] = l[b].data();
        pR[b] = r[b].data();
    }
    SfzDrumSampler sampler;
    sampler.prepare(48000.0, kFrames);
    check(sampler.loadSfzFileSync(file, KitKeymap::GM), "Kit with two microphones loads");
    for (int round = 0; round < 12; ++round)
    {
        for (const float velocity : { 0.9f, 0.8f, 0.5f, 0.4f })
        {
            sampler.triggerHit(DrumPiece::Kick, velocity, Limb::RightFoot, 40 + 37 * round);
            for (int block = 0; block < 6; ++block)
                sampler.renderBlock(pL, pR, kFrames);
        }
    }
    check(sampler.getTelemetry().activeVoices > 0, "The last strokes still ring");
    for (int block = 0; block < 60; ++block)
        sampler.renderBlock(pL, pR, kFrames);
    check(sampler.getTelemetry().activeVoices == 0, ("Every stroke of a kit comes to an end, "
              + std::to_string(sampler.getTelemetry().activeVoices) + " voices do not").c_str());
    std::filesystem::remove_all(tmpDir, ec);
#endif
}

// Kits come from anywhere. Neither a controller that does not exist nor a damaged recording may end the
// host or silence the other drums. Up to `ae27c099`, dusk-fizz ended the program at both.
void testFaultyKits()
{
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    const auto tmpDir = std::filesystem::temp_directory_path() / "groovemind_test_faulty_kits";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    check(writeTestWav(tmpDir / "kick.wav", 110.0f, 0.20f) && writeTestWav(tmpDir / "snare.wav", 220.0f, 0.20f), "Write drum samples");
    {
        // As 32-bit float, with the values that are no numbers right at the start and further on
        std::vector<float> samples(9600);
        for (size_t i = 0; i < samples.size(); ++i)
            samples[i] = 0.5f * std::sin(0.03f * static_cast<float>(i));
        samples[10] = samples[5000] = std::numeric_limits<float>::quiet_NaN();
        samples[20] = samples[6000] = std::numeric_limits<float>::infinity();
        const uint32_t bytes = static_cast<uint32_t>(samples.size() * sizeof(float));
        const uint32_t riff[] = { 36 + bytes }, format[] = { 16, 3 | (1 << 16), 48000, 48000 * 4, 4 | (32 << 16) };
        std::ofstream ofs(tmpDir / "damaged.wav", std::ios::binary);
        ofs.write("RIFF", 4).write(reinterpret_cast<const char*>(riff), sizeof riff).write("WAVEfmt ", 8);
        ofs.write(reinterpret_cast<const char*>(format), sizeof format).write("data", 4);
        ofs.write(reinterpret_cast<const char*>(&bytes), sizeof bytes).write(reinterpret_cast<const char*>(samples.data()), bytes);
        check(ofs.good(), "Write a damaged sample");
    }

    constexpr int kFrames = 512;
    std::array<std::array<float, kFrames>, kNumMixerBuses> l{}, r{};
    float* pL[kNumMixerBuses];
    float* pR[kNumMixerBuses];
    for (size_t b = 0; b < kNumMixerBuses; ++b)
    {
        pL[b] = l[b].data();
        pR[b] = r[b].data();
    }
    // How loud a hit is, or -1 if something in it is no number
    const auto play = [&](SfzDrumSampler& sampler, DrumPiece piece) {
        double energy = 0.0;
        bool   valid  = true;
        sampler.triggerHit(piece, 0.8f, Limb::RightHand, 0);
        for (int block = 0; block < 30; ++block)
        {
            sampler.renderBlock(pL, pR, kFrames);
            for (size_t b = 0; b < kNumMixerBuses; ++b)
                for (size_t n = 0; n < kFrames; ++n)
                {
                    valid = valid && std::isfinite(l[b][n]) && std::isfinite(r[b][n]);
                    energy += static_cast<double>(l[b][n] * l[b][n] + r[b][n] * r[b][n]);
                }
        }
        return valid ? energy : -1.0;
    };
    const auto writeKit = [&](const std::string& control, const std::string& kick, const char* snare) {
        std::ofstream(tmpDir / "kit.sfz") << control << "<region> key=36 loop_mode=one_shot sample=kick.wav" << kick
                                          << "\n<region> key=38 loop_mode=one_shot sample=" << snare << "\n";
        return tmpDir / "kit.sfz";
    };

    const std::pair<const char*, const char*> kits[] = {
        { "<control> set_cc512=64\n", "" }, { "<control> set_hdcc512=0.5\n", "" }, { "<control> label_cc512=Room\n", "" },
        { "", " delay_oncc512=1" }, { "", " offset_oncc512=100" }, { "", " end_oncc512=100" },
        { "", " lfo1_freq=1 lfo1_pitch=5 lfo1_delay_oncc512=1" },
    };
    for (const auto& [control, kick] : kits)
    {
        SfzDrumSampler sampler;
        sampler.prepare(48000.0, kFrames);
        check(sampler.loadSfzFileSync(writeKit(control, kick, "snare.wav"), KitKeymap::GM) && play(sampler, DrumPiece::Kick) > 0.0,
              (std::string("A kit with a controller that does not exist plays: ") + control + kick).c_str());
    }

    SfzDrumSampler sampler;
    sampler.prepare(48000.0, kFrames);
    check(sampler.loadSfzFileSync(writeKit("", "", "damaged.wav"), KitKeymap::GM), "A kit with a damaged recording loads");
    const double before = play(sampler, DrumPiece::Kick);
    check(before > 0.0, "Its other drums have a level");
    sampler.reset(); // Or the room would still ring from the kick
    check(play(sampler, DrumPiece::Snare) > 0.0, "What is left of the damaged one is heard");
    const double after = play(sampler, DrumPiece::Kick);
    check(after > 0.5 * before && after < 2.0 * before, "And the others play on as before");
    std::filesystem::remove_all(tmpDir, ec);
#endif
}

// GrooveMind's own kits: who plays on which, and that they are there when they are needed.
void testStockKits()
{
    const StyleLibrary   styles;
    const DrummerLibrary drummers;
    const auto style   = [&](const char* id) { return std::pair<uint32_t, float>{ PARAM_STYLE, static_cast<float>(styles.findById(id)) }; };
    const auto drummer = [&](const char* id) { return std::pair<uint32_t, float>{ PARAM_DRUMMER, static_cast<float>(drummers.findById(id)) }; };
    const auto kit     = [](int k) { return std::pair<uint32_t, float>{ PARAM_KIT, static_cast<float>(k) }; };
    const std::pair<uint32_t, float> sticks{ PARAM_BRUSHES, 1.0f }, brushes{ PARAM_BRUSHES, 2.0f };

    // 1. The rule. No kit has to be installed for it.
    {
        const auto kitFor = [](std::initializer_list<std::pair<uint32_t, float>> settings) {
            auto engine = std::make_unique<DrummerEngine>();
            for (const auto& [param, value] : settings)
                engine->setParameter(param, value);
            return engine->stockKitInUse();
        };
        for (int d = 0; d < drummers.count(); ++d)
        {
            const auto& player = drummers.get(d);
            check(player.kit != KIT_OF_THE_DRUMMER && !stockKit(player.kit).brushes && stockKit(player.brushKit).brushes,
                  (player.name + " has a kit for sticks and one for brushes").c_str());
        }
        check(kitFor({ drummer("sam") }) == KIT_ROAD && kitFor({ drummer("riley") }) == KIT_WAREHOUSE, "Drummers bring their own kits");
        check(kitFor({ drummer("sam"), brushes }) == KIT_TRAIN_BRUSHES, "And another one when they play with brushes");
        check(kitFor({ drummer("sam"), style("hiphop") }) == KIT_DUSTY, "Some styles need their own");
        check(kitFor({ drummer("sam"), style("hiphop"), brushes }) == KIT_TRAIN_BRUSHES, "Unless it is for sticks and brushes are asked for");
        check(kitFor({ drummer("sam"), style("brush_ballad") }) == KIT_SOFT_BRUSHES, "Brush styles pick the brushes too");
        check(kitFor({ drummer("sam"), style("brush_ballad"), sticks }) == KIT_ROAD, "Or leave it to the drummer if sticks are asked for");
        check(kitFor({ drummer("sam"), style("hiphop"), kit(KIT_JAZZ) }) == KIT_JAZZ, "A kit that was chosen goes before all that");
    }

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    using namespace std::chrono_literals;
    const auto tmpDir = std::filesystem::temp_directory_path() / "groovemind_test_stock_kits";
    const auto kits   = tmpDir / "Drums.gmpak" / "Kits";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(kits, ec);
    const auto writeKit = [](const std::filesystem::path& file, float freqHz) {
        const auto wav = file.stem().u8string() + ".wav";
        check(writeTestWav(file.parent_path() / wav, freqHz, 2.0f, 48000, 2.0f), "Write kit sample");
        std::ofstream(file) << "<global> loop_mode=one_shot\n<region> key=36 sample=" << wav << "\n<region> key=38 sample=" << wav << "\n";
        return file;
    };
    writeKit(kits / "Studio_Maple.sfz", 200.0f);
    writeKit(kits / "Open_Road.sfz", 150.0f);
    writeKit(kits / "Soft_Brushes.sfz", 300.0f);
    writeKit(kits / "Somebody_Elses.sfz", 400.0f);
    const auto own = writeKit(tmpDir / "own.sfz", 500.0f);
    std::filesystem::create_directories(tmpDir / "elsewhere", ec);
    writeKit(tmpDir / "elsewhere" / "Dusty_Breaks.sfz", 450.0f);
    std::ofstream(kits / "Warehouse.sfz") << "#include \"../../elsewhere/regions.sfz\"\n";
    std::ofstream(tmpDir / "elsewhere" / "regions.sfz") << "<region> key=36 sample=Studio_Maple.wav\n<region> key=38 sample=Studio_Maple.wav\n";
    std::ofstream(kits / "Jazz_Club.sfz") << "#include \"Studio_Maple.sfz\"\n";
    std::ofstream(tmpDir / "Drums.gmpak" / "manifest.json")
        << "{\"id\":\"" << kStockKitPackId << "\",\"name\":\"Drums\",\"kits\":[\"Kits/Warehouse.sfz\",\"Kits/Jazz_Club.sfz\",\"../elsewhere/Dusty_Breaks.sfz\",\"Kits/Studio_Maple.sfz\","
        << "{\"name\":\"Open Road\",\"sfz\":\"Kits/Open_Road.sfz\"},\"Kits/Soft_Brushes.sfz\",\"Kits/Somebody_Elses.sfz\"]}";

    constexpr int kFrames = 512;
    std::array<std::array<float, kFrames>, kNumMixerBuses> l{}, r{};
    float* pL[kNumMixerBuses];
    float* pR[kNumMixerBuses];
    for (size_t b = 0; b < kNumMixerBuses; ++b)
    {
        pL[b] = l[b].data();
        pR[b] = r[b].data();
    }
    MidiEventBuffer midi;
    auto  engine  = std::make_unique<DrummerEngine>();
    auto& sampler = engine->sampler();
    engine->prepare(48000.0, kFrames);
    const auto set     = [&](std::pair<uint32_t, float> p) { engine->setParameter(p.first, p.second); };
    const auto render  = [&] { midi.clear(); engine->processBlock(nullptr, nullptr, pL, pR, kFrames, midi, false, 120.0, 0.0); };
    const auto playing = [&] { return sampler.getTelemetry().stockKit; };

    // 2. The pack is recognised, and its kits are not mixed up with the user's.
    check(engine->scanExpansions(tmpDir) == 1 && engine->expansions().loadedPaks().front().kitsAdded == 5, "The pack of kits is found");
    check(engine->expansions().stockKits()[KIT_DUSTY].empty(), "A kit that is not in the pack is none of GrooveMind's own");
    check(std::none_of(engine->expansions().kits().begin(), engine->expansions().kits().end(),
                       [](const DiscoveredSfzKit& k) { return k.sfzPath.filename() == "Open_Road.sfz"; }), "Its kits are not listed twice");
    std::this_thread::sleep_for(60ms);
    check(playing() == -1 && !sampler.getTelemetry().loadingInProgress, "No kit is loaded before anybody plays");
    check(engine->settleKit(10s) && playing() == KIT_STUDIO, "The drummer's kit is there once the plug-in is active");
    check(sampler.getPersistedKitPath().empty() && !sampler.hasOwnKit(), "A project does not name it as an SFZ kit");

    // 3. While playing, the kit follows the drummer, and the old one's last notes fade.
    {
        sampler.triggerHit(DrumPiece::Kick, 0.9f, Limb::RightHand, 0);
        std::vector<float> heard;
        size_t swapped = 0;
        for (int block = 0; block < 400 && (swapped == 0 || heard.size() < swapped + 10 * kFrames); ++block)
        {
            if (block == 4)
                set(drummer("sam"));
            const auto due = std::chrono::steady_clock::now() + std::chrono::microseconds(1000000 * kFrames / 48000);
            render();
            if (swapped == 0 && playing() == KIT_ROAD)
                swapped = heard.size();
            heard.insert(heard.end(), l[BUS_KICK].begin(), l[BUS_KICK].end());
            std::this_thread::sleep_until(due);
        }
        check(swapped > 0, "Another drummer brings another kit while the host plays");
        if (swapped > 2 * kFrames)
        {
            float before = 0.0f, after = 0.0f, jump = 0.0f, end = 0.0f;
            for (size_t n = swapped - 2 * kFrames; n < swapped - kFrames; ++n)
                before = std::max(before, std::abs(heard[n]));
            for (size_t n = swapped - kFrames; n < heard.size(); ++n)
                jump = std::max(jump, std::abs(heard[n] - heard[n - 1]));
            for (size_t n = swapped + kFrames; n < swapped + 2 * kFrames; ++n)
                after = std::max(after, std::abs(heard[n]));
            for (size_t n = heard.size() - kFrames; n < heard.size(); ++n)
                end = std::max(end, std::abs(heard[n]));
            check(before > 0.01f && after > 0.05f * before && end < 1e-4f, "The last notes of the old kit fade out");
            check(jump < 0.1f * before, "Without a click");
        }
    }

    // 4. In a bounce nothing is late: the block after a change already has the new kit.
    for (int block = 0; block < 100; ++block)
        render();
    set(kit(KIT_SOFT_BRUSHES));
    render();
    check(playing() == KIT_SOFT_BRUSHES, "A bounce waits for its kit");
    check(engine->prefersBrushes(0, 0), "A brush kit that was chosen brings the brushes along");
    set(kit(KIT_OF_THE_DRUMMER));
    set(style("brush_ballad"));
    check(engine->settleKit(10s) && playing() == KIT_SOFT_BRUSHES, "So does a brush style");
    set(style("rock"));
    check(!engine->prefersBrushes(styles.findById("rock"), drummers.findById("sam")) && engine->settleKit(10s) && playing() == KIT_ROAD,
          "And they are gone with it");

    // 5. What is not installed is played by the built-in kit.
    set(kit(KIT_CLUB));
    check(engine->settleKit(10s) && !sampler.getTelemetry().sfzLoaded && sampler.getTelemetry().lastError.empty(), "The built-in kit stands in for a missing one");
    set(kit(KIT_STUDIO));
    check(engine->settleKit(10s) && playing() == KIT_STUDIO, "Others still load after that");

    set(kit(KIT_JAZZ));
    check(engine->settleKit(10s) && playing() == KIT_JAZZ, "A kit may be made of several files of its pack");
    set(kit(KIT_WAREHOUSE));
    check(engine->settleKit(10s) && !sampler.getTelemetry().sfzLoaded && !sampler.getTelemetry().lastError.empty(), "But of no others");
    check(sampler.loadSfzFileSync(kits / "Warehouse.sfz"), "Whoever chooses such a file gets it");
    sampler.unloadSfzKit();
    set(kit(KIT_STUDIO));
    check(engine->settleKit(10s) && playing() == KIT_STUDIO, "And the drummer's kits go on after that");

    // 6. The user's own SFZ kit goes before all of them, and only while there is one.
    sampler.loadSfzFileAsync(own);
    check(engine->settleKit(10s) && sampler.hasOwnKit() && playing() == -1 && sampler.getTelemetry().kitPath == own.u8string(), "An SFZ kit replaces the drummer's");
    set(drummer("alex"));
    set(kit(KIT_ROAD));
    check(engine->settleKit(10s) && sampler.getTelemetry().kitPath == own.u8string(), "And stays when the drummer changes");
    sampler.unloadSfzKit();
    check(engine->settleKit(10s) && playing() == KIT_ROAD && sampler.getPersistedKitPath().empty(), "Without it the drummer's kit is back");
    const auto lost = tmpDir / "lost.sfz";
    sampler.restoreKitPath(lost);
    check(engine->settleKit(10s) && playing() == KIT_ROAD && sampler.getPersistedKitPath() == lost.u8string(),
          "Where a project's SFZ kit is missing, the drummer's kit plays, and the project keeps its path");

    std::filesystem::remove_all(tmpDir, ec);
#endif
}

// Kits change from two threads at once while the audio goes on: nobody waits for ever, and nothing is
// freed that still sounds.
void testKitsChangeFromManySides()
{
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    const auto tmpDir = std::filesystem::temp_directory_path() / "groovemind_test_kit_crowd";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    const std::filesystem::path kits[] = { tmpDir / "one.sfz", tmpDir / "two.sfz" };
    for (int k = 0; k < 2; ++k)
    {
        const std::string wav = k == 0 ? "one.wav" : "two.wav";
        check(writeTestWav(tmpDir / wav, 200.0f + 100.0f * static_cast<float>(k), 0.5f, 48000), "Write kit sample");
        std::ofstream(kits[k]) << "<global> loop_mode=one_shot\n<region> key=36 sample=" << wav << "\n<region> key=38 sample=" << wav << "\n";
    }

    SfzDrumSampler sampler;
    sampler.prepare(48000.0, 256);
    std::atomic<bool> done{ false };
    std::atomic<int>  loaded{ 0 };
    bool finite = true;
    std::thread audio([&] {
        std::array<std::array<float, 256>, kNumMixerBuses> l{}, r{};
        float* pL[kNumMixerBuses];
        float* pR[kNumMixerBuses];
        for (size_t b = 0; b < kNumMixerBuses; ++b)
        {
            pL[b] = l[b].data();
            pR[b] = r[b].data();
        }
        for (int block = 0; !done.load(); ++block)
        {
            if (block % 8 == 0)
                sampler.triggerHit(DrumPiece::Kick, 0.9f, Limb::RightFoot, 0);
            sampler.renderBlock(pL, pR, 256);
            for (const float x : l[BUS_KICK])
                finite = finite && std::isfinite(x);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    std::vector<std::thread> crowd;
    for (int who = 0; who < 2; ++who)
        crowd.emplace_back([&, who] {
            for (int i = 0; i < 12; ++i)
            {
                loaded += sampler.loadSfzFileSync(kits[(i + who) % 2]) ? 1 : 0;
                if (i % 4 == 3)
                    sampler.unloadSfzKit();
            }
        });
    for (auto& t : crowd)
        t.join();
    done = true;
    audio.join();
    check(finite && loaded.load() == 24, "Every kit is loaded in the end");
    std::filesystem::remove_all(tmpDir, ec);
#endif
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
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    check(sampler.getPersistedKitPath() == sfzPath.u8string(),
          "Persisted kit path matches loaded kit after async completion");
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

    // 2. SA_RESTART & sa_mask set on host handler -> CrashLog MUST preserve both.
    {
        struct sigaction hostAct{};
        hostAct.sa_handler = &testSigSysHandler;
        sigemptyset(&hostAct.sa_mask);
        sigaddset(&hostAct.sa_mask, SIGUSR1);
        hostAct.sa_flags = SA_RESTART;
        ::sigaction(SIGSYS, &hostAct, nullptr);

        DuskCrashLog::install("GrooveMindTest", "0.2.0");
        struct sigaction cur{};
        ::sigaction(SIGSYS, nullptr, &cur);
        check((cur.sa_flags & SA_RESTART) != 0,
              "CrashLog preserves host SA_RESTART flag when set");
        check(sigismember(&cur.sa_mask, SIGUSR1) == 1,
              "CrashLog preserves host sa_mask additional blocked signals (SIGUSR1)");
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
        struct sigaction told{};
        ::sigaction(SIGSYS, nullptr, &told);

        DuskCrashLog::install("GrooveMindTest", "0.2.0");
        // macOS leaves SA_RESETHAND out when it is asked for a handler, so install() cannot see it there
        // (KNOWN LIMITS in CrashLog.hpp). What the crash log does with the flag is tested all the same.
        if ((told.sa_flags & SA_RESETHAND) == 0)
            check(DuskCrashLog::detail::publishPreviousAction(DuskCrashLog::detail::signalSlot(SIGSYS), hostAct),
                  "The crash log takes a one-shot host handler");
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

void testPr1PlayabilityAndCompositionFixes()
{
    StyleLibrary styles;
    DrummerLibrary drummers;
    FeelEngine feel;
    GrooveComposer composer;

    // 1. (#5, #12) Opposing user nudges (+25 ms / -25 ms on Alex RF Kicks @ 120 BPM)
    //    must preserve performed-clock playability without breaking the zero-nudge case.
    {
        const auto& alex = drummers.get(0);
        CompositionContext ctx{};
        ctx.styleIndex = 0; ctx.drummerIndex = 0; ctx.bpm = 120.0;
        ctx.enableGrooveLayer = false; ctx.enableAccentLayer = false; ctx.enableFillLayer = false;

        UserBarEditSet nudged{};
        UserLimbEdit k4{}; k4.step = 4; k4.limb = Limb::RightFoot; k4.piece = DrumPiece::Kick;
        k4.velocity = 0.9f; k4.timingOffsetMs = +25.0f; k4.addHit = true; k4.active = true;
        UserLimbEdit k5{}; k5.step = 5; k5.limb = Limb::RightFoot; k5.piece = DrumPiece::Kick;
        k5.velocity = 0.9f; k5.timingOffsetMs = -25.0f; k5.addHit = true; k5.active = true;
        nudged.upsert(k4); nudged.upsert(k5);

        ComposedBar bar{};
        composer.composeBar(ctx, styles, drummers, feel, &nudged, bar);
        check(bar.count == 2 && LimbSimulator::verifyPlayablePerformed(bar, alex, 120.0),
              "FeelEngine preserves 4-limb performed playability under opposing user timing nudges");
    }

    // 2. (#7) Disabled families must emit ZERO fill hits across all styles/vocabularies.
    {
        CompositionContext ctx{};
        ctx.fillActive = true; ctx.fillLengthBeats = 4; ctx.fillIntensity = 1.0f;
        ctx.familyEnabled = { false, false, false, false, false };
        for (int s = 0; s < styles.count(); ++s)
        {
            ctx.styleIndex = s;
            ComposedBar bar{};
            composer.composeBar(ctx, styles, drummers, feel, nullptr, bar);
            check(bar.count == 0, "Disabled drum families emit zero events even during active fills");
        }
    }

    // 3. (#8) Muting RightHand on open-handed drummer Casey must NOT delete Casey's LH hi-hat.
    {
        int caseyIdx = -1;
        for (int d = 0; d < drummers.count(); ++d)
            if (drummers.get(d).openHandedGroove) { caseyIdx = d; break; }
        check(caseyIdx >= 0, "Open-handed drummer exists for resolved-limb mute test");
        if (caseyIdx >= 0)
        {
            CompositionContext ctx{};
            ctx.styleIndex = 0; ctx.drummerIndex = caseyIdx; ctx.bpm = 120.0;
            ComposedBar base{};
            composer.composeBar(ctx, styles, drummers, feel, nullptr, base);
            bool baseHasLhHatAt2 = false;
            for (int i = 0; i < base.count; ++i)
                if (base.events[static_cast<size_t>(i)].stepIndex == 2
                    && base.events[static_cast<size_t>(i)].limb == Limb::LeftHand
                    && pieceToFamily(base.events[static_cast<size_t>(i)].piece) == DrumFamily::HiHat)
                    baseHasLhHatAt2 = true;

            UserBarEditSet muteRh{};
            UserLimbEdit m{}; m.step = 2; m.limb = Limb::RightHand; m.muteProcedural = true; m.active = true;
            muteRh.upsert(m);
            ComposedBar after{};
            composer.composeBar(ctx, styles, drummers, feel, &muteRh, after);
            bool afterHasLhHatAt2 = false;
            for (int i = 0; i < after.count; ++i)
                if (after.events[static_cast<size_t>(i)].stepIndex == 2
                    && after.events[static_cast<size_t>(i)].limb == Limb::LeftHand
                    && pieceToFamily(after.events[static_cast<size_t>(i)].piece) == DrumFamily::HiHat)
                    afterHasLhHatAt2 = true;
            check(!baseHasLhHatAt2 || afterHasLhHatAt2,
                  "Muting RightHand preserves open-handed drummer's resolved LeftHand hi-hat");
        }
    }

    // 4. (#10) Layer priority UserEdit > Groove across the stroke-conflict interval (Alex @ 155 BPM).
    {
        CompositionContext ctx{};
        ctx.styleIndex = 0; ctx.drummerIndex = 0; ctx.bpm = 155.0;
        UserBarEditSet edits{};
        UserLimbEdit uk{}; uk.step = 1; uk.limb = Limb::RightFoot; uk.piece = DrumPiece::Kick;
        uk.velocity = 0.92f; uk.addHit = true; uk.active = true;
        edits.upsert(uk);

        ComposedBar bar{};
        composer.composeBar(ctx, styles, drummers, feel, &edits, bar);
        bool sawUserKickAt1 = false;
        bool sawGrooveKickAt0 = false;
        for (int i = 0; i < bar.count; ++i)
        {
            const auto& ev = bar.events[static_cast<size_t>(i)];
            if (ev.stepIndex == 1 && ev.piece == DrumPiece::Kick && ev.layer == EventLayer::UserEdit)
                sawUserKickAt1 = true;
            if (ev.stepIndex == 0 && ev.piece == DrumPiece::Kick && ev.layer == EventLayer::Groove)
                sawGrooveKickAt0 = true;
        }
        check(sawUserKickAt1 && !sawGrooveKickAt0,
              "LimbSimulator gives UserEdit priority over Groove across stroke-rate conflict interval");
    }

    // 5. (#11) Cross-bar limb boundary prevents RF Kick at bar0:step15 + bar1:step0 @ 155 BPM.
    {
        const auto& alex = drummers.get(0);
        CompositionContext ctx{};
        ctx.styleIndex = 0; ctx.drummerIndex = 0; ctx.bpm = 155.0;
        ctx.enableGrooveLayer = false; ctx.enableAccentLayer = false; ctx.enableFillLayer = false;

        UserBarEditSet e0{};
        UserLimbEdit k15{}; k15.step = 15; k15.limb = Limb::RightFoot; k15.piece = DrumPiece::Kick;
        k15.velocity = 0.9f; k15.addHit = true; k15.active = true;
        e0.upsert(k15);
        ComposedBar bar0{};
        composer.composeBar(ctx, styles, drummers, feel, &e0, bar0);
        const auto boundary = LimbSimulator::extractTerminalState(bar0, alex, 155.0, true);

        UserBarEditSet e1{};
        UserLimbEdit k0{}; k0.step = 0; k0.limb = Limb::RightFoot; k0.piece = DrumPiece::Kick;
        k0.velocity = 0.9f; k0.addHit = true; k0.active = true;
        e1.upsert(k0);
        ComposedBar bar1{};
        composer.composeBar(ctx, styles, drummers, feel, &e1, bar1, &boundary);
        check(bar1.count == 0 && LimbSimulator::verifyPlayablePerformed(bar1, alex, 155.0, &boundary),
              "Cross-bar LimbBoundaryState enforces foot stroke-rate limit across barline");
    }

    // 6. (#15) Post-repetition-fill crash fires on the final bar of a 5-bar part.
    {
        SongArranger arr;
        while (arr.partCount() > 1) arr.removePart(arr.partCount() - 1);
        SongPart p{};
        p.sectionIndex = 1; p.bars = 5; p.transitionFill = false; p.repetitionFillEvery = 4;
        arr.part(0) = p;
        const auto d3 = arr.evaluateBar(3);
        const auto d4 = arr.evaluateBar(4);
        check(d3.triggerFill && d4.crashOnDownbeat,
              "SongArranger triggers post-repetition downbeat crash on final bar of 5-bar part");
    }

    // 7. (#16) LiveLoop playback indexes relative to capture originBar.
    {
        LiveLoopBuffer ll;
        ll.clear();
        ll.setLengthBars(2);
        ll.setOriginBar(5);
        ComposedBar b5{}, b6{};
        b5.barIndex = 5; b6.barIndex = 6;
        ll.storeBar(0, b5);
        ll.storeBar(1, b6);
        ll.setActive(true);
        check(ll.getBarForPlayback(5).barIndex == 5 && ll.getBarForPlayback(6).barIndex == 6,
              "LiveLoopBuffer indexes playback relative to capture origin bar");
    }

    // 8. (#1, #3, #4, #22) Expansion override clear, LiveLoop edit playability, in-block note-off, rolling LiveLoop.
    {
        DrummerEngine eng;
        eng.prepare(48000.0, 4096);

        // #1: Clear expansion override when reselecting the stored built-in parameter value (0).
        EngineCommand expCmd{};
        expCmd.kind = EngineCommandKind::SetExpansionStyleIndex;
        expCmd.a = 5;
        eng.postCommand(expCmd);
        std::array<std::vector<float>, kNumMixerBuses> oL, oR;
        float* pL[kNumMixerBuses]; float* pR[kNumMixerBuses];
        for (int b = 0; b < kNumMixerBuses; ++b)
        {
            oL[static_cast<size_t>(b)].assign(4096, 0.0f);
            oR[static_cast<size_t>(b)].assign(4096, 0.0f);
            pL[b] = oL[static_cast<size_t>(b)].data();
            pR[b] = oR[static_cast<size_t>(b)].data();
        }
        MidiEventBuffer midiOut;
        eng.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, false, 120.0, 0.0);
        check(eng.getTelemetry().styleIndex == 5, "Expansion style override activates");
        expCmd.a = -1; // as the editor does: the same built-in value alone could be a host repeating it
        eng.postCommand(expCmd);
        eng.setParameter(PARAM_STYLE, 0.0f);
        eng.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, false, 120.0, 0.0);
        check(eng.getTelemetry().styleIndex == 0,
              "Reselecting stored built-in Style clears expansion style override");

        // #4: 4096-sample block @ 48 kHz (85 ms > 50 ms gate) must emit note-off in same block!
        eng.processBlock(nullptr, nullptr, pL, pR, 4096, midiOut, true, 120.0, 0.0);
        bool sawNoteOn0 = false, sawInBlockNoteOff = false;
        for (int i = 0; i < midiOut.size(); ++i)
        {
            const uint8_t st = midiOut[i].data[0] & 0xF0u;
            if (st == 0x90u && midiOut[i].data[2] > 0 && midiOut[i].sampleOffset < 512)
                sawNoteOn0 = true;
            if (st == 0x80u && midiOut[i].sampleOffset >= 2300 && midiOut[i].sampleOffset < 4096)
                sawInBlockNoteOff = true;
        }
        check(sawNoteOn0 && sawInBlockNoteOff,
              "DrummerEngine emits MIDI note-off inside current block when duration fits within block");

        // #22: Rolling background capture refreshes to bars 4 & 5 before LiveLoop is enabled.
        DrummerEngine engRoll;
        engRoll.prepare(48000.0, 512);
        for (int bar = 0; bar <= 5; ++bar)
            engRoll.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, true, 120.0, static_cast<double>(bar) * 4.0);
        engRoll.setParameter(PARAM_LIVELOOP_ENABLED, 1.0f);
        engRoll.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, true, 120.0, 24.0); // bar 6 -> replays slot 0 (bar 4)
        const auto r0 = engRoll.getDisplayBarSnapshot();
        engRoll.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, true, 120.0, 28.0); // bar 7 -> replays slot 1 (bar 5)
        const auto r1 = engRoll.getDisplayBarSnapshot();
        check(r0.barIndex == 4 && r1.barIndex == 5,
              "Rolling background LiveLoop captures most recent bars (4 & 5) rather than stale early bars");

        // #3: LiveLoop edits at 300 BPM run through LimbSimulator playability check.
        EngineCommand ed0{}; ed0.kind = EngineCommandKind::UpsertLimbEdit;
        ed0.limbEdit.step = 0; ed0.limbEdit.limb = Limb::RightFoot; ed0.limbEdit.piece = DrumPiece::Kick;
        ed0.limbEdit.velocity = 0.9f; ed0.limbEdit.addHit = true; ed0.limbEdit.active = true;
        EngineCommand ed1 = ed0; ed1.limbEdit.step = 1;
        engRoll.postCommand(ed0);
        engRoll.postCommand(ed1);
        engRoll.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, true, 300.0, 32.0);
        const auto llEdited = engRoll.getDisplayBarSnapshot();
        check(LimbSimulator::verifyPlayablePerformed(llEdited, engRoll.drummers().get(0), 300.0),
              "User edits overlaid onto a frozen LiveLoop pass 4-limb playability validation");
    }

    // 9. Same-bar recomposition (parameter change mid-bar) retains the incoming
    //    cross-bar limb boundary instead of dropping it.
    {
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
        EngineCommand lyr{}; lyr.kind = EngineCommandKind::SetLayerFlags; lyr.a = 0;
        EngineCommand fv{};  fv.kind  = EngineCommandKind::SetPowerVariation; fv.f0 = 0.0f;
        eng.postCommand(lyr);
        eng.postCommand(fv);
        eng.setParameter(PARAM_HUMANIZE, 0.0f);
        eng.setParameter(PARAM_GROOVE, 0.0f);
        eng.setParameter(PARAM_PUSH_PULL, 0.0f);
        eng.setParameter(PARAM_SWING, 0.0f);

        MidiEventBuffer midiOut;
        EngineCommand e15{}; e15.kind = EngineCommandKind::UpsertLimbEdit;
        e15.limbEdit.step = 15; e15.limbEdit.limb = Limb::RightFoot; e15.limbEdit.piece = DrumPiece::Kick;
        e15.limbEdit.velocity = 0.9f; e15.limbEdit.addHit = true; e15.limbEdit.active = true;
        EngineCommand e0 = e15; e0.limbEdit.step = 0;
        eng.postCommand(e15);
        eng.postCommand(e0);

        // Advance host PPQ continuously across bar 0 into bar 1 so the engine sees
        // sequential bars (a jump would be treated as a host seek and reset limbs).
        const double sr = 48000.0;
        const double beatsPerBlock = 512.0 * 155.0 / (60.0 * sr);
        double ppq = 0.0;
        while (ppq < 4.0)
        {
            eng.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, true, 155.0, ppq);
            ppq += beatsPerBlock;
        }
        // At least one block into bar 1.
        eng.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, true, 155.0, ppq);
        ppq += beatsPerBlock;
        const auto firstBar1 = eng.getDisplayBarSnapshot();
        bool earlyKickBefore = false;
        for (int i = 0; i < firstBar1.count; ++i)
        {
            const auto& ev = firstBar1.events[static_cast<size_t>(i)];
            if (ev.stepIndex == 0 && ev.piece == DrumPiece::Kick)
                earlyKickBefore = true;
        }

        eng.setParameter(PARAM_COMPLEXITY, 0.7f); // forces same-bar recomposition
        eng.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, true, 155.0, ppq);
        const auto secondBar1 = eng.getDisplayBarSnapshot();
        bool earlyKickAfter = false;
        for (int i = 0; i < secondBar1.count; ++i)
        {
            const auto& ev = secondBar1.events[static_cast<size_t>(i)];
            if (ev.stepIndex == 0 && ev.piece == DrumPiece::Kick)
                earlyKickAfter = true;
        }
        check(!earlyKickBefore && !earlyKickAfter,
              "Same-bar recomposition retains the incoming cross-bar limb boundary");
    }

    // 10. A newer UserEdit for the same step+limb replaces the frozen UserEdit
    //     already stored inside a captured LiveLoop.
    {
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
        MidiEventBuffer midiOut;
        EngineCommand lyr{}; lyr.kind = EngineCommandKind::SetLayerFlags; lyr.a = 0;
        EngineCommand ed{}; ed.kind = EngineCommandKind::UpsertLimbEdit;
        ed.limbEdit.step = 4; ed.limbEdit.limb = Limb::RightHand; ed.limbEdit.piece = DrumPiece::Snare;
        ed.limbEdit.velocity = 0.9f; ed.limbEdit.addHit = true; ed.limbEdit.active = true;
        EngineCommand cap{}; cap.kind = EngineCommandKind::CaptureLiveLoop;
        eng.postCommand(lyr);
        eng.postCommand(ed);
        eng.postCommand(cap);
        eng.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, false, 120.0, 0.0);

        // Replace the captured right-hand snare at step 4 with a high tom.
        EngineCommand ed2 = ed;
        ed2.limbEdit.piece = DrumPiece::TomHigh;
        eng.postCommand(ed2);
        eng.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, false, 120.0, 0.0);
        const auto bar = eng.getDisplayBarSnapshot();
        bool sawSnare4 = false, sawTom4 = false;
        for (int i = 0; i < bar.count; ++i)
        {
            const auto& ev = bar.events[static_cast<size_t>(i)];
            if (ev.stepIndex == 4 && ev.limb == Limb::RightHand && ev.layer == EventLayer::UserEdit)
            {
                if (ev.piece == DrumPiece::Snare) sawSnare4 = true;
                if (ev.piece == DrumPiece::TomHigh) sawTom4 = true;
            }
        }
        check(sawTom4 && !sawSnare4,
              "Newer UserEdit replaces the frozen LiveLoop UserEdit at the same step+limb");
    }

    auto hasHit = [](const ComposedBar& bar, int step, DrumPiece piece, Limb limb) {
        for (int i = 0; i < bar.count; ++i)
        {
            const auto& ev = bar.events[static_cast<size_t>(i)];
            if (ev.stepIndex == step && ev.piece == piece && ev.limb == limb)
                return true;
        }
        return false;
    };
    auto hitEdit = [](int step, Limb limb, DrumPiece piece) {
        UserLimbEdit ed{};
        ed.step = static_cast<uint8_t>(step); ed.limb = limb; ed.piece = piece;
        ed.velocity = 0.9f; ed.addHit = true; ed.active = true;
        return ed;
    };
    auto muteEdit = [](int step, Limb limb) {
        UserLimbEdit ed{};
        ed.step = static_cast<uint8_t>(step); ed.limb = limb;
        ed.muteProcedural = true; ed.active = true;
        return ed;
    };

    // 11. A user hit replaces the procedural hit that resolves to its lane, also without
    //     muteProcedural, and a silenced hit keeps no other playable hit out of the bar.
    {
        StyleModel plain{};
        plain.id = "lane_test"; plain.name = "Lane Test";
        plain.primaryOstinatoPiece = plain.chorusOstinatoPiece = DrumPiece::HiHatClosed;
        plain.softSnarePiece = DrumPiece::Snare;

        CompositionContext ctx{};
        ctx.drummerIndex = 0; // Alex: right-handed, not open-handed
        ctx.enableAccentLayer = false; ctx.enableFillLayer = false;
        auto compose = [&](const StyleModel& style, double bpm, std::initializer_list<UserLimbEdit> list) {
            check(styles.addStyle(style), "Lane test style is added");
            ctx.styleIndex = styles.count() - 1;
            ctx.bpm = bpm;
            UserBarEditSet edits{};
            for (const auto& ed : list)
                edits.upsert(ed);
            ComposedBar bar{};
            composer.composeBar(ctx, styles, drummers, feel, &edits, bar);
            return bar;
        };

        // Backbeat (LH snare + RH hat) on step 4 and a lone hat on step 10.
        StyleModel beat = plain;
        beat.snareWeights[4] = beat.ostinatoWeights[4] = beat.ostinatoWeights[10] = 1.0f;
        const auto replaced = compose(beat, 120.0, { hitEdit(4, Limb::LeftHand, DrumPiece::TomHigh),
                                                     hitEdit(10, Limb::RightHand, DrumPiece::Crash2) });
        check(replaced.count == 3
              && hasHit(replaced, 4, DrumPiece::TomHigh, Limb::LeftHand)
              && hasHit(replaced, 4, DrumPiece::HiHatClosed, Limb::RightHand)
              && hasHit(replaced, 10, DrumPiece::Crash2, Limb::RightHand),
              "User hit replaces the procedural hit on its lane instead of pushing it to the other hand");

        // The snare on step 4 follows one on step 3, so it resolves to the right hand.
        StyleModel doubles = plain;
        doubles.snareWeights[3] = doubles.snareWeights[4] = 1.0f;
        check(hasHit(compose(doubles, 120.0, {}), 4, DrumPiece::Snare, Limb::RightHand),
              "Second snare of a fast double resolves to the right hand");
        const auto movedHit = compose(doubles, 120.0, { hitEdit(4, Limb::RightHand, DrumPiece::TomMid) });
        check(movedHit.count == 2
              && hasHit(movedHit, 3, DrumPiece::Snare, Limb::LeftHand)
              && hasHit(movedHit, 4, DrumPiece::TomMid, Limb::RightHand),
              "User hit replaces a procedural hit by the hand it resolved to, not its provisional one");

        // At 155 BPM Alex cannot play kicks on adjacent 16ths, so step 0 wins over step 1.
        StyleModel kicks = plain;
        kicks.kickWeights[0] = kicks.kickWeights[1] = 1.0f;
        check(!hasHit(compose(kicks, 155.0, {}), 1, DrumPiece::Kick, Limb::RightFoot),
              "Second of two unplayably close kicks is dropped");
        const auto mutedKick = compose(kicks, 155.0, { muteEdit(0, Limb::RightFoot) });
        check(mutedKick.count == 1 && hasHit(mutedKick, 1, DrumPiece::Kick, Limb::RightFoot),
              "Muted kick does not reserve the foot against the next kick");

        StyleModel hats = plain;
        hats.primaryOstinatoPiece = hats.chorusOstinatoPiece = DrumPiece::HiHatOpen;
        hats.ostinatoWeights[0] = hats.footHatWeights[0] = 1.0f;
        const auto mutedHat = compose(hats, 120.0, { muteEdit(0, Limb::RightHand) });
        check(mutedHat.count == 1 && hasHit(mutedHat, 0, DrumPiece::HiHatPedal, Limb::LeftFoot),
              "Muted open hi-hat does not choke the pedal hi-hat on the same step");
    }

    // 12. Muting any single hit removes exactly that hit: all others keep their step and
    //     limb, and whatever may now be added is playable.
    {
        bool exact = true, playable = true;
        CompositionContext ctx{};
        ctx.complexity = 0.85f; ctx.energy = 0.8f; ctx.accentAmount = 1.0f; ctx.bpm = 140.0;
        for (int variant = 0; variant < 12 * drummers.count() * 2; ++variant)
        {
            ctx.styleIndex   = variant % 12;
            ctx.drummerIndex = (variant / 12) % drummers.count();
            ctx.fillActive   = variant >= 12 * drummers.count();
            ctx.barIndex     = variant;
            ComposedBar base{};
            composer.composeBar(ctx, styles, drummers, feel, nullptr, base);
            for (int m = 0; m < base.count; ++m)
            {
                const auto target = base.events[static_cast<size_t>(m)];
                UserBarEditSet edits{};
                edits.upsert(muteEdit(target.stepIndex, target.limb));
                ComposedBar bar{};
                composer.composeBar(ctx, styles, drummers, feel, &edits, bar);
                for (int i = 0; i < base.count; ++i)
                {
                    const auto& ev = base.events[static_cast<size_t>(i)];
                    exact = exact && hasHit(bar, ev.stepIndex, ev.piece, ev.limb) == (i != m);
                }
                playable = playable && LimbSimulator::verifyPlayable(bar, drummers.get(ctx.drummerIndex), ctx.bpm);
            }
        }
        check(exact, "Muting one procedural hit leaves every other hit on its step and limb");
        check(playable, "Bars with a muted hit stay playable");
    }

    // 13. Edits on a frozen LiveLoop act on the hands its hits were captured with.
    {
        ComposedBar frozen{};
        auto addHit = [&](DrumPiece piece, Limb limb, EventLayer layer) {
            DrumEvent ev{};
            ev.piece = piece; ev.limb = limb; ev.layer = layer;
            frozen.add(ev);
        };
        // The crash took the right hand, so the hi-hat was captured on the left.
        addHit(DrumPiece::Crash2, Limb::RightHand, EventLayer::Accent);
        addHit(DrumPiece::HiHatClosed, Limb::LeftHand, EventLayer::Groove);
        addHit(DrumPiece::TomMid, Limb::RightHand, EventLayer::UserEdit);
        UserBarEditSet edits{};
        edits.upsert(hitEdit(0, Limb::RightHand, DrumPiece::TomMid));
        ComposedBar solved{};
        LimbSimulator{}.solve(frozen, drummers.get(0), 120.0, solved, nullptr, &edits, true);
        check(solved.count == 2
              && hasHit(solved, 0, DrumPiece::TomMid, Limb::RightHand)
              && hasHit(solved, 0, DrumPiece::HiHatClosed, Limb::LeftHand),
              "Solving a frozen bar again keeps the hands its hits were captured with");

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
        MidiEventBuffer midiOut;
        EngineCommand cap{}; cap.kind = EngineCommandKind::CaptureLiveLoop;
        eng.postCommand(cap);
        eng.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, false, 120.0, 0.0);
        const auto loop = eng.getDisplayBarSnapshot();
        int target = -1;
        for (int i = 0; i < loop.count && target < 0; ++i)
        {
            const auto& ev = loop.events[static_cast<size_t>(i)];
            if (ev.limb == Limb::LeftHand && pieceToFamily(ev.piece) == DrumFamily::Snare
                && hasHit(loop, ev.stepIndex, DrumPiece::HiHatClosed, Limb::RightHand))
                target = i;
        }
        check(target >= 0, "Captured LiveLoop holds a backbeat with snare and hi-hat");
        if (target >= 0)
        {
            const auto snare = loop.events[static_cast<size_t>(target)];
            EngineCommand ed{}; ed.kind = EngineCommandKind::UpsertLimbEdit;
            ed.limbEdit = hitEdit(snare.stepIndex, Limb::LeftHand, DrumPiece::TomHigh);
            eng.postCommand(ed);
            eng.processBlock(nullptr, nullptr, pL, pR, 512, midiOut, false, 120.0, 0.0);
            const auto edited = eng.getDisplayBarSnapshot();
            check(hasHit(edited, snare.stepIndex, DrumPiece::TomHigh, Limb::LeftHand)
                  && hasHit(edited, snare.stepIndex, DrumPiece::HiHatClosed, Limb::RightHand)
                  && !hasHit(edited, snare.stepIndex, snare.piece, Limb::LeftHand)
                  && !hasHit(edited, snare.stepIndex, snare.piece, Limb::RightHand),
                  "User hit replaces the frozen LiveLoop hit on its lane");
        }
    }
}

void testPr1SfzSecurityRoutingAndKeymapFixes()
{
    const auto tmpDir = std::filesystem::temp_directory_path() / "groovemind_test_pr1_sfz";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);

    // 1. (#32 CWE-400) Cyclic #include must be rejected immediately with limitExceeded.
    const auto cycleSfz = tmpDir / "cycle.sfz";
    {
        std::ofstream ofs(cycleSfz);
        ofs << "#include \"cycle.sfz\"\n<region> key=36 sample=k.wav\n";
    }
    const auto cycPrep = SfzDrumSampler::preprocessDrumSfz(cycleSfz);
    check(cycPrep.limitExceeded, "SFZ preprocessor detects and rejects cyclic #include DoS");
    SfzDrumSampler sampler;
    sampler.prepare(48000.0, 512);
    std::string err;
    check(!sampler.loadSfzFileSync(cycleSfz, KitKeymap::GM, &err),
          "SfzDrumSampler::loadSfzFileSync rejects cyclic #include SFZ cleanly");

    // 2. (#33) Single-line multi-region SFZ injects output= inside each owning <region>.
    const auto inlineSfz = tmpDir / "inline_regions.sfz";
    {
        std::ofstream ofs(inlineSfz);
        ofs << "<region> key=36 sample=k.wav <region> key=38 sample=s.wav\n";
    }
    const auto inPrep = SfzDrumSampler::preprocessDrumSfz(inlineSfz, KitKeymap::GM);
    const size_t posReg2 = inPrep.routedSfzText.find("<region>", 1);
    const size_t posOut1 = inPrep.routedSfzText.find("output=1");
    const size_t posOut2 = inPrep.routedSfzText.find("output=2");
    check(posReg2 != std::string::npos && posOut1 != std::string::npos && posOut2 != std::string::npos
          && posOut1 < posReg2 && posOut2 > posReg2,
          "SFZ preprocessor inserts output= within each <region> boundary on single-line SFZ");

    // 2b. Injected routing must land before a trailing // comment, not inside it.
    const auto commentSfz = tmpDir / "comment_region.sfz";
    {
        std::ofstream ofs(commentSfz);
        ofs << "<region> key=38 sample=s.wav // snare\n";
    }
    const auto cmtPrep = SfzDrumSampler::preprocessDrumSfz(commentSfz, KitKeymap::GM);
    const size_t posCmt = cmtPrep.routedSfzText.find("// snare");
    const size_t posCmtOut = cmtPrep.routedSfzText.find("output=2");
    check(posCmtOut != std::string::npos && (posCmt == std::string::npos || posCmtOut < posCmt),
          "SFZ preprocessor inserts output= before a trailing // comment on a region line");

    // 3. (#25) SMDrums AuxPerc note round-trips cleanly without colliding with Crash1.
    const uint8_t smAuxNote = pieceToMidiNote(DrumPiece::AuxPerc, KitKeymap::SMDrums);
    check(midiNoteToPiece(smAuxNote, KitKeymap::SMDrums) == DrumPiece::AuxPerc,
          "SMDrums AuxPerc MIDI note round-trips to AuxPerc without Crash1 collision");

    // 4. (#26) Relative path starting with mappings/ is filtered as internal mapping subfile.
    check(dusk_sfz::isInternalMappingSubfile("mappings/kick.sfz")
          && dusk_sfz::isInternalMappingSubfile("Programs/mappings/snare.sfz"),
          "DuskSfzLibrary filters leading and nested mappings/ SFZ subfiles");

    // 5. String-form MiniPak kit entries infer their keymap hint from the path
    //    (matching automatic discovery) while explicit manifest keymaps win.
    {
        const auto pakDir = tmpDir / "TestPak.gmpak";
        std::filesystem::create_directories(pakDir / "sm_drums", ec);
        {
            std::ofstream ofs(pakDir / "manifest.json");
            ofs << "{\"id\":\"test.pak\",\"name\":\"Test Pak\",\"kits\":[\"sm_drums/kit.sfz\"]}\n";
        }
        {
            std::ofstream ofs(pakDir / "sm_drums" / "kit.sfz");
            ofs << "<region> key=38 sample=s.wav\n";
        }
        StyleLibrary sl;
        DrummerLibrary dl;
        ExpansionManager em;
        std::string emErr;
        check(em.loadMiniPak(pakDir, sl, dl, &emErr),
              "MiniPak with string-form kit entry loads");
        bool sawSmKeymap = false;
        for (const auto& k : em.kits())
            if (k.sfzPath.filename() == "kit.sfz" && k.keymapHint == KitKeymap::SMDrums)
                sawSmKeymap = true;
        check(sawSmKeymap,
              "String-form MiniPak kit entry infers SM Drums keymap hint from its path");
    }

    // 5b. Keyless <region> blocks inherit key routing from <global> and <group>.
    {
        const auto inheritSfz = tmpDir / "inherited_key.sfz";
        {
            std::ofstream ofs(inheritSfz);
            ofs << "<global> key=38\n<region> sample=s.wav\n<group> key=36\n<region> sample=k.wav\n";
        }
        const auto inhPrep = SfzDrumSampler::preprocessDrumSfz(inheritSfz, KitKeymap::GM);
        const size_t r1 = inhPrep.routedSfzText.find("<region>");
        const size_t r2 = inhPrep.routedSfzText.find("<region>", r1 + 1);
        const size_t o1 = inhPrep.routedSfzText.find("output=2");
        const size_t o2 = inhPrep.routedSfzText.find("output=1", r2);
        check(r1 != std::string::npos && r2 != std::string::npos
              && o1 != std::string::npos && o1 > r1 && o1 < r2
              && o2 != std::string::npos && o2 > r2,
              "SFZ preprocessor routes keyless regions via inherited <global>/<group> keys");
    }

#if !defined(_WIN32)
    // 6. Non-regular include sources (e.g. /dev/zero, which never returns a
    //    newline) are rejected before any unbounded read is attempted.
    {
        const auto devZeroSfz = tmpDir / "devzero.sfz";
        {
            std::ofstream ofs(devZeroSfz);
            ofs << "#include \"/dev/zero\"\n<region> key=36 sample=k.wav\n";
        }
        const auto dzPrep = SfzDrumSampler::preprocessDrumSfz(devZeroSfz);
        check(dzPrep.limitExceeded,
              "SFZ preprocessor rejects non-regular #include sources (/dev/zero)");
    }
#endif

    std::filesystem::remove_all(tmpDir, ec);
}

void testSfzKitSwitchingAndProjectRestore()
{
    // 1. Without an SFZ kit, a restored keymap override applies at once, and a project keeps
    //    naming its own kit when that cannot be loaded.
    const auto missingSfz = std::filesystem::temp_directory_path() / "groovemind_test_offline_drive" / "kit.sfz";
    auto waitForLoad = [](const SfzDrumSampler& sampler) {
        for (int i = 0; i < 2000 && sampler.getTelemetry().loadingInProgress; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        check(!sampler.getTelemetry().loadingInProgress, "Async kit load comes to an end");
    };
    {
        SfzDrumSampler sampler;
        sampler.prepare(48000.0, 256);
        sampler.restoreKeymapOverride(KitKeymap::SMDrums);
        check(sampler.keymap() == KitKeymap::SMDrums && sampler.getPersistedKeymapOverride() == KitKeymap::SMDrums,
              "Built-in kit adopts a restored keymap override at once");
        sampler.restoreKitPath(missingSfz);
        check(sampler.getPersistedKitPath() == missingSfz.u8string(), "Restored kit is persisted while it loads");
        waitForLoad(sampler);
        check(sampler.getPersistedKitPath() == missingSfz.u8string()
              && sampler.getPersistedKeymapOverride() == KitKeymap::SMDrums
              && !sampler.getTelemetry().lastError.empty(),
              "Project keeps naming its own kit and keymap when the kit is unavailable");
        const auto first = sampler.getTelemetry();
        sampler.restoreKitPath(missingSfz);
        waitForLoad(sampler);
        const auto second = sampler.getTelemetry();
        check(second.lastError == first.lastError && second.failedLoads == first.failedLoads + 1, "The same failure twice counts twice");
        sampler.restoreKeymapOverride(KitKeymap::GM);
        check(sampler.keymap() == KitKeymap::GM,
              "Keymap of the built-in kit can be changed while the project's kit is unavailable");
        waitForLoad(sampler);
        sampler.unloadSfzKit();
        check(sampler.getPersistedKitPath().empty() && sampler.getPersistedKeymapOverride() == KitKeymap::GM,
              "Switching to the built-in kit keeps the keymap override");
        check(sampler.getTelemetry().lastError.empty(), "Switching to the built-in kit clears the load error");
    }

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    const auto tmpDir = std::filesystem::temp_directory_path() / "groovemind_test_kit_switch";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    check(writeTestWav(tmpDir / "hit.wav", 440.0f, 0.10f), "Write kit switch test sample");
    auto writeSfz = [&](const char* name, const char* text) {
        std::ofstream ofs(tmpDir / name);
        ofs << text;
        return tmpDir / name;
    };
    // The left crash is note 49 on a GM kit and 56 on an SM Drums kit.
    const auto gmSfz    = writeSfz("gm.sfz", "<global> loop_mode=one_shot\n<region> key=49 sample=hit.wav\n");
    const auto smSfz    = writeSfz("sm.sfz", "<global> loop_mode=one_shot\n<region> key=56 sample=hit.wav\n");
    const auto emptySfz = writeSfz("empty.sfz", "// no regions\n");

    constexpr int kFrames = 256;
    std::array<std::vector<float>, kNumMixerBuses> oL, oR;
    float* pL[kNumMixerBuses]; float* pR[kNumMixerBuses];
    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        oL[static_cast<size_t>(b)].assign(kFrames, 0.0f);
        oR[static_cast<size_t>(b)].assign(kFrames, 0.0f);
        pL[b] = oL[static_cast<size_t>(b)].data();
        pR[b] = oR[static_cast<size_t>(b)].data();
    }
    auto renderCrashPeak = [&](SfzDrumSampler& sampler) {
        sampler.renderBlock(pL, pR, kFrames);
        float peak = 0.0f;
        for (int n = 0; n < kFrames; ++n)
            peak = std::max(peak, std::abs(pL[BUS_OVERHEADS][n]));
        return peak;
    };

    // 2. A rejected switch leaves the playing kit, its keymap and the project state alone.
    {
        SfzDrumSampler sampler;
        sampler.prepare(48000.0, kFrames);
        check(sampler.loadSfzFileSync(gmSfz, KitKeymap::GM), "GM kit loads");
        auto stillOnGmKit = [&]() {
            const auto t = sampler.getTelemetry();
            return t.sfzLoaded && t.kitPath == gmSfz.u8string() && sampler.keymap() == KitKeymap::GM;
        };
        auto persistsGmKit = [&]() {
            return sampler.getPersistedKitPath() == gmSfz.u8string()
                && sampler.getPersistedKeymapOverride() == KitKeymap::GM;
        };
        sampler.loadSfzFileAsync(emptySfz, KitKeymap::SMDrums);
        check(stillOnGmKit(), "Requesting a kit does not touch the playing kit's keymap");
        waitForLoad(sampler);
        check(stillOnGmKit() && persistsGmKit() && !sampler.getTelemetry().lastError.empty(),
              "Rejected kit switch falls back to the active kit and its keymap override");

        // The same holds when the keymap is changed while the switch is still loading.
        sampler.loadSfzFileAsync(emptySfz, KitKeymap::GM);
        sampler.restoreKeymapOverride(KitKeymap::SMDrums);
        waitForLoad(sampler);
        check(stillOnGmKit() && sampler.getPersistedKitPath() == gmSfz.u8string(),
              "Keymap change during a rejected kit switch does not persist the rejected kit");

        // A restore that cannot be loaded cancels the request before it: whatever kit plays
        // once the restore is accepted stays, whether or not a later switch fails as well.
        sampler.loadSfzFileAsync(smSfz, KitKeymap::SMDrums);
        sampler.restoreKitPath(missingSfz);
        const auto playing = sampler.getTelemetry().kitPath;
        waitForLoad(sampler);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        check(sampler.getTelemetry().kitPath == playing && sampler.getPersistedKitPath() == missingSfz.u8string(),
              "Unavailable project kit supersedes the older pending load and stays named");
        sampler.restoreKitPath(missingSfz);
        sampler.loadSfzFileAsync(emptySfz);
        waitForLoad(sampler);
        check(sampler.getPersistedKitPath() == missingSfz.u8string(),
              "Rejected switch does not make a project forget its unavailable kit");

        // A sync load takes over from an async one and must end its loading state, too.
        sampler.loadSfzFileAsync(smSfz, KitKeymap::SMDrums);
        check(sampler.loadSfzFileSync(gmSfz, KitKeymap::GM), "GM kit loads over a pending request");
        check(stillOnGmKit() && persistsGmKit() && !sampler.getTelemetry().loadingInProgress,
              "Superseded async load leaves no loading state behind");
    }

    // 3. Reloading the active kit for a new keymap keeps the old one until it succeeds.
    {
        const auto goneSfz = writeSfz("gone.sfz", "<region> key=49 sample=hit.wav\n");
        SfzDrumSampler sampler;
        sampler.prepare(48000.0, kFrames);
        check(sampler.loadSfzFileSync(goneSfz, KitKeymap::GM), "Kit loads before its file goes away");
        sampler.restoreKeymapOverride(KitKeymap::SMDrums);
        waitForLoad(sampler);
        check(sampler.keymap() == KitKeymap::SMDrums, "Reloaded kit adopts the new keymap override");
        std::filesystem::remove(goneSfz, ec);
        sampler.restoreKeymapOverride(KitKeymap::GM);
        check(sampler.keymap() == KitKeymap::SMDrums, "Keymap stays in force while the kit reloads");
        waitForLoad(sampler);
        check(sampler.keymap() == KitKeymap::SMDrums && sampler.getTelemetry().sfzLoaded,
              "Keymap stays in force when the kit cannot be reloaded");
    }

    // 4. Loading state belongs to the newest request, whenever an older one completes.
    {
        SfzDrumSampler sampler;
        sampler.prepare(48000.0, kFrames);
        bool consistent = true;
        for (int i = 0; i < 150; ++i)
        {
            const auto& kit = (i & 1) ? gmSfz : smSfz;
            sampler.loadSfzFileAsync(kit, (i & 1) ? KitKeymap::GM : KitKeymap::SMDrums);
            const auto t = sampler.getTelemetry();
            consistent = consistent && (t.loadingInProgress || t.kitPath == kit.u8string())
                                    && sampler.getPersistedKitPath() == kit.u8string();
            std::this_thread::sleep_for(std::chrono::microseconds((i * 37) % 900));
        }
        waitForLoad(sampler);
        check(consistent && sampler.getTelemetry().kitPath == gmSfz.u8string(),
              "Completion of an older load never clears the loading state of a newer request");

        // Going back to the built-in kit cancels a load under way for good.
        bool staysBuiltIn = true;
        for (int i = 0; i < 10; ++i)
        {
            sampler.loadSfzFileAsync(gmSfz, KitKeymap::GM);
            std::this_thread::sleep_for(std::chrono::microseconds(i * 90));
            sampler.restoreKitPath({});
            std::this_thread::sleep_for(std::chrono::milliseconds(20)); // the older load ends meanwhile
            const auto t = sampler.getTelemetry();
            staysBuiltIn = staysBuiltIn && !t.sfzLoaded && !t.loadingInProgress && t.kitPath.empty()
                                        && sampler.getPersistedKitPath().empty();
        }
        check(staysBuiltIn, "Older load completing after an empty path was restored changes nothing");
    }

    // 5. Hits triggered before a swap are played by the kit that takes over, with its keymap.
    {
        SfzDrumSampler sampler;
        sampler.prepare(48000.0, kFrames);
        auto survives = [&](const auto& swapKit) {
            sampler.reset();
            sampler.triggerHit(DrumPiece::Crash1, 0.9f, Limb::LeftHand, 0);
            swapKit();
            return renderCrashPeak(sampler) > 0.01f;
        };
        check(survives([&] { sampler.loadSfzFileSync(gmSfz, KitKeymap::GM); }),
              "Hit survives a swap from the built-in kit to an SFZ kit");
        check(survives([&] { sampler.loadSfzFileSync(smSfz, KitKeymap::SMDrums); }),
              "Hit survives a swap between SFZ kits with different keymaps");
        check(survives([&] { sampler.restoreKitPath({}); }) && !sampler.getTelemetry().sfzLoaded,
              "Hit survives a swap from an SFZ kit to the built-in kit, which an empty path restores");
    }

    // 6. Swapping kits while audio runs costs no block and no hit.
    {
        SfzDrumSampler sampler;
        sampler.prepare(48000.0, kFrames);
        std::atomic<bool> swapping{ true };
        std::thread swapper([&]() {
            for (int i = 0; i < 90; ++i)
            {
                if (i % 3 == 0)      sampler.loadSfzFileSync(gmSfz, KitKeymap::GM);
                else if (i % 3 == 1) sampler.loadSfzFileSync(smSfz, KitKeymap::SMDrums);
                else                 sampler.unloadSfzKit();
            }
            swapping.store(false);
        });
        int blocks = 0, silent = 0;
        while (swapping.load() || blocks < 100)
        {
            sampler.reset(); // nothing that still rings may cover up a lost hit
            sampler.triggerHit(DrumPiece::Crash1, 0.9f, Limb::LeftHand, 0);
            // Leave the hit waiting for a moment, so that most swaps find one in the queue.
            std::this_thread::sleep_for(std::chrono::microseconds(100));
            if (renderCrashPeak(sampler) < 0.01f)
                ++silent;
            ++blocks;
        }
        swapper.join();
        check(silent == 0, "Every hit sounds in its own block while kits are being swapped");
    }

    std::filesystem::remove_all(tmpDir, ec);
#endif
}

void testPr1MidiExportAndWorkstationStatePersistence()
{
    // 1. (#13) End-of-Track delta reaches full exported bar timeline end (including trailing empty bars).
    {
        ComposedBar b0{}, b1{};
        b0.barLengthBeats = 4.0; b1.barLengthBeats = 4.0;
        DrumEvent hit{};
        hit.beatPosition = 0.0; hit.playedBeat = 0.0;
        hit.piece = DrumPiece::Kick; hit.limb = Limb::RightFoot; hit.velocity = 0.9f;
        b0.add(hit);
        const auto smf = MidiFileWriter::buildSmfFromBars({ b0, b1 }, 120.0, KitKeymap::GM, "EOT Test");

        // Parse MTrk delta-time sum up to 0xFF 0x2F 0x00 (End of Track).
        size_t pos = 14 + 8; // skip MThd(14) + MTrk header(8)
        uint32_t totalTicks = 0;
        bool foundEot = false;
        while (pos < smf.size())
        {
            uint32_t delta = 0;
            while (pos < smf.size())
            {
                const uint8_t byte = smf[pos++];
                delta = (delta << 7) | (byte & 0x7Fu);
                if ((byte & 0x80u) == 0) break;
            }
            totalTicks += delta;
            if (pos >= smf.size()) break;
            const uint8_t st = smf[pos++];
            if (st == 0xFF)
            {
                if (pos + 1 >= smf.size()) break;
                const uint8_t metaType = smf[pos++];
                uint32_t len = 0;
                while (pos < smf.size())
                {
                    const uint8_t b = smf[pos++];
                    len = (len << 7) | (b & 0x7Fu);
                    if ((b & 0x80u) == 0) break;
                }
                if (metaType == 0x2F) { foundEot = true; break; }
                pos += len;
            }
            else if ((st & 0xF0u) == 0x90u || (st & 0xF0u) == 0x80u)
            {
                pos += 2;
            }
        }
        check(foundEot && totalTicks == 2u * 4u * MidiFileWriter::kPpq,
              "MidiFileWriter places End-of-Track at full bar timeline end (preserving trailing empty bars)");

        // MidiFileReader must report the same full timeline duration (2 bars @ 120 BPM = 4 s).
        const auto eotMid = std::filesystem::temp_directory_path() / "groovemind_test_eot.mid";
        check(MidiFileWriter::writeBytesToFile(eotMid, smf), "Write EOT test SMF");
        std::vector<PatternMidiEvent> eotEvs;
        double eotDur = 0.0;
        check(MidiFileReader::readNoteEvents(eotMid, eotEvs, eotDur), "Parse EOT test SMF");
        check(std::abs(eotDur - 4.0) < 0.05,
              "MidiFileReader reports full timeline duration including trailing empty bars (EOT)");
        std::error_code eotEc;
        std::filesystem::remove(eotMid, eotEc);
    }

    // 2. (#23) LiveLoop MIDI export includes active UserEdit hits overlaid after capture.
    {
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
        EngineCommand cap{}; cap.kind = EngineCommandKind::CaptureLiveLoop;
        eng.postCommand(cap);
        eng.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 0.0);

        // Add distinctive AuxPerc (GM note 54) edit AFTER capture.
        EngineCommand addEd{}; addEd.kind = EngineCommandKind::UpsertLimbEdit;
        addEd.limbEdit.step = 2; addEd.limbEdit.limb = Limb::LeftHand;
        addEd.limbEdit.piece = DrumPiece::AuxPerc; addEd.limbEdit.velocity = 0.95f;
        addEd.limbEdit.addHit = true; addEd.limbEdit.active = true;
        eng.postCommand(addEd);
        eng.processBlock(nullptr, nullptr, pL, pR, 512, m, true, 120.0, 0.5);

        const auto llSmf = eng.exportLiveLoopMidi();
        const auto tmpMid = std::filesystem::temp_directory_path() / "groovemind_test_ll_edits.mid";
        check(MidiFileWriter::writeBytesToFile(tmpMid, llSmf), "Write LiveLoop SMF");
        std::vector<PatternMidiEvent> evs;
        double dur = 0.0;
        check(MidiFileReader::readNoteEvents(tmpMid, evs, dur), "Parse LiveLoop SMF");
        bool sawNote54 = false;
        for (const auto& e : evs)
            if (e.note == 54) sawNote54 = true;
        check(sawNote54, "exportLiveLoopMidi() includes UserEdit hits added after LiveLoop capture");
        std::error_code ec;
        std::filesystem::remove(tmpMid, ec);
    }

    // 2b. LiveLoop export declines when no LiveLoop has been captured, and MIDI file
    //     replacement is atomic (existing destination preserved on failed writes).
    {
        DrummerEngine engNoCap;
        engNoCap.prepare(48000.0, 512);
        check(engNoCap.exportLiveLoopMidi().empty(),
              "exportLiveLoopMidi() declines (empty) when no LiveLoop has been captured");

        const auto dest = std::filesystem::temp_directory_path() / "groovemind_test_atomic_write.mid";
        std::vector<uint8_t> payload { 0x4Du, 0x54u, 0x68u, 0x64u };
        check(MidiFileWriter::writeBytesToFile(dest, payload), "Atomic MIDI write creates destination");
        check(std::filesystem::exists(dest) && std::filesystem::file_size(dest) == payload.size(),
              "Atomic MIDI write produces complete file");
        bool leftoverStaging = false;
        {
            const std::string prefix = dest.filename().u8string() + ".tmp.";
            std::error_code scanEc;
            for (const auto& entry : std::filesystem::directory_iterator(dest.parent_path(), scanEc))
            {
                if (entry.path().filename().u8string().rfind(prefix, 0) == 0)
                    leftoverStaging = true;
            }
        }
        check(!leftoverStaging,
              "Atomic MIDI write leaves no temporary file behind");
        // Failed write (empty bytes) must leave the existing destination intact.
        check(!MidiFileWriter::writeBytesToFile(dest, {}),
              "Atomic MIDI write rejects empty payload");
        check(std::filesystem::exists(dest) && std::filesystem::file_size(dest) == payload.size(),
              "Failed MIDI write preserves the existing destination file");
        std::vector<uint8_t> payload2 { 0x01u, 0x02u };
        check(MidiFileWriter::writeBytesToFile(dest, payload2)
                  && std::filesystem::file_size(dest) == payload2.size(),
              "Atomic MIDI write replaces an existing destination file");
        std::error_code ec;
        std::filesystem::remove(dest, ec);
    }

    // 3. (#38) Full workstation state JSON round-trip & atomic invalid-state rejection.
    {
        DrummerEngine engA;
        engA.prepare(48000.0, 512);

        // Mutate every non-parameter workstation subsystem.
        engA.mixer().setChannelGainDb(BUS_SNARE, -3.5f);
        engA.mixer().setChannelPan(BUS_SNARE, 0.35f);
        engA.mixer().setChannelEq(BUS_SNARE, 4.0f, -2.5f, 3.0f);
        engA.mixer().setChannelComp(BUS_SNARE, -20.0f, 5.5f, 3.0f);
        engA.mixer().setChannelDelaySend(BUS_SNARE, 0.65f);
        auto ds = engA.mixer().getDelaySettings();
        ds.enabled = true; ds.syncIndex = 2; ds.feedback = 0.62f; ds.pingPong = 0.80f;
        engA.mixer().setDelaySettings(ds);

        engA.midiMap().assign(99, MidiControlTarget::Swing);

        EngineCommand lyr{}; lyr.kind = EngineCommandKind::SetLayerFlags; lyr.a = 5; // Groove + Fill, Accent OFF
        EngineCommand fv{};  fv.kind  = EngineCommandKind::SetPowerVariation; fv.f0 = 0.33f;
        engA.setParameter(PARAM_HUMANIZE, 0.82f);
        EngineCommand pt{};  pt.kind  = EngineCommandKind::SetPocketTrim; pt.a = 1; pt.f0 = 9.5f;
        EngineCommand ed{};  ed.kind  = EngineCommandKind::UpsertLimbEdit;
        ed.limbEdit.step = 6; ed.limbEdit.limb = Limb::LeftHand; ed.limbEdit.piece = DrumPiece::SnareRimshot;
        ed.limbEdit.velocity = 0.91f; ed.limbEdit.addHit = true; ed.limbEdit.active = true;
        EngineCommand ap{};  ap.kind  = EngineCommandKind::AddArrangerPart;
        ap.songPart.sectionIndex = 4; ap.songPart.bars = 6; ap.songPart.loudnessOverride = 0.42f;
        engA.postCommand(lyr); engA.postCommand(fv); engA.postCommand(pt); engA.postCommand(ed); engA.postCommand(ap);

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
        engA.processBlock(nullptr, nullptr, pL, pR, 512, m, false, 120.0, 0.0);

        const std::string savedJson = engA.serializeWorkstationStateJson();
        check(savedJson.size() > 200, "Workstation state serializes cleanly to JSON");

        DrummerEngine engB;
        engB.prepare(48000.0, 512);
        // Queue an edit BEFORE restoring; it must be discarded rather than
        // applied on top of the restored workstation state.
        EngineCommand preRestore{}; preRestore.kind = EngineCommandKind::UpsertLimbEdit;
        preRestore.limbEdit.step = 9; preRestore.limbEdit.limb = Limb::RightHand;
        preRestore.limbEdit.piece = DrumPiece::Snare; preRestore.limbEdit.velocity = 0.8f;
        preRestore.limbEdit.addHit = true; preRestore.limbEdit.active = true;
        engB.postCommand(preRestore);
        check(engB.applyWorkstationStateJson(savedJson), "Workstation state JSON restores into fresh engine");
        // Immediate readback BEFORE processBlock() must be byte-for-byte deterministic!
        check(engB.serializeWorkstationStateJson() == savedJson,
              "Immediate getState() after setState() is byte-for-byte identical before audio runs");

        // Reject malformed/wrong-typed JSON atomically without mutating restored state.
        check(!engB.applyWorkstationStateJson("{\"version\":1,\"layers\":{\"groove\":\"bad\"}}"),
              "Malformed workstation state JSON is rejected atomically");

        engB.processBlock(nullptr, nullptr, pL, pR, 512, m, false, 120.0, 0.0);
        const auto chB = engB.mixer().getChannelSettings(BUS_SNARE);
        check(std::abs(chB.gainDb - (-3.5f)) < 1e-3f && std::abs(chB.eqLowDb - 4.0f) < 1e-3f
              && std::abs(chB.delaySend - 0.65f) < 1e-3f,
              "Restored mixer channel settings survive project reload");
        check(engB.mixer().getDelaySettings().syncIndex == 2 && std::abs(engB.mixer().getDelaySettings().feedback - 0.62f) < 1e-3f,
              "Restored mixer delay settings survive project reload");
        check(engB.midiMap().ccForTarget(MidiControlTarget::Swing) == 99,
              "Restored learned MIDI CC mappings survive project reload");
        check(!engB.accentLayerEnabled() && engB.grooveLayerEnabled() && engB.fillLayerEnabled()
              && std::abs(engB.pocketTrimMs(DrumFamily::Snare) - 9.5f) < 1e-3f,
              "Restored layer flags and pocket trims survive project reload");
        check(std::abs(engB.powerVariation() - 0.33f) < 1e-3f, "Uneven strength survives project reload");
        check(engB.getArrangerSnapshot().partCount() == engA.getArrangerSnapshot().partCount()
              && engB.getUserEditsSnapshot().find(6, Limb::LeftHand) != nullptr,
              "Restored Arranger parts and Limb Bar Editor edits survive project reload");
        check(engB.getUserEditsSnapshot().find(9, Limb::RightHand) == nullptr,
              "Commands queued before a workstation restore are discarded");
    }

    // 3b. MIDI exports taken right after a restore hold the restored project, not the
    //     LiveLoop and arrangement the audio thread has yet to let go of.
    {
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
        auto setUp = [&](DrummerEngine& eng, DrumPiece piece, int partBars) {
            eng.prepare(48000.0, 512);
            eng.setParameter(PARAM_LIVELOOP_ENABLED, 1.0f);
            EngineCommand ed{};   ed.kind   = EngineCommandKind::UpsertLimbEdit;
            ed.limbEdit.step = 6; ed.limbEdit.limb = Limb::LeftHand; ed.limbEdit.piece = piece;
            ed.limbEdit.velocity = 0.9f; ed.limbEdit.addHit = true; ed.limbEdit.active = true;
            EngineCommand cap{};  cap.kind  = EngineCommandKind::CaptureLiveLoop;
            EngineCommand part{}; part.kind = EngineCommandKind::AddArrangerPart;
            part.songPart.bars = partBars;
            eng.postCommand(ed); eng.postCommand(cap); eng.postCommand(part);
            eng.processBlock(nullptr, nullptr, pL, pR, 512, m, false, 120.0, 0.0);
        };
        DrummerEngine saved, eng;
        setUp(saved, DrumPiece::TomFloor, 6);
        setUp(eng, DrumPiece::AuxPerc, 3);
        const auto oldLoop = eng.exportLiveLoopMidi();
        const auto oldArrangement = eng.exportArrangementMidi();
        check(!oldLoop.empty() && !oldArrangement.empty(), "Engine has a previous LiveLoop and arrangement to export");

        check(eng.applyWorkstationStateJson(saved.serializeWorkstationStateJson()), "Second project restores");
        const auto savedLoop = saved.exportLiveLoopMidi();
        const auto savedArrangement = saved.exportArrangementMidi();
        check(!savedLoop.empty() && savedLoop != oldLoop
              && !savedArrangement.empty() && savedArrangement != oldArrangement,
              "Restored project exports differently from the previous one");
        check(eng.exportLiveLoopMidi() == savedLoop,
              "LiveLoop export right after a restore holds the restored project");
        check(eng.exportArrangementMidi() == savedArrangement,
              "Arrangement export right after a restore holds the restored project");
        eng.processBlock(nullptr, nullptr, pL, pR, 512, m, false, 120.0, 0.0); // adopts the restore
        check(eng.exportLiveLoopMidi() == savedLoop && eng.exportArrangementMidi() == savedArrangement,
              "Exports stay the same once the audio thread has adopted the restore");
    }

    // 4. (#31) MiniJson narrowing range checks reject out-of-range doubles cleanly.
    {
        JsonValue v;
        check(MiniJsonParser::parse("{\"big\": 1e100}", v), "Parse large finite JSON double");
        check(v.get("big").asInt(7) == 7 && v.get("big").asFloat(3.5f) == 3.5f,
              "MiniJson rejects out-of-range double narrowing to int/float and returns fallback");
    }
}

// Mute clears the meters, so that unmuting a silent bus does not flash a stale peak.
void testMuteClearsMeters()
{
    DrumMixer mix;
    mix.prepare(48000.0, 512);
    std::array<std::vector<float>, kNumMixerBuses> inL, inR, outL, outR;
    float* piL[kNumMixerBuses]; float* piR[kNumMixerBuses];
    float* poL[kNumMixerBuses]; float* poR[kNumMixerBuses];
    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        inL[static_cast<size_t>(b)].assign(512, 0.0f); inR[static_cast<size_t>(b)].assign(512, 0.0f);
        outL[static_cast<size_t>(b)].assign(512, 0.0f); outR[static_cast<size_t>(b)].assign(512, 0.0f);
        piL[b] = inL[static_cast<size_t>(b)].data(); piR[b] = inR[static_cast<size_t>(b)].data();
        poL[b] = outL[static_cast<size_t>(b)].data(); poR[b] = outR[static_cast<size_t>(b)].data();
    }
    std::fill(inL[BUS_KICK].begin(), inL[BUS_KICK].end(), 0.8f);
    std::fill(inR[BUS_KICK].begin(), inR[BUS_KICK].end(), 0.8f);
    mix.process(piL, piR, poL, poR, 512, 120.0);
    check(mix.getMeters(BUS_KICK).peakL > 0.3f, "Kick bus meter registers loud audio before mute");

    std::fill(inL[BUS_KICK].begin(), inL[BUS_KICK].end(), 0.0f);
    std::fill(inR[BUS_KICK].begin(), inR[BUS_KICK].end(), 0.0f);
    mix.setChannelMute(BUS_KICK, true);
    mix.process(piL, piR, poL, poR, 512, 120.0);
    mix.setChannelMute(BUS_KICK, false);
    mix.process(piL, piR, poL, poR, 512, 120.0);
    check(mix.getMeters(BUS_KICK).peakL < 0.01f,
          "Unmuting DrumMixer bus after mute does not flash stale pre-mute meter peak");
}

} // namespace

int main()
{
    std::cout << "Running GrooveMind v0.3.0 Core Test Suite...\n";
    testProceduralStylesAndDrummers();
    testLimbSimulatorPlayabilityAndConflictArbitration();
    testRealTimeFillGenerator();
    testFeelEnginePocketPushPullAndSwing();
    testArrangerLiveLoopAndMidiExportRoundTrip();
    testLimbBarEditorAndMidiControllerMap();
    testMiniPakExpansionAndSfzRoundRobinSampler();
    testKitsChangeFromManySides();
    testDuskStudioInstalledSfzDiscovery();
    testEightBusDrumMixer();
    testDrumMixerSoftKneeContinuity();
    testSfzAsyncSampleRateResyncAndPersistedPath();
    testEngineArrangerLoudnessLiveLoopAndPostSolveMute();
    testEndToEndRealTimeZeroAllocation();
    testSessionDrummerZeroAllocation();
#if !defined(_WIN32)
    testCrashLogPosixSemantics();
#endif
    testPr1PlayabilityAndCompositionFixes();
    testPr1SfzSecurityRoutingAndKeymapFixes();
    testSfzKitSwitchingAndProjectRestore();
    testBrushKit();
    testBrushesInSfzKits();
    testStrokesEnd();
    testFaultyKits();
    testStockKits();
    testPr1MidiExportAndWorkstationStatePersistence();
    testMuteClearsMeters();

    if (gFailures == 0)
    {
        std::cout << "GrooveMindCoreTest (v0.3.0): all tests passed\n";
        return 0;
    }
    std::cerr << "GrooveMindCoreTest: " << gFailures << " FAILURE(S)\n";
    return 1;
}
