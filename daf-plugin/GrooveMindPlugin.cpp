// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
// Third-party components (DAF — ISC; Dear ImGui — MIT; dusk-fizz — BSD-2-Clause)
// are attributed in THIRD_PARTY_LICENSES.md.
//
// GrooveMindPlugin.cpp — DAF plugin shell for GrooveMind (8 stereo outputs,
// MIDI in/out, dusk-fizz SFZ drum sampler, procedural drummer engine, zero JUCE).

#include "DafPlugin.hpp"
#include "DafPluginUtils.hpp"
#include "GrooveMindAccess.hpp"
#include "GrooveMindVersion.hpp"

#include "CycleTracker.hpp"
#include "DrummerEngine.hpp"
#include "DuskDenormals.hpp"
#include "GrooveMindParams.hpp"
#include "MidiEventBuffer.hpp"
#include "util/CrashLog.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#if defined(_WIN32)
  #ifndef NOMINMAX
    #define NOMINMAX 1
  #endif
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN 1
  #endif
  #include <windows.h>
#else
  #include <dlfcn.h>
#endif

namespace
{

enum StateIndex : uint32_t
{
    STATE_SFZ_KIT_PATH      = 0,
    STATE_KIT_KEYMAP        = 1,
    STATE_WORKSTATION_STATE = 2,
    STATE_COUNT
};

std::filesystem::path getModuleDirectory()
{
    std::error_code ec;
#if defined(_WIN32)
    HMODULE hm = nullptr;
    if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                             | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                             reinterpret_cast<LPCWSTR>(&getModuleDirectory), &hm))
    {
        wchar_t buf[MAX_PATH] = {};
        const DWORD len = ::GetModuleFileNameW(hm, buf, MAX_PATH);
        if (len > 0 && len < MAX_PATH)
            return std::filesystem::path(buf).parent_path();
    }
#else
    Dl_info info{};
    if (::dladdr(reinterpret_cast<const void*>(&getModuleDirectory), &info) != 0
        && info.dli_fname != nullptr && info.dli_fname[0] != '\0')
    {
        const auto p = std::filesystem::weakly_canonical(std::filesystem::path(info.dli_fname), ec);
        if (!ec && !p.empty())
            return p.parent_path();
        return std::filesystem::path(info.dli_fname).parent_path();
    }
#endif
    return std::filesystem::current_path(ec);
}

std::filesystem::path getUserHomeDirectory()
{
#if defined(_WIN32)
    if (const char* p = std::getenv("USERPROFILE"); p && p[0] != '\0')
        return std::filesystem::path(p);
#else
    if (const char* p = std::getenv("HOME"); p && p[0] != '\0')
        return std::filesystem::path(p);
#endif
    return {};
}

} // namespace

START_NAMESPACE_DAF

using namespace groovemind;

class GrooveMindPlugin : public Plugin
{
    DuskCrashLog::ScopedRegistration crashLog_ { "GrooveMind", GM_VERSION_STRING };

public:
    GrooveMindPlugin()
        : Plugin(PARAM_COUNT, 0, STATE_COUNT)
    {
        const double sr = std::max(8000.0, getSampleRate());
        const int bs = std::clamp(static_cast<int>(getBufferSize()), 64, 4096);
        preparedBlockSize_.store(static_cast<uint32_t>(bs), std::memory_order_release);
        engine_.prepare(sr, bs);

        loadOptionalResourcesAndExpansions();
    }

    ~GrooveMindPlugin() override = default;

    DrummerEngine* getEngine() noexcept { return &engine_; }

protected:
    const char* getLabel() const noexcept override       { return "GrooveMind"; }
    const char* getDescription() const noexcept override { return "Procedural 4-limb virtual drummer, 3D kit, arranger, 8-bus mixer and SFZ drum workstation"; }
    const char* getMaker() const noexcept override       { return "Dusk Audio"; }
    const char* getHomePage() const noexcept override    { return "https://dusk-audio.github.io/plugins/groovemind"; }
    const char* getLicense() const noexcept override     { return "GPL-3.0-or-later"; }
    uint32_t    getVersion() const noexcept override     { return d_version(GM_VERSION_MAJOR, GM_VERSION_MINOR, GM_VERSION_PATCH); }
    int64_t     getUniqueId() const noexcept override    { return d_cconst('G', 'r', 'v', 'm'); }

