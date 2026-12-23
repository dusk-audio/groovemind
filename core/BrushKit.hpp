// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// BrushKit.hpp — A small drum kit played with wire brushes: taps, slaps and sweeps on the snare,
// the drums and cymbals around it, and the swirl, one hand stirring in circles for as long as the
// part asks for it.
//
// A sampled swirl only fits the tempo it was recorded at. Here the recording is just the sound of
// bristles on a coated head, with no motion of its own. The motion comes from the song's clock:
// one circle takes a whole number of beats, whatever the tempo does.

#pragma once

#include "DrumTypes.hpp"

#include <array>
#include <cstdint>

namespace groovemind
{

// A stretch of stirring, in beats on the song's clock.
struct SwirlSpan
{
    double from  = 0.0;
    double to    = 0.0;
    float  level = 0.0f; // [0..1], like a velocity
};

// How many beats one circle takes: two, as brush players do it at any usual tempo, and four once the
// hand would have to race.
double swirlTurnBeats(double bpm) noexcept;

class BrushKit
{
public:
    static constexpr int kMaxStrokes = 32;
    static constexpr int kMaxSweeps  = 8;
    static constexpr int kMaxSpans   = 8;

    BrushKit() noexcept { reset(); }

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;

    // Everything below is real-time safe. `delay` counts samples from the start of the next render().

    // Whether the kit has a sound for `piece`.
    static bool plays(DrumPiece piece) noexcept;

    // On the snare, a tap (Snare) or a slap (SnareRimshot); the hand that does not lead plays
    // nearer the edge.
    void strike(DrumPiece piece, float velocity, bool offHand, int roundRobin, float pitchCents, float pan, int delay) noexcept;

    // One stroke across the head, `seconds` from touching it to lifting off.
    void sweep(float velocity, float seconds, float pan, int delay) noexcept;

    // Where the hand stirs. render() starts at `beat` and moves on by `beatsPerSample`.
    void setSwirl(const SwirlSpan* spans, int count, double beat, double beatsPerSample, float pan) noexcept;

    // Adds every drum to its mixer bus. Sweeps and the swirl go to `swirlL/R` instead.
    void render(float* const busL[kNumMixerBuses], float* const busR[kNumMixerBuses],
                float* swirlL, float* swirlR, int numFrames) noexcept;

    int  activeVoices() const noexcept;
    bool isSounding() const noexcept { return swirlGain_ > 1.0e-5f || activeVoices() > 0; }

private:
    // Reads the stirring texture without end: every second or so it fades over to another place in
    // it, so that no stretch comes round again.
    struct Bristles
    {
        struct Head
        {
            int    texture = 0;
            double pos     = 0.0;
        };
        Head     head{}, next{};
        int      untilFade = 0;
        int      fading    = 0; // samples left of the fade
        uint32_t random    = 1u;

        void  start(uint32_t seed) noexcept;
        float read(double step) noexcept;
        void  pick(Head& h) noexcept;
        float draw() noexcept;
    };

    struct Stroke
    {
        bool     active = false;
        int      sound  = 0;
        MixerBus bus    = BUS_SNARE;
        bool     open   = false; // a hat that rings until another hat stroke shuts it
        int      delay  = 0;
        int      shut   = -1;    // samples until that happens
        double   pos    = 0.0;
        double   step   = 1.0;
        float    gainL  = 0.0f;
        float    gainR  = 0.0f;
    };

    struct Sweep
    {
        bool     active = false;
        int      delay  = 0;
        int      age    = 0;
        int      length = 0;
        float    peakAt = 0.45f; // where in the stroke the hand presses most [0..1]
        float    bright = 1.0f;
        float    gain   = 0.0f;
        float    pan    = 0.0f;
        float    low    = 0.0f;
        Bristles bristles{};
    };

    double sampleRate_ = 48000.0;
    double rate_       = 44100.0 / 48000.0; // frames of a recording per output sample

    std::array<Stroke, kMaxStrokes> strokes_{};
    std::array<Sweep, kMaxSweeps>   sweeps_{};
    uint32_t                        seed_ = 1u;

    std::array<SwirlSpan, kMaxSpans> spans_{};
    int      spanCount_      = 0;
    double   beat_           = 0.0;
    double   beatsPerSample_ = 0.0;
    float    swirlPan_       = 0.0f;
    float    swirlGain_      = 0.0f; // follows the hand on and off the drum
    float    swirlLevel_     = 0.0f; // what it follows, kept while it fades out
    float    lowMid_         = 0.0f;
    float    lowSide_        = 0.0f;
    Bristles mid_{};
    Bristles side_{};
};

} // namespace groovemind
