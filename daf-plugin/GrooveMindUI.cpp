// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
// Third-party components (DAF — ISC; Dear ImGui — MIT; dusk-fizz — BSD-2-Clause)
// are attributed in THIRD_PARTY_LICENSES.md.
//
// GrooveMindUI.cpp — Streamlined 5-tab studio workstation UI (DAF / Dear ImGui):
//   1. Play & 3D Kit   — Interactive orbitable 3D drum kit, Style/Drummer, XY Pad,
//                        Feel & Pocket, Push/Pull, Layer toggles, Fills, Follow Mode
//   2. Arranger        — Part-based song timeline, Transition & Repetition fills,
//                        LiveLoop capture/re-roll, Standard MIDI File export
//   3. Limb Editor     — 4-limb (RH/LH/RF/LF) bar editor with layer coloring
//   4. Mixer & SFZ     — 8-stereo-output console (3-band EQ, Comp+GR, Delay) & SFZ status
//   5. MIDI & Paks     — 128-CC controller map + MIDI Learn, MiniPaks & Dusk Studio SFZ Kits

#include "DafUI.hpp"
#include "DuskImGuiFont.hpp"
#include "DuskImGuiTextInput.hpp"
#include "DuskImGuiWidgets.hpp"
#include "DuskSupportersOverlay.hpp"
#include "GrooveMindAccess.hpp"
#include "GrooveMindFontRegular.inc"
#include "GrooveMindFontSemiBold.inc"
#include "GrooveMindParams.hpp"
#include "GrooveMindVersion.hpp"
#include "Kit3DView.hpp"
#include "util/CrashLog.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

START_NAMESPACE_DAF

using namespace groovemind;

namespace
{
constexpr float kDesignW = 1080.0f;
constexpr float kDesignH = 680.0f;

constexpr ImU32 kColGround    = IM_COL32( 15,  16,  19, 255);
constexpr ImU32 kColHeader    = IM_COL32( 20,  21,  25, 255);
constexpr ImU32 kColCard      = IM_COL32( 26,  27,  32, 255);
constexpr ImU32 kColCardEdge  = IM_COL32( 56,  58,  66, 255);
constexpr ImU32 kColWell      = IM_COL32( 14,  15,  18, 255);
constexpr ImU32 kColWhite     = IM_COL32(240, 237, 226, 255);
constexpr ImU32 kColLabel     = IM_COL32(164, 165, 170, 255);
constexpr ImU32 kColDim       = IM_COL32(112, 114, 120, 255);
constexpr ImU32 kColAmber     = IM_COL32(255, 171,  65, 255);
constexpr ImU32 kColAmberDeep = IM_COL32(106,  66,  20, 255);
constexpr ImU32 kColTeal      = IM_COL32( 62, 199, 184, 255);
constexpr ImU32 kColCoral     = IM_COL32(240,  93,  94, 255);
constexpr ImU32 kColSky       = IM_COL32(100, 181, 246, 255);
constexpr ImU32 kColGreen     = IM_COL32( 84, 210, 120, 255);
constexpr ImU32 kColBtn       = IM_COL32( 40,  42,  49, 255);
constexpr ImU32 kColBtnHot    = IM_COL32( 66,  58,  46, 255);

constexpr ImU32 kLayerColors[4] = {
    kColTeal,  // Groove
    kColAmber, // Accent
    kColCoral, // Fill
    kColSky    // UserEdit
};

constexpr ImU32 kSectionColors[7] = {
    IM_COL32( 74, 118, 168, 255), // Intro
    IM_COL32( 58, 146, 136, 255), // Verse
    IM_COL32(174, 128,  52, 255), // Pre-Chorus
    IM_COL32(214, 114,  48, 255), // Chorus
    IM_COL32(142,  86, 164, 255), // Bridge
    IM_COL32( 82,  94, 112, 255), // Breakdown
    IM_COL32( 96, 120,  96, 255)  // Outro
};

void textCol(ImU32 col, const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextV(fmt, args);
    ImGui::PopStyleColor();
    va_end(args);
}
} // namespace

class GrooveMindUI : public UI, public duskdaf::ParamHost
{
public:
    void beginEdit(uint32_t idx) override { editParameter(idx, true); }
    void endEdit(uint32_t idx) override   { editParameter(idx, false); }
    void setParam(uint32_t idx, float value) override
    {
        if (idx >= PARAM_COUNT || !std::isfinite(value))
            return;
        const float v = normalizeParamValue(idx, value);
        values_[idx] = v;
        setParameterValue(idx, v);
    }

    GrooveMindUI()
        : UI(DAF_UI_DEFAULT_WIDTH, DAF_UI_DEFAULT_HEIGHT)
    {
        supportersOverlay_.setActionLink("Open crash log folder",
                                         [] { DuskCrashLog::openLogFolder(); });
        for (uint32_t i = 0; i < PARAM_COUNT; ++i)
            values_[i] = kParamSpecs[i].def;

        setGeometryConstraints(900, 580, false);

        static constexpr float kBoldSizes[] = { 12.0f, 14.0f, 16.0f, 18.0f, 20.0f, 24.0f };
        static constexpr float kRegSizes[]  = { 12.0f, 13.0f, 14.0f, 16.0f, 18.0f };

        GLint maxTextureSize = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
        if (const char* const forced = std::getenv("DUSK_GL_MAX_TEXTURE"))
        {
            const int v = std::atoi(forced);
            if (v > 0) maxTextureSize = static_cast<GLint>(v);
        }

        const duskdaf::EmbeddedFontRequest fontRequests[2] = {
            { kGmFontSemiBold, kGmFontSemiBold_len, kBoldSizes,
              static_cast<int>(sizeof(kBoldSizes) / sizeof(kBoldSizes[0])) },
            { kGmFontRegular, kGmFontRegular_len, kRegSizes,
              static_cast<int>(sizeof(kRegSizes) / sizeof(kRegSizes[0])) },
        };
        duskdaf::CrispFontSet fontSets[2];
        duskdaf::loadEmbeddedCrispFontSets(fontRequests, 2, fontSets, 1.0f,
                                           static_cast<int>(maxTextureSize));
        boldFonts_    = fontSets[0];
        regularFonts_ = fontSets[1];
        labelFont_    = boldFonts_.pick(14.0f * getScaleFactor());

        duskdaf::Palette pal;
        pal.white    = kColWhite;
        pal.whiteDim = kColLabel;
        pal.accent   = kColAmber;
        pal.ledOn    = kColGreen;
        pal.ledGlow  = IM_COL32(84, 210, 120, 72);
        pal.ledOff   = IM_COL32(42, 46, 44, 255);
        panel_.setPalette(pal);
        panel_.setFontSet(boldFonts_);
    }

    ~GrooveMindUI() override = default;

protected:
    void parameterChanged(uint32_t index, float value) override
    {
        if (index >= PARAM_COUNT || !std::isfinite(value))
            return;
        if (index == PARAM_FILL_TRIGGER)
            return;
        values_[index] = normalizeParamValue(index, value);
    }

    void stateChanged(const char* /*key*/, const char* /*value*/) override {}

    void uiFileBrowserSelected(const char* filename) override
    {
        if (filename == nullptr || filename[0] == '\0')
        {
            pendingMidiBytes_.clear();
            browserAction_ = BrowserAction::None;
            return;
        }

        const auto path = std::filesystem::u8path(filename);
        if (browserAction_ == BrowserAction::LoadSfz)
        {
            setState("kit_keymap", "auto");
            setState("sfz_kit_path", filename);
            statusMessage_ = "Loading SFZ kit: " + path.filename().u8string();
        }
        else if (browserAction_ == BrowserAction::ExportMidi && !pendingMidiBytes_.empty())
        {
            if (MidiFileWriter::writeBytesToFile(path, pendingMidiBytes_))
                statusMessage_ = "Exported MIDI: " + path.filename().u8string();
            else
                statusMessage_ = "Failed to write MIDI file.";
            pendingMidiBytes_.clear();
        }
        browserAction_ = BrowserAction::None;
    }