    // 8 named stereo output buses (groupId 0..7) + 1 stereo side chain for the track to follow (groupId 8).
    void initAudioPort(bool input, uint32_t index, AudioPort& port) override
    {
        if (input)
        {
            port.groupId = 8;
            port.hints   = kAudioPortIsSidechain;
            if (index == 0)
            {
                port.name   = "Follow In L";
                port.symbol = "follow_in_l";
            }
            else
            {
                port.name   = "Follow In R";
                port.symbol = "follow_in_r";
            }
            return;
        }

        const uint32_t bus = index / 2;
        const bool isRight = (index & 1u) != 0u;
        port.groupId = bus;
        if (bus == 0)
            port.hints = kAudioPortIsCV == 0 ? 0 : 0; // Main stereo output bus

        static constexpr const char* kPortSymbols[kNumMixerBuses][2] = {
            { "main_l",  "main_r"  },
            { "kick_l",  "kick_r"  },
            { "snare_l", "snare_r" },
            { "hihat_l", "hihat_r" },
            { "toms_l",  "toms_r"  },
            { "oh_l",    "oh_r"    },
            { "room_l",  "room_r"  },
            { "perc_l",  "perc_r"  }
        };

        if (bus < static_cast<uint32_t>(kNumMixerBuses))
        {
            char nameBuf[64];
            std::snprintf(nameBuf, sizeof(nameBuf), "%s %s",
                          kMixerBusNames[bus], isRight ? "R" : "L");
            port.name   = nameBuf;
            port.symbol = kPortSymbols[bus][isRight ? 1 : 0];
        }
    }

    void initPortGroup(uint32_t groupId, PortGroup& portGroup) override
    {
        static constexpr const char* kGroupSymbols[kNumMixerBuses] = {
            "bus_main", "bus_kick", "bus_snare", "bus_hihat",
            "bus_toms", "bus_overheads", "bus_room", "bus_aux_perc"
        };

        if (groupId < static_cast<uint32_t>(kNumMixerBuses))
        {
            portGroup.name   = kMixerBusNames[groupId];
            portGroup.symbol = kGroupSymbols[groupId];
        }
        else if (groupId == 8)
        {
            portGroup.name   = "Follow Input";
            portGroup.symbol = "follow_input";
        }
    }

    void initParameter(uint32_t index, Parameter& parameter) override
    {
        if (index >= PARAM_COUNT)
            return;

        const ParamSpec& spec = kParamSpecs[index];
        parameter.hints      = kParameterIsAutomatable | (isRetiredParam(index) ? kParameterIsHidden : 0u);
        parameter.name       = spec.name;
        parameter.shortName  = spec.name;
        parameter.symbol     = spec.symbol;
        parameter.unit       = spec.unit;
        parameter.ranges.min = spec.min;
        parameter.ranges.max = spec.max;
        parameter.ranges.def = spec.def;

        if (spec.kind == ParamKind::Bool || spec.kind == ParamKind::Trigger)
        {
            parameter.hints |= kParameterIsBoolean;
            if (spec.kind == ParamKind::Trigger)
                parameter.hints |= kParameterIsTrigger;
        }
        else if (spec.kind == ParamKind::Enum)
        {
            parameter.hints |= kParameterIsInteger;
            if (spec.choices != nullptr && spec.choiceCount > 0)
            {
                parameter.enumValues.count          = spec.choiceCount;
                parameter.enumValues.restrictedMode = true;
                auto* ev = new ParameterEnumerationValue[spec.choiceCount];
                for (uint8_t i = 0; i < spec.choiceCount; ++i)
                {
                    ev[i].value = static_cast<float>(i);
                    ev[i].label = spec.choices[i];
                }
                parameter.enumValues.values = ev;
            }
        }
    }

