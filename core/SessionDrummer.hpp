// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// SessionDrummer.hpp — Region-aware session player. Holds one groove for a whole
// region instead of rolling every bar anew:
//   - a two-bar kick/snare phrase chosen from 8 pattern roles, coloured by the style
//   - complexity that only ever ADDS hits to the simpler version of the same groove
//   - a kick that can go along with the accents of another track instead
//   - a timekeeper hand (hi-hat, toms, cymbals or the snare itself) with its own pattern choice
//   - brushes: one hand stirs the snare in time with the song while the other plays, or both roll
//   - fills placed by phrase hierarchy (region end, 8, 4, 2, 1 bars), with separate
//     amount and complexity, landing on a crash, ride or louder timekeeper hit
// Every choice derives from two seeds (groove and fills), so a take is repeatable,
// survives a project reload, and can be regenerated with the fills kept.

#pragma once

#include "DrumTypes.hpp"

#include <cstdint>

namespace groovemind
{

struct CompositionContext;
struct StyleModel;
struct DrummerModel;

enum class TimekeeperFocus : uint8_t { Auto = 0, HiHat, Toms, Cymbals, Snare, Count };
enum class SnareArticulation : uint8_t { Auto = 0, Center, Rimshot, Sidestick, Tom, Count };
enum class PercussionPattern : uint8_t { Off = 0, Backbeat, Eighths, Sixteenths, Count };
enum class TempoFeel : uint8_t { Auto = 0, Normal, HalfTime, DoubleTime, Count };
enum class FillLanding : uint8_t { None = 0, LoudTimekeeper, Ride, Crash, BothCrashes };

// What the drummer plays on the downbeat a fill leads into, if it is not left to them.
enum class FillEndPreset : uint8_t { Automatic = 0, Nothing, LoudTimekeeper, Ride, Crash, BothCrashes, Count };

static constexpr int kNumKickSnarePatterns  = 8;
static constexpr int kNumTimekeeperPatterns = 10;

// Kick & snare steps typed in by the user, up to four bars of 16 slots each. Bit
// `bar * 16 + beat * 4 + sub` addresses one slot; triplet styles leave sub 3 unused.
struct ManualPattern
{
    static constexpr int kMaxBars     = 4;
    static constexpr int kSlotsPerBar = 16;

    uint64_t kick  = 0;
    uint64_t snare = 0;
    int      bars  = 1; // 1, 2 or 4

    static int sanitizeBars(int b) noexcept { return b <= 1 ? 1 : (b <= 3 ? 2 : 4); }
};

// One fill, resolved for one bar. Steps are in the bar's own grid (16 or 12 steps).
struct SessionFill
{
    bool        active     = false;
    int         startStep  = 16;
    int         endStep    = 16;    // exclusive
    float       complexity = 0.5f;  // [0..1] rhythmic density
    float       importance = 1.0f;  // [0..1] 1 = end of region
    FillLanding landing    = FillLanding::None;
    uint32_t    seed       = 0;
    int         recording  = -1;    // which of the style's recorded fills, < 0 = made up while composing
};

// Everything about the bar that depends on where it sits in its region.
struct SessionBarState
{
    int         barInRegion = 0;
    int         regionBars  = 8;
    SessionFill fill{};                          // fill leading into the next downbeat
    SessionFill midFill{};                       // short fill leading into beat 3
    FillLanding landing     = FillLanding::None; // how the previous bar's fill ends on this downbeat
    uint32_t    landingSeed = 0;
    bool        landingRecorded = false;         // ... and whether that was a recorded one

    // Intensity glide towards the next song part. Beats are relative to this bar.
    float  glideTarget    = -1.0f; // < 0 = no glide
    double glideStartBeat = 0.0;
    double glideBeats     = 1.0;
};

struct SessionSettings
{
    bool enabled = false;

    int               kickSnarePattern       = 0; // 0..7
    TimekeeperFocus   timekeeper             = TimekeeperFocus::Auto;
    int               timekeeperPattern      = 0; // 0 = the style's own, 1..9
    int               timekeeperArticulation = 0; // 0 = by intensity, 1..4 (meaning depends on focus)
    SnareArticulation snareArticulation      = SnareArticulation::Auto;
    PercussionPattern percussion             = PercussionPattern::Off;
    TempoFeel         tempoFeel              = TempoFeel::Auto;