    void onImGuiDisplay() override
    {
        const float winW = static_cast<float>(getWidth());
        const float winH = static_cast<float>(getHeight());
        s_ = std::clamp(std::min(winW / kDesignW, winH / kDesignH), 0.80f, 2.0f);
        panel_.begin(s_, ImVec2(0, 0), labelFont_, this);

        DrummerEngine* eng = getEngine();
        EngineTelemetrySnapshot tel{};
        SfzSamplerTelemetry sfzTel{};
        if (eng != nullptr)
        {
            tel    = eng->getTelemetry();
            sfzTel = eng->sampler().getTelemetry();
        }

        ImFont* bodyFont = regularFonts_.pick(14.0f * s_);
        if (bodyFont != nullptr) ImGui::PushFont(bodyFont);

        ImGui::PushStyleColor(ImGuiCol_WindowBg,        kColGround);
        ImGui::PushStyleColor(ImGuiCol_ChildBg,         kColCard);
        ImGui::PushStyleColor(ImGuiCol_PopupBg,         kColWell);
        ImGui::PushStyleColor(ImGuiCol_Text,            kColWhite);
        ImGui::PushStyleColor(ImGuiCol_TextDisabled,    kColDim);
        ImGui::PushStyleColor(ImGuiCol_Border,          kColCardEdge);
        ImGui::PushStyleColor(ImGuiCol_FrameBg,         kColBtn);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,  kColBtnHot);
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive,   kColAmberDeep);
        ImGui::PushStyleColor(ImGuiCol_Button,          kColBtn);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,   kColBtnHot);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,    kColAmberDeep);
        ImGui::PushStyleColor(ImGuiCol_Header,          kColAmberDeep);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered,   IM_COL32(126, 78, 28, 255));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive,    IM_COL32(150, 96, 32, 255));
        ImGui::PushStyleColor(ImGuiCol_SliderGrab,      kColAmber);
        ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,kColWhite);
        ImGui::PushStyleColor(ImGuiCol_CheckMark,       kColAmber);
        ImGui::PushStyleColor(ImGuiCol_Tab,             IM_COL32(30, 32, 38, 255));
        ImGui::PushStyleColor(ImGuiCol_TabHovered,      kColBtnHot);
        ImGui::PushStyleColor(ImGuiCol_TabActive,       kColAmberDeep);

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * s_, 8.0f * s_));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,  ImVec2(7.0f * s_, 4.0f * s_));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,   ImVec2(7.0f * s_, 5.0f * s_));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(winW, winH));
        ImGui::Begin("GrooveMindRoot", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoScrollbar);

        ImGui::BeginDisabled(showSupporters_);
        drawHeaderBar(eng, tel, sfzTel);

        ImGui::Spacing();
        const float footerH = 24.0f * s_;
        const float bodyH   = std::max(200.0f, ImGui::GetContentRegionAvail().y - footerH - 4.0f * s_);

        if (ImGui::BeginChild("##MainTabArea", ImVec2(0, bodyH), false, ImGuiWindowFlags_NoScrollbar))
        {
            if (ImGui::BeginTabBar("##GrooveMindTabs"))
            {
                if (ImGui::BeginTabItem("Play & 3D Kit"))
                {
                    drawPlayAnd3DKitTab(eng, tel);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Arranger & LiveLoop"))
                {
                    drawArrangerTab(eng, tel);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Limb Bar Editor"))
                {
                    drawLimbEditorTab(eng, tel);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("8-Bus Mixer & SFZ"))
                {
                    drawMixerAndSfzTab(eng, tel, sfzTel);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("MIDI Map & Paks"))
                {
                    drawMidiAndPaksTab(eng, sfzTel);
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }
        ImGui::EndChild();

        drawFooterBar(tel, sfzTel);
        drawFallbackMidiSaveModal();
        drawFallbackSfzLoadModal();
        ImGui::EndDisabled();

        duskdaf::drawSupportersOverlay(panel_, ImGui::GetWindowDrawList(),
                                       kDesignW, kDesignH, showSupporters_,
                                       "GrooveMind", GM_VERSION_STRING, &supportersOverlay_);

        ImGui::End();
        ImGui::PopStyleVar(5);
        ImGui::PopStyleColor(21);
        if (bodyFont != nullptr) ImGui::PopFont();
    }

private:
    enum class BrowserAction { None, LoadSfz, ExportMidi };

    DrummerEngine* getEngine() const noexcept
    {
       #if DAF_PLUGIN_WANT_DIRECT_ACCESS
        if (grooveMindGetEngine != nullptr)
            if (void* const inst = getPluginInstancePointer())
                return grooveMindGetEngine(inst);
       #endif
        return nullptr;
    }

    void drawParamSlider(const char* label, uint32_t paramIdx, const char* fmt = "%.0f%%", float displayScale = 100.0f)
    {
        const auto& spec = kParamSpecs[paramIdx];
        float v = values_[paramIdx];
        float disp = v * displayScale;
        if (ImGui::SliderFloat(label, &disp, spec.min * displayScale, spec.max * displayScale, fmt))
        {
            setParam(paramIdx, disp / displayScale);
        }
        if (ImGui::IsItemActivated())   editParameter(paramIdx, true);
        if (ImGui::IsItemDeactivated()) editParameter(paramIdx, false);
    }

    void triggerMidiExport(std::vector<uint8_t> bytes, const char* defaultFileName)
    {
        if (bytes.empty())
        {
            statusMessage_ = "Nothing to export.";
            return;
        }
        pendingMidiBytes_ = std::move(bytes);
        browserAction_ = BrowserAction::ExportMidi;
       #if DAF_UI_FILE_BROWSER
        FileBrowserOptions opts;
        opts.saving      = true;
        opts.title       = "Export GrooveMind MIDI";
        opts.defaultName = defaultFileName;
        if (openFileBrowser(opts))
            return;
       #endif
        // Fallback modal save path when no desktop portal is available.
        std::filesystem::path dir = std::filesystem::current_path();
        if (const char* home = std::getenv("HOME"); home && *home)
            dir = std::filesystem::u8path(home);
        const std::string full = (dir / defaultFileName).u8string();
        std::snprintf(fallbackSavePath_.data(), fallbackSavePath_.size(), "%s", full.c_str());
        openFallbackSaveModal_ = true;
    }

    void openSfzLoadDialog()
    {
        browserAction_ = BrowserAction::LoadSfz;
       #if DAF_UI_FILE_BROWSER
        FileBrowserOptions opts;
        opts.saving = false;
        opts.title  = "Load SFZ Drum Kit";
        if (openFileBrowser(opts))
            return;
       #endif
        // Manual-path fallback when no desktop portal/file browser is available.
        std::filesystem::path dir = std::filesystem::current_path();
        if (const char* home = std::getenv("HOME"); home && *home)
            dir = std::filesystem::u8path(home);
        const std::string full = (dir / "kit.sfz").u8string();
        std::snprintf(fallbackSfzPath_.data(), fallbackSfzPath_.size(), "%s", full.c_str());
        openFallbackSfzModal_ = true;
    }

    void drawFallbackSfzLoadModal()
    {
        if (openFallbackSfzModal_)
        {
            ImGui::OpenPopup("Load SFZ Kit");
            openFallbackSfzModal_ = false;
        }
        if (ImGui::BeginPopupModal("Load SFZ Kit", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("Path to .sfz drum kit:");
            ImGui::SetNextItemWidth(440.0f * s_);
            ImGui::InputText("##SfzPath", fallbackSfzPath_.data(), fallbackSfzPath_.size());
            if (ImGui::Button("Load", ImVec2(100.0f * s_, 0)))
            {
                const std::filesystem::path p = std::filesystem::u8path(fallbackSfzPath_.data());
                std::error_code ec;
                if (!std::filesystem::is_regular_file(p, ec))
                {
                    statusMessage_ = "SFZ kit file not found.";
                }
                else
                {
                    setState("kit_keymap", "auto");
                    setState("sfz_kit_path", p.u8string().c_str());
                    statusMessage_ = "Loading SFZ kit: " + p.filename().u8string();
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(100.0f * s_, 0)))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }

    void drawFallbackMidiSaveModal()
    {
        if (openFallbackSaveModal_)
        {
            ImGui::OpenPopup("Export MIDI File");
            openFallbackSaveModal_ = false;
        }
        if (ImGui::BeginPopupModal("Export MIDI File", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("Save Standard MIDI File (.mid):");
            ImGui::SetNextItemWidth(440.0f * s_);
            ImGui::InputText("##MidiPath", fallbackSavePath_.data(), fallbackSavePath_.size());
            if (ImGui::Button("Save", ImVec2(100.0f * s_, 0)))
            {
                const auto p = std::filesystem::u8path(fallbackSavePath_.data());
                if (MidiFileWriter::writeBytesToFile(p, pendingMidiBytes_))
                    statusMessage_ = "Exported MIDI: " + p.filename().u8string();
                else
                    statusMessage_ = "Could not write MIDI file.";
                pendingMidiBytes_.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(100.0f * s_, 0)))
            {
                pendingMidiBytes_.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }

    // -------------------------------------------------------------------------
    // Persistent Top Header Bar
    // -------------------------------------------------------------------------
    void drawHeaderBar(DrummerEngine* eng, const EngineTelemetrySnapshot& tel, const SfzSamplerTelemetry& sfz)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kColHeader);
        if (ImGui::BeginChild("##HeaderBar", ImVec2(0, 46.0f * s_), true, ImGuiWindowFlags_NoScrollbar))
        {
            // Nameplate button (click opens Dusk Audio Supporters overlay)
            ImFont* titleFont = boldFonts_.pick(19.0f * s_);
            if (titleFont) ImGui::PushFont(titleFont);
            ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(34, 35, 42, 255));
            ImGui::PushStyleColor(ImGuiCol_Text, kColAmber);
            if (ImGui::Button("GROOVEMIND"))
                showSupporters_ = true;
            ImGui::PopStyleColor(2);
            if (titleFont) ImGui::PopFont();

            ImGui::SameLine();
            textCol(kColDim, "v%s", GM_VERSION_STRING);

            ImGui::SameLine(0, 14.0f * s_);

            // Preview Play / Stop toggle
            const bool playing = values_[PARAM_INTERNAL_PLAY] >= 0.5f;
            ImGui::PushStyleColor(ImGuiCol_Button, playing ? IM_COL32(46, 132, 74, 255) : kColBtn);
            if (ImGui::Button(playing ? "STOP" : "PLAY", ImVec2(62.0f * s_, 0)))
                setParam(PARAM_INTERNAL_PLAY, playing ? 0.0f : 1.0f);
            ImGui::PopStyleColor();

            ImGui::SameLine();

            // LiveLoop Toggle
            const bool llOn = values_[PARAM_LIVELOOP_ENABLED] >= 0.5f;
            ImGui::PushStyleColor(ImGuiCol_Button, llOn ? kColAmberDeep : kColBtn);
            if (ImGui::Button(llOn ? "LIVELOOP ON" : "LIVELOOP", ImVec2(96.0f * s_, 0)))
            {
                if (!llOn && eng != nullptr)
                {
                    EngineCommand cmd;
                    cmd.kind = EngineCommandKind::CaptureLiveLoop;
                    eng->postCommand(cmd);
                }
                setParam(PARAM_LIVELOOP_ENABLED, llOn ? 0.0f : 1.0f);
            }
            ImGui::PopStyleColor();

            ImGui::SameLine();

            // Instant Fill Trigger
            ImGui::PushStyleColor(ImGuiCol_Button, tel.inFill ? IM_COL32(180, 68, 62, 255) : kColBtn);
            if (ImGui::Button("FILL!", ImVec2(56.0f * s_, 0)))
            {
                setParam(PARAM_FILL_TRIGGER, 1.0f);
                setParam(PARAM_FILL_TRIGGER, 0.0f);
            }
            ImGui::PopStyleColor();

            ImGui::SameLine(0, 14.0f * s_);

            // Active SFZ Kit quick selector + Browse button
            textCol(kColLabel, "Kit:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(210.0f * s_);
            const char* curKitLabel = sfz.loadingInProgress ? "Loading SFZ..."
                                    : (!sfz.kitName.empty() ? sfz.kitName.c_str() : "Built-In Acoustic 4xRR");
            if (ImGui::BeginCombo("##KitQuickCombo", curKitLabel))
            {
                if (ImGui::Selectable("Built-In Acoustic 4xRR (Synth)", !sfz.sfzLoaded))
                {
                    setState("sfz_kit_path", "");
                    statusMessage_ = "Switched to built-in 4xRR acoustic fallback kit.";
                }
                if (eng != nullptr)
                {
                    const auto& kits = eng->expansions().kits();
                    for (size_t i = 0; i < kits.size(); ++i)
                    {
                        const auto& k = kits[i];
                        const std::string row = k.name + "  [" + k.source + "]";
                        const bool isCur = (sfz.sfzLoaded && sfz.kitPath == k.sfzPath.u8string());
                        if (ImGui::Selectable(row.c_str(), isCur))
                        {
                            setState("kit_keymap", k.keymapHint == KitKeymap::SMDrums ? "smdrums" : "gm");
                            setState("sfz_kit_path", k.sfzPath.u8string().c_str());
                            statusMessage_ = "Loading SFZ kit: " + k.name;
                        }
                    }
                }
                ImGui::EndCombo();
            }

            ImGui::SameLine();
            if (ImGui::Button("Load SFZ..."))
                openSfzLoadDialog();

            ImGui::SameLine();
            if (ImGui::Button("Export MIDI"))
                ImGui::OpenPopup("##ExportMidiMenu");
            if (ImGui::BeginPopup("##ExportMidiMenu"))
            {
                if (eng != nullptr)
                {
                    if (ImGui::MenuItem("Export Active Bar (.mid)"))
                        triggerMidiExport(eng->exportCurrentBarMidi(), "groovemind_bar.mid");
                    if (ImGui::MenuItem("Export LiveLoop (.mid)"))
                        triggerMidiExport(eng->exportLiveLoopMidi(), "groovemind_liveloop.mid");
                    if (ImGui::MenuItem("Export Full Arrangement (.mid)"))
                        triggerMidiExport(eng->exportArrangementMidi(), "groovemind_arrangement.mid");
                }
                ImGui::EndPopup();
            }

            // Right-aligned live transport readout
            ImGui::SameLine();
            char posBuf[96];
            std::snprintf(posBuf, sizeof(posBuf), "%.1f BPM | Bar %d.%d | %s",
                          tel.bpm, tel.currentBar + 1,
                          static_cast<int>(tel.beatInBar) + 1,
                          kSectionNames[std::clamp(tel.sectionIndex, 0, static_cast<int>(kNumSections) - 1)]);
            const float avail = ImGui::GetContentRegionAvail().x;
            const float txtW  = ImGui::CalcTextSize(posBuf).x;
            if (avail > txtW + 8.0f)
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - txtW - 4.0f);
            textCol(tel.playing ? kColGreen : kColLabel, "%s", posBuf);
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    // -------------------------------------------------------------------------
    // Tab 1: Play & Real-Time 3D Drum Kit
    // -------------------------------------------------------------------------
    void drawPlayAnd3DKitTab(DrummerEngine* eng, const EngineTelemetrySnapshot& tel)
    {
        const float availW = ImGui::GetContentRegionAvail().x;
        const float availH = ImGui::GetContentRegionAvail().y;
        const float leftW  = availW * 0.56f;

        // Left column: Real-time 3D Drum Kit + Piece Enables + Layer toggles
        if (ImGui::BeginChild("##Kit3DCol", ImVec2(leftW, availH), false))
        {
            const float kitH = std::max(260.0f * s_, availH - 118.0f * s_);
            if (ImGui::BeginChild("##Kit3DCard", ImVec2(0, kitH), true, ImGuiWindowFlags_NoScrollbar))
            {
                const ImVec2 p0 = ImGui::GetCursorScreenPos();
                const ImVec2 sz = ImGui::GetContentRegionAvail();
                const bool leftHanded = (eng != nullptr)
                    ? eng->drummers().get(tel.drummerIndex).leftHanded : false;

                const auto inter = kit3D_.render(ImGui::GetWindowDrawList(), p0, sz,
                                                 tel.pieceEnergy, tel.limbEnergy,
                                                 leftHanded, ImGui::GetIO().DeltaTime, s_);
                if (inter.clickedPiece && eng != nullptr)
                {
                    EngineCommand cmd;
                    cmd.kind = EngineCommandKind::AuditionPiece;
                    cmd.a    = static_cast<int>(inter.piece);
                    cmd.f0   = inter.auditionVel;
                    eng->postCommand(cmd);
                    editorBrushPiece_ = inter.piece;
                }
            }
            ImGui::EndChild();

            // Quick bar under 3D Kit: Kit Piece Enables + Procedural Layer Stacking + Camera Reset
            if (ImGui::BeginChild("##KitBottomStrip", ImVec2(0, 0), true, ImGuiWindowFlags_NoScrollbar))
            {
                auto toggleBtn = [&](const char* label, uint32_t paramIdx, ImU32 activeCol) {
                    const bool on = values_[paramIdx] >= 0.5f;
                    ImGui::PushStyleColor(ImGuiCol_Button, on ? activeCol : kColBtn);
                    if (ImGui::Button(label, ImVec2(68.0f * s_, 0)))
                        setParam(paramIdx, on ? 0.0f : 1.0f);
                    ImGui::PopStyleColor();
                };

                textCol(kColLabel, "Kit:");
                ImGui::SameLine();
                toggleBtn("Kick",    PARAM_KICK_ENABLED,    IM_COL32(168, 72, 54, 255)); ImGui::SameLine();
                toggleBtn("Snare",   PARAM_SNARE_ENABLED,   IM_COL32(168, 108, 42, 255)); ImGui::SameLine();
                toggleBtn("Hi-Hat",  PARAM_HIHAT_ENABLED,   IM_COL32(52, 134, 124, 255)); ImGui::SameLine();
                toggleBtn("Toms",    PARAM_TOMS_ENABLED,    IM_COL32(128, 74, 140, 255)); ImGui::SameLine();
                toggleBtn("Cymbals", PARAM_CYMBALS_ENABLED, IM_COL32(146, 126, 48, 255)); ImGui::SameLine();
                if (ImGui::Button("Reset 3D"))
                    kit3D_.resetCamera();

                // Simultaneous Safe Layering toggles (Groove + Accent + Fill)
                if (eng != nullptr)
                {
                    bool gOn = eng->grooveLayerEnabled();
                    bool aOn = eng->accentLayerEnabled();
                    bool fOn = eng->fillLayerEnabled();
                    bool changed = false;

                    textCol(kColLabel, "Safe Layers:");
                    ImGui::SameLine();
                    changed |= ImGui::Checkbox("Groove##Lyr", &gOn); ImGui::SameLine();
                    changed |= ImGui::Checkbox("Accent##Lyr", &aOn); ImGui::SameLine();
                    changed |= ImGui::Checkbox("Fill##Lyr",   &fOn);
                    if (changed)
                    {
                        EngineCommand cmd;
                        cmd.kind = EngineCommandKind::SetLayerFlags;
                        cmd.a    = (gOn ? 1 : 0) | (aOn ? 2 : 0) | (fOn ? 4 : 0);
                        eng->postCommand(cmd);
                    }
                    ImGui::SameLine(0, 14.0f * s_);
                    textCol(kColDim, "4-Limb Guard: %d conflicts resolved, %d re-stuck",
                                       tel.droppedConflicts, tel.reassignedLimbs);
                }
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::SameLine();

        // Right column: Style / Drummer / Section, XY Pad, Feel/Pocket/Push-Pull, Fills & Follow Mode
        if (ImGui::BeginChild("##ControlsCol", ImVec2(0, availH), false))
        {
            // Card 1: Style, Drummer & Section
            if (ImGui::BeginChild("##StyleCard", ImVec2(0, 108.0f * s_), true, ImGuiWindowFlags_NoScrollbar))
            {
                textCol(kColAmber, "STYLE & DRUMMER MODEL");
                const float colW = (ImGui::GetContentRegionAvail().x - 16.0f * s_) * 0.5f;

                ImGui::SetNextItemWidth(colW);
                const char* styleLabel = (eng != nullptr)
                    ? eng->styles().get(tel.styleIndex).name.c_str()
                    : kStyleNames[static_cast<int>(values_[PARAM_STYLE]) % kNumStyles];
                if (ImGui::BeginCombo("##StyleSel", styleLabel))
                {
                    const int n = eng ? eng->styles().count() : kNumStyles;
                    for (int i = 0; i < n; ++i)
                    {
                        const char* nm = eng ? eng->styles().get(i).name.c_str() : kStyleNames[i];
                        if (ImGui::Selectable(nm, i == tel.styleIndex))
                        {
                            if (i < kNumStyles)
                            {
                                if (eng != nullptr)
                                {
                                    EngineCommand cmd;
                                    cmd.kind = EngineCommandKind::SetExpansionStyleIndex;
                                    cmd.a = -1;
                                    eng->postCommand(cmd);
                                }
                                setParam(PARAM_STYLE, static_cast<float>(i));
                            }
                            else if (eng != nullptr)
                            {
                                EngineCommand cmd;
                                cmd.kind = EngineCommandKind::SetExpansionStyleIndex;
                                cmd.a = i;
                                eng->postCommand(cmd);
                            }
                        }
                    }
                    ImGui::EndCombo();
                }

                ImGui::SameLine();
                ImGui::SetNextItemWidth(colW);
                const char* drumLabel = (eng != nullptr)
                    ? eng->drummers().get(tel.drummerIndex).name.c_str()
                    : kDrummerNames[static_cast<int>(values_[PARAM_DRUMMER]) % kNumDrummers];
                if (ImGui::BeginCombo("##DrummerSel", drumLabel))
                {
                    const int n = eng ? eng->drummers().count() : kNumDrummers;
                    for (int i = 0; i < n; ++i)
                    {
                        const char* nm = eng ? eng->drummers().get(i).name.c_str() : kDrummerNames[i];
                        if (ImGui::Selectable(nm, i == tel.drummerIndex))
                        {
                            if (i < kNumDrummers)
                            {
                                if (eng != nullptr)
                                {
                                    EngineCommand cmd;
                                    cmd.kind = EngineCommandKind::SetExpansionDrummerIndex;
                                    cmd.a = -1;
                                    eng->postCommand(cmd);
                                }
                                setParam(PARAM_DRUMMER, static_cast<float>(i));
                            }
                            else if (eng != nullptr)
                            {
                                EngineCommand cmd;
                                cmd.kind = EngineCommandKind::SetExpansionDrummerIndex;
                                cmd.a = i;
                                eng->postCommand(cmd);
                            }
                        }
                    }
                    ImGui::EndCombo();
                }

                ImGui::SetNextItemWidth(colW);
                int secIdx = std::clamp(static_cast<int>(values_[PARAM_SECTION] + 0.5f), 0, static_cast<int>(kNumSections) - 1);
                if (ImGui::Combo("Section", &secIdx, kSectionNames, kNumSections))
                    setParam(PARAM_SECTION, static_cast<float>(secIdx));

                ImGui::SameLine();
                ImGui::SetNextItemWidth(colW - 55.0f * s_);
                int kitTone = std::clamp(static_cast<int>(values_[PARAM_KIT] + 0.5f), 0, static_cast<int>(kNumKits) - 1);
                if (ImGui::Combo("Tone", &kitTone, kKitNames, kNumKits))
                    setParam(PARAM_KIT, static_cast<float>(kitTone));
            }
            ImGui::EndChild();

            // Card 2: Complexity x Loudness XY Pad + Energy & Accent
            if (ImGui::BeginChild("##XYCard", ImVec2(0, 142.0f * s_), true, ImGuiWindowFlags_NoScrollbar))
            {
                const float padSz = 114.0f * s_;
                const ImVec2 p0 = ImGui::GetCursorScreenPos();
                const ImVec2 p1(p0.x + padSz, p0.y + padSz);
                ImDrawList* dl = ImGui::GetWindowDrawList();

                ImGui::InvisibleButton("##XYPad", ImVec2(padSz, padSz));
                const bool hov = ImGui::IsItemHovered();
                const bool act = ImGui::IsItemActive();
                if (ImGui::IsItemActivated())
                {
                    editParameter(PARAM_COMPLEXITY, true);
                    editParameter(PARAM_LOUDNESS, true);
                }
                if (act)
                {
                    const ImVec2 m = ImGui::GetIO().MousePos;
                    const float nx = std::clamp((m.x - p0.x) / padSz, 0.0f, 1.0f);
                    const float ny = std::clamp(1.0f - (m.y - p0.y) / padSz, 0.0f, 1.0f);
                    setParam(PARAM_COMPLEXITY, nx);
                    setParam(PARAM_LOUDNESS, ny);
                }
                if (ImGui::IsItemDeactivated())
                {
                    editParameter(PARAM_COMPLEXITY, false);
                    editParameter(PARAM_LOUDNESS, false);
                }

                dl->AddRectFilled(p0, p1, kColWell, 5.0f);
                dl->AddRect(p0, p1, hov || act ? kColAmber : kColCardEdge, 5.0f);
                dl->AddLine(ImVec2(p0.x + padSz * 0.5f, p0.y), ImVec2(p0.x + padSz * 0.5f, p1.y), IM_COL32(55, 58, 68, 130));
                dl->AddLine(ImVec2(p0.x, p0.y + padSz * 0.5f), ImVec2(p1.x, p0.y + padSz * 0.5f), IM_COL32(55, 58, 68, 130));
                const ImVec2 pt(p0.x + values_[PARAM_COMPLEXITY] * padSz,
                                p0.y + (1.0f - values_[PARAM_LOUDNESS]) * padSz);
                dl->AddCircleFilled(pt, 9.0f * s_, IM_COL32(255, 171, 65, 65));
                dl->AddCircleFilled(pt, 5.0f * s_, kColAmber);
                dl->AddText(ImVec2(p0.x + 4.0f, p0.y + 2.0f), kColDim, "LOUD");
                dl->AddText(ImVec2(p1.x - 40.0f * s_, p1.y - 16.0f * s_), kColDim, "BUSY");

                ImGui::SameLine(0, 10.0f * s_);
                ImGui::BeginGroup();
                textCol(kColAmber, "PERFORMANCE");
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
                drawParamSlider("##Energy", PARAM_ENERGY, "Energy %.0f%%");
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
                drawParamSlider("##Accent", PARAM_ACCENT_AMOUNT, "Accents %.0f%%");
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
                drawParamSlider("##FillInt", PARAM_FILL_INTENSITY, "Fill Int %.0f%%");

                const float halfW = (ImGui::GetContentRegionAvail().x - 6.0f * s_) * 0.5f;
                ImGui::SetNextItemWidth(halfW);
                int fm = std::clamp(static_cast<int>(values_[PARAM_FILL_MODE] + 0.5f), 0, static_cast<int>(kNumFillModes) - 1);
                if (ImGui::Combo("##FillMode", &fm, kFillModeNames, kNumFillModes))
                    setParam(PARAM_FILL_MODE, static_cast<float>(fm));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(halfW);
                int fl = std::clamp(static_cast<int>(values_[PARAM_FILL_LENGTH] + 0.5f), 0, static_cast<int>(kNumFillLengths) - 1);
                if (ImGui::Combo("##FillLen", &fl, kFillLengthNames, kNumFillLengths))
                    setParam(PARAM_FILL_LENGTH, static_cast<float>(fl));
                ImGui::EndGroup();
            }
            ImGui::EndChild();

            // Card 3: Advanced Feel Modeling (Pocket Delays, Push/Pull, Swing, Variations)
            if (ImGui::BeginChild("##FeelCard", ImVec2(0, 180.0f * s_), true, ImGuiWindowFlags_NoScrollbar))
            {
                textCol(kColAmber, "FEEL, POCKET & PUSH / PULL");
                const float w = (ImGui::GetContentRegionAvail().x - 8.0f * s_) * 0.5f;

                ImGui::SetNextItemWidth(w);
                drawParamSlider("##GrooveFeel", PARAM_GROOVE, "Groove %.0f%%");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(w);
                drawParamSlider("##Swing", PARAM_SWING, "Swing %.0f%%");

                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
                drawParamSlider("##PushPull", PARAM_PUSH_PULL, "Push/Pull %+.0f%%");

                if (eng != nullptr)
                {
                    float tVar = eng->timingVariation() * 100.0f;
                    float pVar = eng->powerVariation() * 100.0f;
                    bool varChanged = false;
                    ImGui::SetNextItemWidth(w);
                    varChanged |= ImGui::SliderFloat("##TimeVar", &tVar, 0.0f, 100.0f, "Time Var %.0f%%");
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(w);
                    varChanged |= ImGui::SliderFloat("##PowVar", &pVar, 0.0f, 100.0f, "Power Var %.0f%%");
                    if (varChanged)
                    {
                        EngineCommand cmd;
                        cmd.kind = EngineCommandKind::SetFeelVariations;
                        cmd.f0   = tVar * 0.01f;
                        cmd.f1   = pVar * 0.01f;
                        eng->postCommand(cmd);
                    }

                    // Sound-specific pocket delay trims (ms): Kick, Snare, Hi-Hat
                    const float thirdW = (ImGui::GetContentRegionAvail().x - 14.0f * s_) / 3.0f;
                    auto pocketSlider = [&](const char* id, const char* fmt, DrumFamily fam) {
                        float ms = eng->pocketTrimMs(fam);
                        ImGui::SetNextItemWidth(thirdW);
                        if (ImGui::SliderFloat(id, &ms, -20.0f, 20.0f, fmt))
                        {
                            EngineCommand cmd;
                            cmd.kind = EngineCommandKind::SetPocketTrim;
                            cmd.a    = static_cast<int>(fam);
                            cmd.f0   = ms;
                            eng->postCommand(cmd);
                        }
                    };
                    pocketSlider("##PktK", "Kick %+.1fms",  DrumFamily::Kick);  ImGui::SameLine();
                    pocketSlider("##PktS", "Snare %+.1fms", DrumFamily::Snare); ImGui::SameLine();
                    pocketSlider("##PktH", "Hat %+.1fms",   DrumFamily::HiHat);
                }
            }
            ImGui::EndChild();

            // Card 4: Audio Follow Mode
            if (ImGui::BeginChild("##FollowCard", ImVec2(0, 0), true, ImGuiWindowFlags_NoScrollbar))
            {
                bool folOn = values_[PARAM_FOLLOW_ENABLED] >= 0.5f;
                if (ImGui::Checkbox("Audio Follow Mode", &folOn))
                    setParam(PARAM_FOLLOW_ENABLED, folOn ? 1.0f : 0.0f);
                ImGui::SameLine();
                textCol(tel.followActive ? kColGreen : kColDim,
                                   tel.followActive ? "[LOCKED]" : "[IDLE]");

                const float w = (ImGui::GetContentRegionAvail().x - 8.0f * s_) * 0.5f;
                ImGui::SetNextItemWidth(w);
                drawParamSlider("##FolAmt", PARAM_FOLLOW_AMOUNT, "Amount %.0f%%");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(w);
                drawParamSlider("##FolSens", PARAM_FOLLOW_SENSITIVITY, "Sens %.0f%%");
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();
    }

    // -------------------------------------------------------------------------
    // Tab 2: Part-Based Song Arranger, LiveLoop & MIDI Export
    // -------------------------------------------------------------------------
    void drawArrangerTab(DrummerEngine* eng, const EngineTelemetrySnapshot& tel)
    {
        if (eng == nullptr)
        {
            ImGui::TextUnformatted("Engine bridge unavailable in split-process UI.");
            return;
        }

        const SongArranger arr = eng->getArrangerSnapshot();
        selectedPartIdx_ = std::clamp(selectedPartIdx_, 0, std::max(0, arr.partCount() - 1));

        // Top Control Strip: Arranger Enable, Add/Remove/Move Parts, LiveLoop Controls
        if (ImGui::BeginChild("##ArrTop", ImVec2(0, 74.0f * s_), true, ImGuiWindowFlags_NoScrollbar))
        {
            bool arrOn = values_[PARAM_ARRANGER_ENABLED] >= 0.5f;
            if (ImGui::Checkbox("Enable Part Arranger", &arrOn))
                setParam(PARAM_ARRANGER_ENABLED, arrOn ? 1.0f : 0.0f);

            ImGui::SameLine(0, 16.0f * s_);
            if (ImGui::Button("+ Add Part"))
            {
                EngineCommand cmd;
                cmd.kind = EngineCommandKind::AddArrangerPart;
                cmd.songPart = SongPart{};
                cmd.songPart.sectionIndex = 3; // Chorus
                cmd.songPart.bars = 8;
                eng->postCommand(cmd);
            }
            ImGui::SameLine();
            if (ImGui::Button("Move Left") && selectedPartIdx_ > 0)
            {
                EngineCommand cmd;
                cmd.kind = EngineCommandKind::MoveArrangerPart;
                cmd.a = selectedPartIdx_;
                cmd.b = selectedPartIdx_ - 1;
                eng->postCommand(cmd);
                --selectedPartIdx_;
            }
            ImGui::SameLine();
            if (ImGui::Button("Move Right") && selectedPartIdx_ + 1 < arr.partCount())
            {
                EngineCommand cmd;
                cmd.kind = EngineCommandKind::MoveArrangerPart;
                cmd.a = selectedPartIdx_;
                cmd.b = selectedPartIdx_ + 1;
                eng->postCommand(cmd);
                ++selectedPartIdx_;
            }
            ImGui::SameLine();
            if (ImGui::Button("Delete Part") && arr.partCount() > 1)
            {
                EngineCommand cmd;
                cmd.kind = EngineCommandKind::RemoveArrangerPart;
                cmd.a = selectedPartIdx_;
                eng->postCommand(cmd);
            }
            ImGui::SameLine();
            if (ImGui::Button("Reset Default"))
            {
                EngineCommand cmd;
                cmd.kind = EngineCommandKind::ResetArranger;
                eng->postCommand(cmd);
            }

            // LiveLoop & MIDI Export Row
            textCol(kColAmber, "LIVELOOP:");
            ImGui::SameLine();
            for (int bars : { 1, 2, 4 })
            {
                char lbl[16];
                std::snprintf(lbl, sizeof(lbl), "%d Bar%s", bars, bars > 1 ? "s" : "");
                const bool active = (tel.liveLoopBars == bars);
                ImGui::PushStyleColor(ImGuiCol_Button, active ? kColAmberDeep : kColBtn);
                if (ImGui::Button(lbl))
                {
                    EngineCommand cmd;
                    cmd.kind = EngineCommandKind::SetLiveLoopLength;
                    cmd.a = bars;
                    eng->postCommand(cmd);
                }
                ImGui::PopStyleColor();
                ImGui::SameLine();
            }
            if (ImGui::Button("Capture LiveLoop"))
            {
                EngineCommand cmd;
                cmd.kind = EngineCommandKind::CaptureLiveLoop;
                eng->postCommand(cmd);
                setParam(PARAM_LIVELOOP_ENABLED, 1.0f);
            }
            ImGui::SameLine();
            if (ImGui::Button("Re-Roll Take"))
            {
                EngineCommand cmd;
                cmd.kind = EngineCommandKind::RerollLiveLoop;
                eng->postCommand(cmd);
                setParam(PARAM_LIVELOOP_ENABLED, 1.0f);
            }
            ImGui::SameLine(0, 16.0f * s_);
            if (ImGui::Button("Export Song MIDI..."))
                triggerMidiExport(eng->exportArrangementMidi(), "groovemind_song.mid");
            ImGui::SameLine();
            if (ImGui::Button("Export LiveLoop MIDI..."))
                triggerMidiExport(eng->exportLiveLoopMidi(), "groovemind_liveloop.mid");
        }
        ImGui::EndChild();

        // Visual Song Part Timeline Strip
        if (ImGui::BeginChild("##ArrTimeline", ImVec2(0, 108.0f * s_), true, ImGuiWindowFlags_NoScrollbar))
        {
            textCol(kColLabel, "SONG TIMELINE (%d Parts, %d Total Bars) — Click a part to edit",
                               arr.partCount(), arr.totalBars());
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            const float totalW = std::max(100.0f, ImGui::GetContentRegionAvail().x);
            const float barH = 56.0f * s_;
            const int totalBars = std::max(1, arr.totalBars());
            ImDrawList* dl = ImGui::GetWindowDrawList();

            float x = p0.x;
            for (int i = 0; i < arr.partCount(); ++i)
            {
                const auto& pt = arr.part(i);
                const float w = std::max(36.0f * s_, totalW * (static_cast<float>(pt.bars) / static_cast<float>(totalBars)));
                const ImVec2 b0(x, p0.y + 4.0f);
                const ImVec2 b1(std::min(p0.x + totalW, x + w - 3.0f), p0.y + barH);

                ImGui::SetCursorScreenPos(b0);
                char btnId[32];
                std::snprintf(btnId, sizeof(btnId), "##PartBlock%d", i);
                if (ImGui::InvisibleButton(btnId, ImVec2(std::max(10.0f, b1.x - b0.x), barH - 4.0f)))
                    selectedPartIdx_ = i;

                const bool isSel = (i == selectedPartIdx_);
                const bool isCur = (tel.arrangerEnabled && i == tel.activePartIndex);
                const ImU32 baseCol = kSectionColors[std::clamp(pt.sectionIndex, 0, 6)];

                dl->AddRectFilled(b0, b1, baseCol, 5.0f);
                dl->AddRect(b0, b1, isSel ? kColAmber : (isCur ? kColWhite : IM_COL32(20, 20, 24, 220)),
                            5.0f, 0, isSel ? 2.6f : 1.4f);

                // Transition fill indicator notch on right edge
                if (pt.transitionFill && (b1.x - b0.x) > 16.0f)
                {
                    dl->AddRectFilled(ImVec2(b1.x - 7.0f * s_, b0.y + 2.0f), ImVec2(b1.x - 1.0f, b1.y - 2.0f),
                                      kColCoral, 2.0f);
                }

                // Live playhead cursor inside active part
                if (isCur && tel.playing)
                {
                    const float frac = (static_cast<float>(tel.barInPart) + static_cast<float>(tel.beatInBar) * 0.25f)
                                     / static_cast<float>(std::max(1, pt.bars));
                    const float px = b0.x + std::clamp(frac, 0.0f, 1.0f) * (b1.x - b0.x);
                    dl->AddLine(ImVec2(px, b0.y - 2.0f), ImVec2(px, b1.y + 2.0f), kColWhite, 2.4f);
                }

                char lbl[48];
                std::snprintf(lbl, sizeof(lbl), "%s\n%d bars", kSectionNames[std::clamp(pt.sectionIndex, 0, 6)], pt.bars);
                dl->AddText(ImVec2(b0.x + 6.0f * s_, b0.y + 8.0f * s_), kColWhite, lbl);
                x += w;
            }
        }
        ImGui::EndChild();

        // Selected Part Inspector (Transition Fill & Repetition Fill Controls)
        if (ImGui::BeginChild("##PartInspector", ImVec2(0, 0), true))
        {
            if (selectedPartIdx_ >= 0 && selectedPartIdx_ < arr.partCount())
            {
                SongPart pt = arr.part(selectedPartIdx_);
                bool changed = false;

                textCol(kColAmber, "PART #%d INSPECTOR  (%s)",
                                   selectedPartIdx_ + 1, kSectionNames[std::clamp(pt.sectionIndex, 0, 6)]);
                ImGui::Separator();

                ImGui::Columns(2, "##PartCols", false);
                changed |= ImGui::Combo("Section", &pt.sectionIndex, kSectionNames, kNumSections);
                changed |= ImGui::SliderInt("Bars", &pt.bars, 1, 32);

                bool customEnergy = pt.energyOverride >= 0.0f;
                if (ImGui::Checkbox("Override Energy", &customEnergy))
                {
                    pt.energyOverride = customEnergy ? 0.70f : -1.0f;
                    changed = true;
                }
                if (customEnergy)
                {
                    float ePct = pt.energyOverride * 100.0f;
                    if (ImGui::SliderFloat("Part Energy", &ePct, 5.0f, 100.0f, "%.0f%%"))
                    {
                        pt.energyOverride = ePct * 0.01f;
                        changed = true;
                    }
                }

                ImGui::NextColumn();
                textCol(kColCoral, "TRANSITION & REPETITION FILLS");
                changed |= ImGui::Checkbox("Transition Fill at Part End", &pt.transitionFill);
                if (pt.transitionFill)
                {
                    int lenIdx = (pt.transitionFillBeats <= 1) ? 0 : (pt.transitionFillBeats <= 2) ? 1 : (pt.transitionFillBeats <= 4) ? 2 : 3;
                    if (ImGui::Combo("Transition Fill Length", &lenIdx, kFillLengthNames, kNumFillLengths))
                    {
                        pt.transitionFillBeats = kFillLengthBeats[lenIdx];
                        changed = true;
                    }
                    float ti = pt.transitionIntensity * 100.0f;
                    if (ImGui::SliderFloat("Transition Fill Intensity", &ti, 10.0f, 100.0f, "%.0f%%"))
                    {
                        pt.transitionIntensity = ti * 0.01f;
                        changed = true;
                    }
                }

                changed |= ImGui::SliderInt("Repetition Fill Every N Bars (0=Off)", &pt.repetitionFillEvery, 0, 8);
                if (pt.repetitionFillEvery >= 2)
                {
                    changed |= ImGui::SliderInt("Repetition Fill Beats", &pt.repetitionFillBeats, 1, 4);
                    float ri = pt.repetitionIntensity * 100.0f;
                    if (ImGui::SliderFloat("Repetition Intensity", &ri, 10.0f, 100.0f, "%.0f%%"))
                    {
                        pt.repetitionIntensity = ri * 0.01f;
                        changed = true;
                    }
                }
                ImGui::Columns(1);

                if (changed)
                {
                    EngineCommand cmd;
                    cmd.kind = EngineCommandKind::UpdateArrangerPart;
                    cmd.a = selectedPartIdx_;
                    cmd.songPart = pt;
                    eng->postCommand(cmd);
                }
            }
        }
        ImGui::EndChild();
    }

    // -------------------------------------------------------------------------
    // Tab 3: Limb-Centric Bar Editor (RH / LH / RF / LF)
    // -------------------------------------------------------------------------
    void drawLimbEditorTab(DrummerEngine* eng, const EngineTelemetrySnapshot& tel)
    {
        if (eng == nullptr)
        {
            ImGui::TextUnformatted("Engine bridge unavailable in split-process UI.");
            return;
        }

        const ComposedBar bar = eng->getDisplayBarSnapshot();
        const UserBarEditSet edits = eng->getUserEditsSnapshot();
        const int steps = std::max(12, bar.subdivisions);

        // Editor Brush & Timing Toolbar
        if (ImGui::BeginChild("##LimbToolbar", ImVec2(0, 44.0f * s_), true, ImGuiWindowFlags_NoScrollbar))
        {
            textCol(kColAmber, "BRUSH PIECE:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(145.0f * s_);
            if (ImGui::BeginCombo("##BrushPiece", getPieceInfo(editorBrushPiece_).name))
            {
                for (int i = 0; i < kNumDrumPieces; ++i)
                {
                    const auto p = static_cast<DrumPiece>(i);
                    if (ImGui::Selectable(getPieceInfo(p).name, p == editorBrushPiece_))
                        editorBrushPiece_ = p;
                }
                ImGui::EndCombo();
            }

            ImGui::SameLine();
            ImGui::SetNextItemWidth(120.0f * s_);
            ImGui::SliderFloat("##BrushVel", &editorBrushVel_, 0.10f, 1.0f, "Vel %.2f");

            ImGui::SameLine();
            ImGui::SetNextItemWidth(130.0f * s_);
            ImGui::SliderFloat("##BrushTiming", &editorBrushNudgeMs_, -25.0f, 25.0f, "Nudge %+.1fms");

            ImGui::SameLine();
            if (ImGui::Button("Clear Edits"))
            {
                EngineCommand cmd;
                cmd.kind = EngineCommandKind::ClearLimbEdits;
                eng->postCommand(cmd);
            }

            ImGui::SameLine(0, 14.0f * s_);
            textCol(kColTeal, "Groove"); ImGui::SameLine();
            textCol(kColAmber, "Accent"); ImGui::SameLine();
            textCol(kColCoral, "Fill"); ImGui::SameLine();
            textCol(kColSky, "UserEdit");
        }
        ImGui::EndChild();

        // 4-Limb Interactive Grid
        if (ImGui::BeginChild("##LimbGrid", ImVec2(0, 0), true))
        {
            textCol(kColDim, "Left-click cell: Add/Toggle UserEdit hit   |   Right-click cell: Mute procedural hit   |   Grid: %d steps/bar",
                               steps);

            const ImVec2 avail = ImGui::GetContentRegionAvail();
            const float labelColW = 104.0f * s_;
            const float cellW = std::max(28.0f * s_, (avail.x - labelColW - 12.0f * s_) / static_cast<float>(steps));
            const float rowH  = std::max(64.0f * s_, (avail.y - 36.0f * s_) / 4.0f);
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();

            const int curStep = tel.playing
                ? std::clamp(static_cast<int>(tel.beatInBar / 4.0 * static_cast<double>(steps)), 0, steps - 1)
                : -1;

            // Step header numbers
            for (int st = 0; st < steps; ++st)
            {
                const float x = origin.x + labelColW + static_cast<float>(st) * cellW;
                const bool isBeat = (steps == 16) ? ((st % 4) == 0) : ((st % 3) == 0);
                char num[16];
                if (isBeat)
                    std::snprintf(num, sizeof(num), "B%d", (st / (steps / 4)) + 1);
                else
                    std::snprintf(num, sizeof(num), "%d", st + 1);
                dl->AddText(ImVec2(x + 4.0f, origin.y),
                            st == curStep ? kColAmber : (isBeat ? kColWhite : kColDim), num);
            }

            const float gridTop = origin.y + 20.0f * s_;

            for (int l = 0; l < kNumLimbs; ++l)
            {
                const auto limb = static_cast<Limb>(l);
                const float y0 = gridTop + static_cast<float>(l) * rowH;

                // Limb row label badge
                dl->AddRectFilled(ImVec2(origin.x, y0 + 2.0f),
                                  ImVec2(origin.x + labelColW - 6.0f, y0 + rowH - 4.0f),
                                  IM_COL32(32, 34, 42, 255), 5.0f);
                dl->AddText(ImVec2(origin.x + 8.0f * s_, y0 + rowH * 0.34f), kColWhite, kLimbNames[l]);

                for (int st = 0; st < steps; ++st)
                {
                    const float x0 = origin.x + labelColW + static_cast<float>(st) * cellW;
                    const ImVec2 c0(x0 + 1.0f, y0 + 2.0f);
                    const ImVec2 c1(x0 + cellW - 2.0f, y0 + rowH - 4.0f);
                    const bool isBeat = (steps == 16) ? ((st % 4) == 0) : ((st % 3) == 0);

                    // Find active event at (limb, step) in the composed bar.
                    const DrumEvent* foundEv = nullptr;
                    for (int e = 0; e < bar.count; ++e)
                    {
                        const auto& ev = bar.events[static_cast<size_t>(e)];
                        if (!ev.muted && ev.limb == limb && static_cast<int>(ev.stepIndex) == st)
                        {
                            foundEv = &ev;
                            break;
                        }
                    }
                    const UserLimbEdit* uEdit = edits.find(static_cast<uint8_t>(st), limb);
                    const bool userMuted = (uEdit != nullptr && uEdit->muteProcedural && !uEdit->addHit);

                    ImU32 bg = isBeat ? IM_COL32(30, 32, 39, 255) : IM_COL32(22, 24, 29, 255);
                    if (st == curStep)
                        bg = IM_COL32(46, 44, 34, 255);
                    dl->AddRectFilled(c0, c1, bg, 4.0f);
                    dl->AddRect(c0, c1, st == curStep ? kColAmber : IM_COL32(48, 50, 58, 200), 4.0f);

                    if (foundEv != nullptr)
                    {
                        const ImU32 col = kLayerColors[static_cast<size_t>(foundEv->layer) & 3u];
                        const float barTop = c1.y - std::clamp(foundEv->velocity, 0.12f, 1.0f) * (c1.y - c0.y - 4.0f);
                        dl->AddRectFilled(ImVec2(c0.x + 2.0f, barTop), ImVec2(c1.x - 2.0f, c1.y - 2.0f),
                                          (col & 0x00FFFFFFu) | 0xCC000000u, 3.0f);
                        const char* shortNm = getPieceInfo(foundEv->piece).shortName;
                        dl->AddText(ImVec2(c0.x + 4.0f, c0.y + 4.0f), kColWhite, shortNm);

                        // Subtle micro-timing offset indicator dot along top
                        const float normOff = std::clamp(foundEv->timingOffsetMs / 25.0f, -1.0f, 1.0f);
                        const float cx = 0.5f * (c0.x + c1.x) + normOff * (cellW * 0.34f);
                        dl->AddCircleFilled(ImVec2(cx, c0.y + rowH - 12.0f), 2.5f * s_, kColWhite);
                    }
                    else if (userMuted)
                    {
                        dl->AddText(ImVec2(c0.x + 6.0f, c0.y + rowH * 0.32f), kColDim, "MUTE");
                    }

                    // Cell click interaction
                    ImGui::SetCursorScreenPos(c0);
                    char cid[32];
                    std::snprintf(cid, sizeof(cid), "##LCell_%d_%d", l, st);
                    ImGui::InvisibleButton(cid, ImVec2(std::max(8.0f, c1.x - c0.x), std::max(8.0f, c1.y - c0.y)));
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
                    {
                        EngineCommand cmd;
                        if (uEdit != nullptr && uEdit->addHit)
                        {
                            cmd.kind = EngineCommandKind::RemoveLimbEdit;
                            cmd.a = st;
                            cmd.b = l;
                        }
                        else
                        {
                            cmd.kind = EngineCommandKind::UpsertLimbEdit;
                            cmd.limbEdit.step           = static_cast<uint8_t>(st);
                            cmd.limbEdit.limb           = limb;
                            // Keep foot lanes musical automatically if user clicks RF/LF
                            if (limb == Limb::RightFoot)      cmd.limbEdit.piece = DrumPiece::Kick;
                            else if (limb == Limb::LeftFoot)  cmd.limbEdit.piece = DrumPiece::HiHatPedal;
                            else                              cmd.limbEdit.piece = getPieceInfo(editorBrushPiece_).isFootPiece ? DrumPiece::Snare : editorBrushPiece_;
                            cmd.limbEdit.velocity       = editorBrushVel_;
                            cmd.limbEdit.timingOffsetMs = editorBrushNudgeMs_;
                            cmd.limbEdit.addHit         = true;
                            cmd.limbEdit.muteProcedural = false;
                            cmd.limbEdit.active         = true;
                        }
                        eng->postCommand(cmd);
                    }
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
                    {
                        EngineCommand cmd;
                        if (userMuted)
                        {
                            cmd.kind = EngineCommandKind::RemoveLimbEdit;
                            cmd.a = st;
                            cmd.b = l;
                        }
                        else
                        {
                            cmd.kind = EngineCommandKind::UpsertLimbEdit;
                            cmd.limbEdit.step           = static_cast<uint8_t>(st);
                            cmd.limbEdit.limb           = limb;
                            cmd.limbEdit.addHit         = false;
                            cmd.limbEdit.muteProcedural = true;
                            cmd.limbEdit.active         = true;
                        }
                        eng->postCommand(cmd);
                    }
                }
            }
        }
        ImGui::EndChild();
    }

    // -------------------------------------------------------------------------
    // Tab 4: 8-Stereo-Output Drum Mixer & SFZ Engine Telemetry
    // -------------------------------------------------------------------------
    void drawMixerAndSfzTab(DrummerEngine* eng, const EngineTelemetrySnapshot& tel, const SfzSamplerTelemetry& sfz)
    {
        if (eng == nullptr)
        {
            ImGui::TextUnformatted("Engine bridge unavailable in split-process UI.");
            return;
        }

        const float availH = ImGui::GetContentRegionAvail().y;
        const float bottomH = 112.0f * s_;
        const float stripsH = std::max(240.0f * s_, availH - bottomH - 6.0f * s_);

        // 8 Console Channel Strips (Main + Kick + Snare + Hi-Hat + Toms + OH + Room + Aux/Perc)
        if (ImGui::BeginChild("##MixerStrips", ImVec2(0, stripsH), false, ImGuiWindowFlags_NoScrollbar))
        {
            const float stripW = (ImGui::GetContentRegionAvail().x - 7.0f * 6.0f * s_) / 8.0f;
            auto& mix = eng->mixer();

            for (int b = 0; b < kNumMixerBuses; ++b)
            {
                if (b > 0) ImGui::SameLine(0, 6.0f * s_);
                char id[32];
                std::snprintf(id, sizeof(id), "##BusStrip%d", b);
                if (ImGui::BeginChild(id, ImVec2(stripW, stripsH), true, ImGuiWindowFlags_NoScrollbar))
                {
                    auto ch = mix.getChannelSettings(b);
                    const auto m = tel.mixerMeters[static_cast<size_t>(b)];

                    textCol(b == BUS_MAIN ? kColAmber : kColWhite, "%s", kMixerBusShortNames[b]);
                    ImGui::SameLine();
                    textCol(kColDim, "Out%d", b + 1);

                    // Mute / Solo / Route-to-Main
                    ImGui::PushStyleColor(ImGuiCol_Button, ch.mute ? kColCoral : kColBtn);
                    if (ImGui::SmallButton("M")) mix.setChannelMute(b, !ch.mute);
                    ImGui::PopStyleColor();
                    ImGui::SameLine();
                    if (b > 0)
                    {
                        ImGui::PushStyleColor(ImGuiCol_Button, ch.solo ? kColAmberDeep : kColBtn);
                        if (ImGui::SmallButton("S")) mix.setChannelSolo(b, !ch.solo);
                        ImGui::PopStyleColor();
                        ImGui::SameLine();
                        ImGui::PushStyleColor(ImGuiCol_Button, ch.routeToMain ? IM_COL32(42, 112, 92, 255) : kColBtn);
                        if (ImGui::SmallButton("MN")) mix.setChannelRouteToMain(b, !ch.routeToMain);
                        ImGui::PopStyleColor();
                    }

                    // Stereo Peak + GR Meter Bar
                    const ImVec2 mp0 = ImGui::GetCursorScreenPos();
                    const float mW = ImGui::GetContentRegionAvail().x;
                    const float mH = 12.0f * s_;
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    dl->AddRectFilled(mp0, ImVec2(mp0.x + mW, mp0.y + mH), kColWell, 2.0f);
                    const float lvl = std::clamp(std::max(m.peakL, m.peakR), 0.0f, 1.0f);
                    dl->AddRectFilled(mp0, ImVec2(mp0.x + mW * lvl, mp0.y + mH * 0.55f),
                                      lvl > 0.88f ? kColCoral : kColGreen, 2.0f);
                    const float grFrac = std::clamp(m.grDb / 18.0f, 0.0f, 1.0f);
                    dl->AddRectFilled(ImVec2(mp0.x + mW * (1.0f - grFrac), mp0.y + mH * 0.60f),
                                      ImVec2(mp0.x + mW, mp0.y + mH), kColAmber, 2.0f);
                    ImGui::Dummy(ImVec2(mW, mH + 2.0f));

                    // Gain & Pan
                    ImGui::SetNextItemWidth(mW);
                    if (ImGui::SliderFloat("##G", &ch.gainDb, -48.0f, 12.0f, "%+.1fdB"))
                    {
                        if (b == BUS_MAIN) setParam(PARAM_MAIN_GAIN_DB, ch.gainDb);
                        else mix.setChannelGainDb(b, ch.gainDb);
                    }
                    ImGui::SetNextItemWidth(mW);
                    if (ImGui::SliderFloat("##P", &ch.pan, -1.0f, 1.0f, "Pan %+.2f"))
                        mix.setChannelPan(b, ch.pan);

                    // 3-Band Drum EQ
                    textCol(kColTeal, "3-Band EQ");
                    bool eqChanged = false;
                    ImGui::SetNextItemWidth(mW);
                    eqChanged |= ImGui::SliderFloat("##EL", &ch.eqLowDb,  -12.0f, 12.0f, "Lo %+.1f");
                    ImGui::SetNextItemWidth(mW);
                    eqChanged |= ImGui::SliderFloat("##EM", &ch.eqMidDb,  -12.0f, 12.0f, "Mid %+.1f");
                    ImGui::SetNextItemWidth(mW);
                    eqChanged |= ImGui::SliderFloat("##EH", &ch.eqHighDb, -12.0f, 12.0f, "Hi %+.1f");
                    if (eqChanged) mix.setChannelEq(b, ch.eqLowDb, ch.eqMidDb, ch.eqHighDb);

                    // Drum Compressor
                    if (ImGui::Checkbox("Comp", &ch.compEnabled))
                        mix.setChannelCompEnabled(b, ch.compEnabled);
                    bool compChanged = false;
                    ImGui::SetNextItemWidth(mW);
                    compChanged |= ImGui::SliderFloat("##CT", &ch.compThresholdDb, -36.0f, 0.0f, "Th %.0f");
                    ImGui::SetNextItemWidth(mW);
                    compChanged |= ImGui::SliderFloat("##CR", &ch.compRatio, 1.0f, 12.0f, "%.1f:1");
                    if (compChanged) mix.setChannelComp(b, ch.compThresholdDb, ch.compRatio, ch.compMakeupDb);

                    // Delay Send
                    if (b > 0)
                    {
                        float snd = ch.delaySend * 100.0f;
                        ImGui::SetNextItemWidth(mW);
                        if (ImGui::SliderFloat("##DS", &snd, 0.0f, 100.0f, "Dly %.0f%%"))
                            mix.setChannelDelaySend(b, snd * 0.01f);
                    }
                }
                ImGui::EndChild();
            }
        }
        ImGui::EndChild();

        // Bottom Console Strip: Stereo Tempo-Synced Delay + SFZ Dynamic Layering & Accumulation
        const float halfW = (ImGui::GetContentRegionAvail().x - 8.0f * s_) * 0.5f;
        if (ImGui::BeginChild("##DelayPanel", ImVec2(halfW, 0), true, ImGuiWindowFlags_NoScrollbar))
        {
            textCol(kColAmber, "TEMPO-SYNCED STEREO DELAY");
            auto ds = eng->mixer().getDelaySettings();
            bool changed = false;
            changed |= ImGui::Checkbox("Enable", &ds.enabled);
            ImGui::SameLine();
            static constexpr const char* kSyncNames[] = { "1/16", "1/8", "1/8 Dotted", "1/4" };
            ImGui::SetNextItemWidth(110.0f * s_);
            changed |= ImGui::Combo("Sync", &ds.syncIndex, kSyncNames, 4);

            const float w = (ImGui::GetContentRegionAvail().x - 16.0f * s_) / 3.0f;
            float fbPct = ds.feedback * 100.0f;
            ImGui::SetNextItemWidth(w);
            if (ImGui::SliderFloat("##DlyFb", &fbPct, 0.0f, 85.0f, "FB %.0f%%")) { ds.feedback = fbPct * 0.01f; changed = true; }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(w);
            drawParamSlider("##DlyMix", PARAM_DELAY_MIX, "Mix %.0f%%");
            ImGui::SameLine();
            float ppPct = ds.pingPong * 100.0f;
            ImGui::SetNextItemWidth(w);
            if (ImGui::SliderFloat("##DlyPP", &ppPct, 0.0f, 100.0f, "Width %.0f%%")) { ds.pingPong = ppPct * 0.01f; changed = true; }

            if (changed) eng->mixer().setDelaySettings(ds);
        }
        ImGui::EndChild();

        ImGui::SameLine();
        if (ImGui::BeginChild("##SfzPanel", ImVec2(0, 0), true, ImGuiWindowFlags_NoScrollbar))
        {
            textCol(kColAmber, "SFZ ROUND-ROBIN SAMPLER & ACCUMULATION");
            const float w = (ImGui::GetContentRegionAvail().x - 10.0f * s_) * 0.5f;
            ImGui::SetNextItemWidth(w);
            drawParamSlider("##DynScale", PARAM_DYNAMIC_SCALING, "Dynamic Layers %.0f%%");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(w);
            drawParamSlider("##AccumAmt", PARAM_ACCUMULATION, "Drum Accum %.0f%%");

            int km = static_cast<int>(sfz.activeKeymap);
            ImGui::SetNextItemWidth(135.0f * s_);
            if (ImGui::Combo("Keymap", &km, kKeymapNames, 2))
            {
                setState("kit_keymap", km == 1 ? "smdrums" : "gm");
            }
            ImGui::SameLine();
            textCol(sfz.sfzLoaded ? kColGreen : kColLabel,
                               "Engine: %s | Regions: %d | Voices: %d | RR: %d | Wash: %.0f%%",
                               sfz.sfzLoaded ? "dusk-fizz SFZ" : "Built-In 4xRR",
                               sfz.regionCount, sfz.activeVoices, sfz.lastRoundRobin + 1,
                               sfz.cymbalWashLevel * 100.0f);
            if (!sfz.lastError.empty())
                textCol(kColCoral, "SFZ Error: %s", sfz.lastError.c_str());
        }
        ImGui::EndChild();
    }

    // -------------------------------------------------------------------------
    // Tab 5: Extensive MIDI Controller Mapping & Expansions / MiniPaks
    // -------------------------------------------------------------------------
    void drawMidiAndPaksTab(DrummerEngine* eng, const SfzSamplerTelemetry& sfz)
    {
        if (eng == nullptr)
        {
            ImGui::TextUnformatted("Engine bridge unavailable in split-process UI.");
            return;
        }

        const float halfW = (ImGui::GetContentRegionAvail().x - 8.0f * s_) * 0.5f;

        // Left: 128-CC MIDI Controller Mapping + MIDI Learn
        if (ImGui::BeginChild("##MidiMapCol", ImVec2(halfW, 0), true))
        {
            auto& mm = eng->midiMap();
            textCol(kColAmber, "MIDI CONTROLLER MAPPING & LEARN");
            if (ImGui::Button("Reset Defaults")) mm.resetDefaults();
            ImGui::SameLine();
            if (ImGui::Button("Clear All")) mm.clearAll();
            ImGui::SameLine();
            const int lastCc = mm.lastReceivedCc();
            textCol(kColDim, lastCc >= 0 ? "Last CC: %d" : "Last CC: --", lastCc);
            ImGui::Separator();

            const auto learning = mm.learningTarget();
            if (ImGui::BeginTable("##CcTable", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY))
            {
                ImGui::TableSetupColumn("Target", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("CC",     ImGuiTableColumnFlags_WidthFixed, 66.0f * s_);
                ImGui::TableSetupColumn("Learn",  ImGuiTableColumnFlags_WidthFixed, 110.0f * s_);
                ImGui::TableHeadersRow();

                for (int t = 0; t < kNumMidiTargets; ++t)
                {
                    const auto target = static_cast<MidiControlTarget>(t);
                    const int assigned = mm.ccForTarget(target);
                    const bool isLearning = (learning == target);

                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(kMidiTargetNames[t]);

                    ImGui::TableSetColumnIndex(1);
                    if (assigned >= 0) ImGui::Text("CC %d", assigned);
                    else               textCol(kColDim, "--");

                    ImGui::TableSetColumnIndex(2);
                    char lid[32];
                    std::snprintf(lid, sizeof(lid), isLearning ? "Listening...##%d" : "Learn##%d", t);
                    ImGui::PushStyleColor(ImGuiCol_Button, isLearning ? kColAmberDeep : kColBtn);
                    if (ImGui::SmallButton(lid))
                    {
                        if (isLearning) mm.cancelLearn();
                        else            mm.startLearn(target);
                    }
                    ImGui::PopStyleColor();
                    if (assigned >= 0)
                    {
                        ImGui::SameLine();
                        char uid[24];
                        std::snprintf(uid, sizeof(uid), "X##%d", t);
                        if (ImGui::SmallButton(uid))
                            mm.unmapTarget(target);
                    }
                }
                ImGui::EndTable();
            }
        }
        ImGui::EndChild();

        ImGui::SameLine();

        // Right: MiniPaks (.gmpak) & Dusk Studio SFZ Drum Kits
        if (ImGui::BeginChild("##PaksCol", ImVec2(0, 0), true))
        {
            textCol(kColAmber, "EXPANSIONS, MINIPAKS & DUSK STUDIO SFZ KITS");
            if (ImGui::Button("Refresh SFZ Library"))
            {
                eng->refreshSfzKits();
                statusMessage_ = "Refreshed Dusk Studio & system SFZ drum kits.";
            }
            ImGui::SameLine();
            if (ImGui::Button("Browse .sfz..."))
                openSfzLoadDialog();
            ImGui::Separator();

            const auto& paks = eng->expansions().loadedPaks();
            textCol(kColTeal, "Installed MiniPaks (.gmpak): %d", static_cast<int>(paks.size()));
            if (paks.empty())
                textCol(kColDim, "Drop .gmpak folders into Expansions/ to add Styles, Drummers & SFZ Kits.");
            for (const auto& pk : paks)
            {
                ImGui::BulletText("%s v%s (%s) — +%d styles, +%d drummers, +%d kits",
                                  pk.name.c_str(), pk.version.c_str(), pk.author.c_str(),
                                  pk.stylesAdded, pk.drummersAdded, pk.kitsAdded);
            }

            ImGui::Spacing();
            ImGui::Separator();
            const auto& kits = eng->expansions().kits();
            textCol(kColTeal, "Discovered SFZ Drum Kits (Dusk Studio & Local): %d", static_cast<int>(kits.size()));

            if (ImGui::BeginChild("##SfzKitList", ImVec2(0, 0), false))
            {
                for (size_t i = 0; i < kits.size(); ++i)
                {
                    const auto& k = kits[i];
                    const bool active = sfz.sfzLoaded && (sfz.kitPath == k.sfzPath.u8string());
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::PushStyleColor(ImGuiCol_Button, active ? IM_COL32(46, 132, 74, 255) : kColBtn);
                    if (ImGui::SmallButton(active ? "Loaded" : "Load"))
                    {
                        setState("kit_keymap", k.keymapHint == KitKeymap::SMDrums ? "smdrums" : "gm");
                        setState("sfz_kit_path", k.sfzPath.u8string().c_str());
                        statusMessage_ = "Loading SFZ kit: " + k.name;
                    }
                    ImGui::PopStyleColor();
                    ImGui::SameLine();
                    ImGui::Text("%s", k.name.c_str());
                    ImGui::SameLine();
                    textCol(kColDim, "[%s | %s]",
                                       k.source.c_str(),
                                       k.keymapHint == KitKeymap::SMDrums ? "SM Drums" : "GM");
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();
    }

    void drawFooterBar(const EngineTelemetrySnapshot& tel, const SfzSamplerTelemetry& sfz)
    {
        ImGui::Separator();
        textCol(kColDim, "DUSK AUDIO GROOVEMIND  |  8 Stereo Outputs (16 ch)  |  SFZ: %s%s  |  %s",
                           sfz.sfzLoaded ? sfz.kitName.c_str() : "Built-In 4xRR",
                           sfz.autoRoutedMultiOut ? " (Auto 8-Bus)" : "",
                           statusMessage_.empty()
                               ? (tel.gmdStatsLoaded ? "Feel Engine + GMD Pocket Reference active" : "Procedural Feel Engine active")
                               : statusMessage_.c_str());
    }

    std::array<float, PARAM_COUNT> values_{};
    Kit3DView                      kit3D_;
    DrumPiece                      editorBrushPiece_   = DrumPiece::Snare;
    float                          editorBrushVel_     = 0.85f;
    float                          editorBrushNudgeMs_ = 0.0f;
    int                            selectedPartIdx_    = 0;

    BrowserAction                  browserAction_ = BrowserAction::None;
    std::vector<uint8_t>           pendingMidiBytes_;
    std::array<char, 2048>         fallbackSavePath_{};
    bool                           openFallbackSaveModal_ = false;
    std::array<char, 2048>         fallbackSfzPath_{};
    bool                           openFallbackSfzModal_ = false;
    std::string                    statusMessage_;

    duskdaf::DuskPanel         panel_;
    duskdaf::CrispFontSet      boldFonts_;
    duskdaf::CrispFontSet      regularFonts_;
    ImFont*                    labelFont_ = nullptr;
    duskdaf::SupportersOverlay supportersOverlay_;
    bool                       showSupporters_ = false;
    float                      s_ = 1.0f;
};

UI* createUI()
{
    return new GrooveMindUI();
}

END_NAMESPACE_DAF