    float getParameterValue(uint32_t index) const override
    {
        return engine_.getParameter(index);
    }

    // Menus and switches read as names in the host too. Audio Units learn them no other way.
    bool hasCustomParameterText(uint32_t index) const override
    {
        return paramValueName(index, 0.0f) != nullptr;
    }

    bool getParameterValueText(uint32_t index, float value, char* text, uint32_t size) const override
    {
        const char* const name = std::isfinite(value) ? paramValueName(index, value) : nullptr;
        if (name == nullptr || text == nullptr || std::strlen(name) >= size)
            return false;
        std::memcpy(text, name, std::strlen(name) + 1);
        return true;
    }

    bool getParameterValueFromText(uint32_t index, const char* text, float& value) const override
    {
        return paramValueFromName(index, text, value);
    }

    void setParameterValue(uint32_t index, float value) override
    {
        engine_.setParameter(index, value);
    }

    void initState(uint32_t index, State& state) override
    {
        if (index == STATE_SFZ_KIT_PATH)
        {
            state.key          = "sfz_kit_path";
            state.defaultValue = "";
            state.label        = "SFZ Drum Kit Path";
            state.hints        = kStateIsFilenamePath;
        }
        else if (index == STATE_KIT_KEYMAP)
        {
            state.key          = "kit_keymap";
            state.defaultValue = "auto";
            state.label        = "Kit Keymap";
        }
        else if (index == STATE_WORKSTATION_STATE)
        {
            state.key          = "workstation_state";
            state.defaultValue = "";
            state.label        = "Workstation State";
        }
    }

    void setState(const char* key, const char* value) override
    {
        if (key == nullptr || value == nullptr)
            return;
        const std::string k(key);
        const std::string v(value);

        // The sampler alone knows whether a requested kit was accepted, so it also keeps
        // the kit path and keymap override that getState() saves.
        SfzDrumSampler& sampler = engine_.sampler();
        if (k == "kit_keymap")
        {
            if (const auto km = keymapOverrideFromState(v))
                sampler.restoreKeymapOverride(*km);
        }
        else if (k == "sfz_kit_path")
        {
            sampler.restoreKitPath(std::filesystem::u8path(v));
        }
        else if (k == kLoadSfzKitRequest)
        {
            const size_t sep = v.find(':');
            if (sep == std::string::npos)
                return;
            if (const auto km = keymapOverrideFromState(v.substr(0, sep)))
                sampler.loadSfzFileAsync(std::filesystem::u8path(v.substr(sep + 1)), *km);
        }
        else if (k == "workstation_state")
        {
            if (!v.empty())
                engine_.applyWorkstationStateJson(v);
        }
    }

    String getState(const char* key) const override
    {
        if (key == nullptr)
            return String();
        const std::string k(key);
        if (k == "sfz_kit_path")
            return String(engine_.sampler().getPersistedKitPath().c_str());
        if (k == "kit_keymap")
            return String(keymapOverrideToState(engine_.sampler().getPersistedKeymapOverride()));
        if (k == "workstation_state")
        {
            const std::string json = engine_.serializeWorkstationStateJson();
            return String(json.c_str());
        }
        return String();
    }

    void sampleRateChanged(double newSampleRate) override
    {
        const double sr = std::max(8000.0, newSampleRate);
        const int bs = std::clamp(static_cast<int>(getBufferSize()), 64, 4096);
        preparedBlockSize_.store(static_cast<uint32_t>(bs), std::memory_order_release);
        engine_.prepare(sr, bs);
    }

    void bufferSizeChanged(uint32_t newBufferSize) override
    {
        const double sr = std::max(8000.0, getSampleRate());
        const int bs = std::clamp(static_cast<int>(newBufferSize), 64, 4096);
        preparedBlockSize_.store(static_cast<uint32_t>(bs), std::memory_order_release);
        engine_.prepare(sr, bs);
    }

    void activate() override
    {
        reset();
        // A host that renders at once gets the right drums from the first beat.
        engine_.settleKit(std::chrono::seconds(10));
    }

