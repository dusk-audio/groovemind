// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
// Third-party components (DAF — ISC; Dear ImGui — MIT; dusk-fizz — BSD-2-Clause)
// are attributed in THIRD_PARTY_LICENSES.md.
//
// DafPluginInfo.h — DAF compile-time configuration for GrooveMind.

#pragma once

#define DAF_PLUGIN_BRAND              "Dusk Audio"
#define DAF_PLUGIN_NAME               "GrooveMind"
#define DAF_PLUGIN_URI                "https://dusk-audio.github.io/plugins/groovemind"
#define DAF_PLUGIN_CLAP_ID            "com.duskaudio.groovemind"
#define DAF_PLUGIN_BRAND_ID           Dusk
#define DAF_PLUGIN_UNIQUE_ID          Grvm
#define DAF_VST3_CROSS_PLATFORM_UID

// Multi-output procedural drum workstation topology:
//   • 2 audio inputs  (1 stereo side chain: the track to follow)
//   • 16 audio outputs (8 stereo buses: Main, Kick, Snare, Hi-Hat, Toms, OH, Room, Aux/Perc)
// Note: DAF_PLUGIN_EXTRA_IO is intentionally omitted for 8-bus multi-out because
// DAF's VST3 variable-IO guard rejects numOutputs != 1 when enabled.
//
// The Audio Unit is the exception. DAF gives it one output bus for everything, and Logic Pro does
// not list an instrument that only plays 16 channels at once. So it starts out in stereo (Main, the
// full mix) and offers the 16 channels as an extra layout. That entry has to stay: the wrapper
// sizes the output array it hands to run() by the widest layout. Only DAF's AU main file is
// compiled with DAF_PLUGIN_TARGET_AU, and nothing GrooveMind shares with it depends on the count.
#define DAF_PLUGIN_NUM_INPUTS         2
#ifdef DAF_PLUGIN_TARGET_AU
# define DAF_PLUGIN_NUM_OUTPUTS       2
# define DAF_PLUGIN_EXTRA_IO          { 0, 2 }, { 2, 16 },
#else
# define DAF_PLUGIN_NUM_OUTPUTS       16
#endif
#define DAF_PLUGIN_IS_SYNTH           1
#define DAF_PLUGIN_AU_TYPE            aumu
#define DAF_PLUGIN_IS_RT_SAFE         1

#define DAF_PLUGIN_HAS_UI             1
#define DAF_PLUGIN_WANT_DIRECT_ACCESS 1
#define DAF_UI_USE_CUSTOM             1
#define DAF_UI_CUSTOM_INCLUDE_PATH    "DearImGui.hpp"
#define DAF_UI_CUSTOM_WIDGET_TYPE     DGL_NAMESPACE::ImGuiTopLevelWidget
#define DAF_UI_DEFAULT_WIDTH          1000
#define DAF_UI_DEFAULT_HEIGHT         620
#define DAF_UI_USER_RESIZABLE         1
#define DAF_UI_FILE_BROWSER           1

#define DAF_PLUGIN_WANT_MIDI_INPUT    1
#define DAF_PLUGIN_WANT_MIDI_OUTPUT   1
#define DAF_PLUGIN_WANT_TIMEPOS       1
#define DAF_PLUGIN_WANT_RESET         1
#define DAF_PLUGIN_WANT_PROGRAMS      0
#define DAF_PLUGIN_WANT_STATE         1
#define DAF_PLUGIN_WANT_FULL_STATE    1
#define DAF_PLUGIN_WANT_LATENCY       0

#define DAF_PLUGIN_CLAP_FEATURES      "instrument", "drum-machine", "drum", "stereo"
#define DAF_PLUGIN_LV2_CATEGORY       "lv2:InstrumentPlugin"
#define DAF_PLUGIN_VST3_CATEGORIES    "Instrument|Drum"