    float ghostNotes = 0.30f; // [0..1]
    float fillAmount = 0.30f; // [0..1] how often; density comes from CompositionContext::fillIntensity
    bool  autoFills  = true;  // false = only fills the user or the arranger asks for
    FillEndPreset fillEnd = FillEndPreset::Automatic; // how a fill lands on the next downbeat
    int   regionBars = 8;     // phrase length when no arranger part defines it

    bool          manualPattern = false;
    ManualPattern manual{};

    bool  brushes = false; // the drummer holds wire brushes
    float swirl   = 0.50f; // [0..1] how much the free hand stirs with them, 0 = not at all

    uint32_t grooveSeed = 1u;
    uint32_t fillSeed   = 1u;

    SessionBarState bar{};
};

class SessionDrummer
{
public:
    // Complexity and intensity [0..1] after the section had its say.
    static float complexity(const CompositionContext& ctx) noexcept;
    static float intensity(const CompositionContext& ctx) noexcept;

    // Half-, normal- or double-time after resolving TempoFeel::Auto against the style's range.
    static TempoFeel resolveTempoFeel(const CompositionContext& ctx, const StyleModel& style) noexcept;

    // Tempo above which TempoFeel::Auto drops to half-time for this style.
    static double autoHalfTimeBpm(const StyleModel& style) noexcept;

    // How hard the free hand stirs with a brush, next to the part's intensity. 0 = it does not:
    // the drummer holds sticks, or the style needs both hands for the rhythm.
    static float swirl(const CompositionContext& ctx, const StyleModel& style) noexcept;

    // Which part of the kit the timekeeper hand plays once TimekeeperFocus::Auto is resolved.
    static TimekeeperFocus resolveTimekeeper(const CompositionContext& ctx,
                                             const StyleModel& style,
                                             const DrummerModel& drummer) noexcept;

    // Fill that leads out of bar `barInRegion`, decided only by phrase position, the fill
    // settings and the fill seed. `force` ignores Fill Amount (a fill somebody asked for).
    // CompositionContext::fillLengthBeats = 0 lets complexity and position choose the length.
    static SessionFill planFill(const CompositionContext& ctx,
                                const StyleModel& style,
                                const DrummerModel& drummer,
                                int barInRegion,
                                int regionBars,
                                int regionIndex,
                                bool force = false) noexcept;

    // The landing a fill-end preset asks for; Automatic keeps the landing the fill drew.
    static FillLanding fillLandingFor(FillEndPreset preset, FillLanding automatic) noexcept;

    // First step at which the hand that ends the last fill on a cymbal is back on the drums.
    static int firstStepAfterLanding(const CompositionContext& ctx,
                                     const StyleModel& style,
                                     const DrummerModel& drummer,
                                     FillLanding landing,
                                     uint32_t landingSeed) noexcept;

    // Short fill into beat 3; appears only at very high Fill Amount. `landing` is what the
    // previous bar's fill ends on at the start of this bar.
    static SessionFill planMidBarFill(const CompositionContext& ctx,
                                      const StyleModel& style,
                                      const DrummerModel& drummer,
                                      int barInRegion,
                                      int regionBars,
                                      int regionIndex,
                                      FillLanding landing,
                                      uint32_t landingSeed) noexcept;

    // Add groove, accent, fill and percussion candidates for the bar described by
    // `ctx.session.bar`. The caller resolves them through LimbSimulator.
    static void compose(const CompositionContext& ctx,
                        const StyleModel& style,
                        const DrummerModel& drummer,
                        ComposedBar& candidates) noexcept;

    // Cymbal the drummer reaches for when landing with FillLanding::Crash.
    static DrumPiece landingCrash(uint32_t landingSeed) noexcept
    {
        return ((landingSeed >> 5) & 1u) != 0u ? DrumPiece::Crash2 : DrumPiece::Crash1;
    }
};

} // namespace groovemind