    void deactivate() override
    {
        reset();
    }

    void reset() override
    {
        engine_.reset();
        cycle_ = CycleTracker{};
    }

    void run(const float** inputs, float** outputs, uint32_t frames,
             const MidiEvent* midiEvents, uint32_t midiEventCount) override
    {
        duskaudio::ScopedFlushDenormals flushDenormals;

        if (frames == 0)
            return;

        // 1. Host transport & tempo state.
        const TimePosition& tp = getTimePosition();
        const bool hostPlaying = tp.playing;
        const double sr        = std::max(8000.0, getSampleRate());
        double bpm             = 120.0;
        double ppq             = 0.0;
        if ((tp.bbt.valid || tp.bpmValid) && tp.bbt.beatsPerMinute > 10.0 && tp.bbt.beatsPerMinute < 400.0)
            bpm = tp.bbt.beatsPerMinute;

        if (tp.bbt.valid)
        {
            // DAF reports BBT beats in units of the time signature denominator
            // (beatType); scale by 4 / beatType to convert to quarter-note PPQ.
            const double beatsPerBar  = (tp.bbt.beatsPerBar > 0.0f) ? static_cast<double>(tp.bbt.beatsPerBar) : 4.0;
            const double beatType     = (tp.bbt.beatType    > 0.0f) ? static_cast<double>(tp.bbt.beatType)    : 4.0;
            const double quarterScale = 4.0 / beatType;
            // Before bar 1 the host counts down from there: bar, beat and tick may be zero or
            // negative, and only their unclamped sum is the position.
            const double barIndex     = static_cast<double>(tp.bbt.bar) - 1.0;
            const double beatInBar    = static_cast<double>(tp.bbt.beat) - 1.0
                                      + (tp.bbt.ticksPerBeat > 0.0 ? (tp.bbt.tick / tp.bbt.ticksPerBeat) : 0.0);
            ppq = (barIndex * beatsPerBar + beatInBar) * quarterScale;
            fallbackPlaying_ = false;
        }
        else if (hostPlaying)
        {
            // Frames alone cannot express tempo changes (applying the current BPM
            // to all elapsed frames would jump PPQ backwards when tempo slows) and
            // host frame scaling across sample-rate changes is not guaranteed.
            // Anchor when the transport starts, then advance our own beat
            // accumulator by each callback's duration so tempo and rate changes
            // stay continuous; re-anchor if the host frame counter jumps (loop or
            // seek) while the transport remains active.
            if (!fallbackPlaying_)
            {
                fallbackPpq_ = (static_cast<double>(tp.frame) / sr) * (bpm / 60.0);
            }
            else if (fallbackFrameSr_ > 0.0 && sr == fallbackFrameSr_)
            {
                // Playback only moves forward, so any step back is a seek, even one that is
                // exactly one block long (a loop from frame 512 to 0 with 512-frame blocks).
                // A stationary frame counter (e.g. a host that leaves tp.frame at
                // zero while playing) is not a seek: only a frame jump (non-zero
                // delta outside the expected elapsed-block window) re-anchors.
                const bool rewound        = tp.frame < lastFallbackFrame_;
                const uint64_t frameDelta = rewound ? 0 : (tp.frame - lastFallbackFrame_);
                const uint64_t tolerance  = std::max<uint64_t>(2, lastFallbackFrames_ / 16);
                const bool jumped = frameDelta != 0
                                 && ((frameDelta > lastFallbackFrames_ + tolerance)
                                     || (lastFallbackFrames_ > frameDelta + tolerance));
                if (rewound || jumped)
                    fallbackPpq_ = (static_cast<double>(tp.frame) / sr) * (bpm / 60.0);
            }
            ppq = fallbackPpq_;
            fallbackPpq_ += (static_cast<double>(frames) / sr) * (bpm / 60.0);
            fallbackPlaying_ = true;
            lastFallbackFrame_ = tp.frame;
            lastFallbackFrames_ = frames;
            fallbackFrameSr_ = sr;
        }
        else
        {
            fallbackPlaying_ = false;
        }

        // 2. Process in slices <= min(preparedBlockSize_, kFallbackFrames) so
        //    both incoming MIDI and procedural hits stay strictly within the prepared
        //    sampler block size and null output pointers never overflow fallbackSilent_.
        //    A slice also ends where the host's cycle does.
        const uint32_t kMaxChunk = std::max<uint32_t>(
            64u,
            std::min<uint32_t>(preparedBlockSize_.load(std::memory_order_acquire),
                               kFallbackFrames));
        cycle_.beginBlock(hostPlaying, ppq, static_cast<int>(frames), bpm / (60.0 * sr));
        // DAF's Audio Unit has no input buffers of its own while no side chain is chosen. It passes
        // the output buffers instead, and the drummer would follow what they still hold: its own playing.
        const bool sideChain = inputs != nullptr
                            && !(isAudioUnit_ && outputs != nullptr && inputs[0] == outputs[0]);
        uint32_t offset = 0;
        while (offset < frames)
        {
            const auto     slice = cycle_.slice(static_cast<int>(offset), static_cast<int>(std::min<uint32_t>(frames - offset, kMaxChunk)));
            const uint32_t chunk = static_cast<uint32_t>(slice.frames);
            const uint32_t end   = offset + chunk;

            // Dispatch incoming MIDI events falling within this slice.
            for (uint32_t i = 0; i < midiEventCount; ++i)
            {
                const MidiEvent& ev = midiEvents[i];
                if (ev.size < 2)
                    continue;
                const uint32_t clampedFrame = std::min<uint32_t>(ev.frame, frames - 1);
                if (clampedFrame < offset || clampedFrame >= end)
                    continue;

                const uint8_t status = ev.data[0] & 0xF0u;
                const uint8_t d1     = ev.data[1] & 0x7Fu;
                const uint8_t d2     = (ev.size >= 3) ? (ev.data[2] & 0x7Fu) : 0u;

                if (status == 0x90u || status == 0x80u)
                {
                    engine_.handleIncomingMidiNote(d1, status == 0x90u ? d2 : uint8_t{ 0 },
                                                   static_cast<int>(clampedFrame - offset));
                }
                else if (status == 0xB0u)
                {
                    engine_.handleIncomingMidiCc(d1, d2);
                }
            }

            // Map the side chain and 8 stereo output buses (16 channels).
            const float* inL = (sideChain && inputs[0] != nullptr) ? (inputs[0] + offset) : nullptr;
            const float* inR = (sideChain && inputs[1] != nullptr) ? (inputs[1] + offset) : nullptr;

            float* outL[kNumMixerBuses];
            float* outR[kNumMixerBuses];
            for (int b = 0; b < kNumMixerBuses; ++b)
            {
                // Distinct fallback storage per channel: a null output pair must never
                // alias itself or another bus (which would corrupt L/R or stem routing).
                outL[b] = (outputs != nullptr && outputs[b * 2 + 0] != nullptr)
                              ? (outputs[b * 2 + 0] + offset)
                              : fallbackSilent_[static_cast<size_t>(b * 2 + 0)].data();
                outR[b] = (outputs != nullptr && outputs[b * 2 + 1] != nullptr)
                              ? (outputs[b * 2 + 1] + offset)
                              : fallbackSilent_[static_cast<size_t>(b * 2 + 1)].data();
            }

            // Process procedural groove engine + SFZ sampler + 8-bus mixer (zero alloc).
            engine_.processBlock(inL, inR, outL, outR, static_cast<int>(chunk),
                                 midiOutBuf_, hostPlaying, bpm, slice.ppq);

            // Emit generated MIDI drum events on channel 10 with block-relative frame offsets.
            for (int i = 0; i < midiOutBuf_.size(); ++i)
            {
                const auto& m = midiOutBuf_[i];
                MidiEvent outEv{};
                outEv.frame   = offset + static_cast<uint32_t>(std::clamp(m.sampleOffset, 0, static_cast<int>(chunk) - 1));
                outEv.size    = m.size;
                outEv.data[0] = m.data[0];
                outEv.data[1] = m.data[1];
                outEv.data[2] = m.data[2];
                writeMidiEvent(outEv);
            }

            offset = end;
        }
    }

private:
    void loadOptionalResourcesAndExpansions()
    {
        const auto modDir = getModuleDirectory();
        const auto home   = getUserHomeDirectory();

        // Optional GMD feel calibration reference files (aligned across Linux, macOS, Windows).
        std::vector<std::filesystem::path> resDirs = {
            modDir / "Resources",
            modDir.parent_path() / "Resources",
            modDir.parent_path().parent_path() / "Resources",
        };
#if defined(_WIN32)
        if (const char* appData = std::getenv("APPDATA"); appData && appData[0] != '\0')
            resDirs.push_back(std::filesystem::path(appData) / "Dusk Audio" / "GrooveMind" / "Resources");
#elif defined(__APPLE__)
        if (!home.empty())
            resDirs.push_back(home / "Library" / "Application Support" / "Dusk Audio" / "GrooveMind" / "Resources");
#endif
        if (!home.empty())
            resDirs.push_back(home / ".local" / "share" / "Dusk Audio" / "GrooveMind" / "Resources");
        resDirs.push_back(std::filesystem::path("/usr/share/groovemind/Resources"));

        for (const auto& dir : resDirs)
        {
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec))
                continue;
            const auto statsFile = dir / "timing_stats.json";
            if (std::filesystem::is_regular_file(statsFile, ec))
                engine_.loadFeelStats(statsFile);
            if (engine_.getTelemetry().gmdStatsLoaded)
                break;
        }

        // Scan MiniPak (.gmpak) expansions & Dusk Studio's managed SFZ drum library
        // across module-relative and platform-standard user directories.
        std::vector<std::filesystem::path> pakDirs = {
            modDir / "Expansions",
            modDir.parent_path() / "Expansions",
            modDir.parent_path().parent_path() / "Expansions",
        };
#if defined(_WIN32)
        if (const char* appData = std::getenv("APPDATA"); appData && appData[0] != '\0')
            pakDirs.push_back(std::filesystem::path(appData) / "Dusk Audio" / "GrooveMind" / "Expansions");
#elif defined(__APPLE__)
        if (!home.empty())
            pakDirs.push_back(home / "Library" / "Application Support" / "Dusk Audio" / "GrooveMind" / "Expansions");
#endif
        if (!home.empty())
        {
            pakDirs.push_back(home / ".local" / "share" / "Dusk Audio" / "GrooveMind" / "Expansions");
            pakDirs.push_back(home / "Documents" / "Dusk Audio" / "GrooveMind" / "Expansions");
        }
        for (const auto& dir : pakDirs)
            engine_.scanExpansions(dir);

        engine_.refreshSfzKits();
    }

    static constexpr uint32_t kFallbackFrames = 8192;
    const bool isAudioUnit_ = std::strcmp(getPluginFormatName(), "AudioUnit") == 0;
    DrummerEngine engine_;
    CycleTracker cycle_;
    MidiEventBuffer midiOutBuf_;
    std::array<std::array<float, kFallbackFrames>, kNumMixerBuses * 2> fallbackSilent_{};
    std::atomic<uint32_t> preparedBlockSize_{ 1024 };
    double   fallbackPpq_ = 0.0;
    bool     fallbackPlaying_ = false;
    uint64_t lastFallbackFrame_ = 0;
    uint64_t lastFallbackFrames_ = 0;
    double   fallbackFrameSr_ = 0.0;
};

Plugin* createPlugin()
{
    return new GrooveMindPlugin();
}

END_NAMESPACE_DAF

groovemind::DrummerEngine* grooveMindGetEngine(void* pluginPtr) noexcept
{
    if (pluginPtr == nullptr)
        return nullptr;
    return static_cast<DAF_NAMESPACE::GrooveMindPlugin*>(pluginPtr)->getEngine();
}
