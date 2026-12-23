// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
// Third-party components (DAF — ISC; Dear ImGui — MIT; dusk-fizz — BSD-2-Clause)
// are attributed in THIRD_PARTY_LICENSES.md.
//
// GrooveMindUI.cpp — The editor (DAF / Dear ImGui). It opens on the Drummer page: the region as it
// will be played on top, and below it
//   Main    — style and drummer, Complexity, Intensity, patterns, fills and swing
//   Details — feel, fill length, sounds, tempo feel, Follow
//   Manual  — typed-in kick & snare steps
// The More menu leads to the tools behind it:
//   Kit & Feel   — 3D drum kit, fine timing, free play
//   Song         — song parts and LiveLoop
//   Bar Editor   — single hits, hand by hand and foot by foot
//   Mixer        — eight stereo channels, delay, sampler
//   MIDI & Packs — controller map, expansions, SFZ kits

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
#include "GrooveMindWidgets.hpp"
#include "Kit3DView.hpp"
#include "util/CrashLog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <string>
#include <utility>
#include <vector>

START_NAMESPACE_DAF

using namespace groovemind;

namespace
{
constexpr float kDesignW = static_cast<float>(DAF_UI_DEFAULT_WIDTH);
constexpr float kDesignH = static_cast<float>(DAF_UI_DEFAULT_HEIGHT);
constexpr float kLeft    = 16.0f;
constexpr float kRight   = kDesignW - 16.0f;
constexpr float kBodyTop = 232.0f; // Drummer page, below the tabs
constexpr float kBottom  = kDesignH - 16.0f;
constexpr float kKitCardW = 580.0f; // Kit & Feel page: the 3D kit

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

// ImGui's slider as a bar that fills up, so that neither handle nor line covers the text.
// `centred` fills it from zero. A double-click brings back `def` if there is one.
bool barSlider(const char* id, float* value, float lo, float hi, const char* fmt, bool centred = false,
               float def = std::numeric_limits<float>::quiet_NaN())
{
    const float before = *value;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + ImGui::CalcItemWidth(), p0.y + ImGui::GetFrameHeight());
    const float  rounding = ImGui::GetStyle().FrameRounding;
    const auto   xOf = [&](float v) { return p0.x + (p1.x - p0.x) * std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f); };
    const float  x = xOf(*value), start = centred ? xOf(0.0f) : p0.x;
    ImDrawList* const dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(kColBtn), rounding);
    if (std::fabs(x - start) >= 1.0f)
    {
        dl->PushClipRect(ImVec2(std::min(start, x), p0.y), ImVec2(std::max(start, x), p1.y), true);
        dl->AddRectFilled(p0, p1, ImGui::GetColorU32(kColAmberDeep), rounding);
        dl->PopClipRect();
    }

    ImGui::PushStyleColor(ImGuiCol_FrameBg,          IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,   IM_COL32(255, 255, 255, 18));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive,    IM_COL32(255, 255, 255, 26));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab,       IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, IM_COL32(0, 0, 0, 0));
    const bool changed = ImGui::SliderFloat(id, value, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopStyleColor(5);
    if (!std::isfinite(def))
        return changed;

    // The slider follows the mouse for as long as the button is down, so the default has to hold until then.
    ImGuiStorage* const storage = ImGui::GetStateStorage();
    const ImGuiID item = ImGui::GetItemID();
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        storage->SetBool(item, true);
    if (!storage->GetBool(item))
        return changed;
    storage->SetBool(item, ImGui::IsItemActive());
    *value = def;
    return def != before;
}

bool barSlider(const char* id, int* value, int lo, int hi, const char* fmt)
{
    float v = static_cast<float>(*value);
    char shown[64];
    std::snprintf(shown, sizeof(shown), fmt, *value);
    if (!barSlider(id, &v, static_cast<float>(lo), static_cast<float>(hi), shown))
        return false;
    const int rounded = std::clamp(static_cast<int>(std::lround(v)), lo, hi);
    const bool changed = rounded != *value;
    *value = rounded;
    return changed;
}

// ImGui's combo box with the arrow of the other drop-downs.
bool beginCombo(const char* id, const char* shown)
{
    const float  h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 arrow(p.x + ImGui::CalcItemWidth() - 0.55f * h, p.y + 0.5f * h);
    ImDrawList* const dl = ImGui::GetWindowDrawList();
    const bool open = ImGui::BeginCombo(id, shown, ImGuiComboFlags_NoArrowButton);
    drawIcon(dl, Icon::Down, arrow, 0.42f * h, ImGui::GetColorU32(kColLabel), 0.065f * h);
    return open;
}

bool combo(const char* id, int* choice, const char* const* names, int count)
{
    if (!beginCombo(id, names[std::clamp(*choice, 0, count - 1)]))
        return false;
    const int before = *choice;
    for (int i = 0; i < count; ++i)
        if (ImGui::Selectable(names[i], i == before))
            *choice = i;
    ImGui::EndCombo();
    return *choice != before;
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

        setGeometryConstraints(static_cast<uint>(kDesignW * kMinScale), static_cast<uint>(kDesignH * kMinScale), true);

        // Window sizes are in device pixels, so text on a Retina display is twice its design size.
        static constexpr float kFontSizes[] = { 14.0f, 17.0f, 22.0f, 28.0f, 34.0f, 42.0f };
        constexpr int kNumFontSizes = static_cast<int>(std::size(kFontSizes));

        GLint maxTextureSize = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
        if (const char* const forced = std::getenv("DUSK_GL_MAX_TEXTURE"))
        {
            const int v = std::atoi(forced);
            if (v > 0) maxTextureSize = static_cast<GLint>(v);
        }

        const duskdaf::EmbeddedFontRequest fontRequests[2] = {
            { kGmFontSemiBold, kGmFontSemiBold_len, kFontSizes, kNumFontSizes },
            { kGmFontRegular,  kGmFontRegular_len,  kFontSizes, kNumFontSizes },
        };
        duskdaf::CrispFontSet fontSets[2];
        duskdaf::loadEmbeddedCrispFontSets(fontRequests, 2, fontSets, 1.0f,
                                           static_cast<int>(maxTextureSize));
        w_.setFonts(fontSets[0], fontSets[1]);

        duskdaf::Palette pal;
        pal.white    = kColWhite;
        pal.whiteDim = kColLabel;
        pal.accent   = kColAmber;
        pal.ledOn    = kColGreen;
        pal.ledGlow  = IM_COL32(84, 210, 120, 72);
        pal.ledOff   = IM_COL32(42, 46, 44, 255);
        w_.panel.setPalette(pal);
    }

    // No more frames to let go of a trigger in: it would stay pressed, and the next press be none.
    ~GrooveMindUI() override { releaseTriggers(true); }

protected:
    void parameterChanged(uint32_t index, float value) override
    {
        if (index >= PARAM_COUNT || !std::isfinite(value))
            return;
        if (kParamSpecs[index].kind == ParamKind::Trigger)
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
            requestSfzKit(path, KitKeymap::Count);
            say("Loading " + path.filename().u8string());
        }
        else if (browserAction_ == BrowserAction::ExportMidi && !pendingMidiBytes_.empty())
        {
            if (MidiFileWriter::writeBytesToFile(path, pendingMidiBytes_))
                say("Saved " + path.filename().u8string());
            else
                say("Could not write the MIDI file.");
            pendingMidiBytes_.clear();
        }
        browserAction_ = BrowserAction::None;
    }

    void onImGuiDisplay() override
    {
        const float winW = static_cast<float>(getWidth());
        const float winH = static_cast<float>(getHeight());
        s_ = std::clamp(std::min(winW / kDesignW, winH / kDesignH), 0.5f, kMaxScale);
        w_.begin(s_, ImVec2(std::floor((winW - kDesignW * s_) * 0.5f), std::floor((winH - kDesignH * s_) * 0.5f)), this, !showSupporters_);

        releaseTriggers();

        DrummerEngine* eng = getEngine();
        EngineTelemetrySnapshot tel{};
        SfzSamplerTelemetry sfzTel{};
        if (eng != nullptr)
        {
            tel    = eng->getTelemetry();
            sfzTel = eng->sampler().getTelemetry();
            if (sfzTel.failedLoads != failedLoads_)
            {
                failedLoads_ = sfzTel.failedLoads;
                if (!sfzTel.lastError.empty())
                    say("Could not load the kit: " + sfzTel.lastError);
            }
        }

        const FontScope bodyFont(w_.regular(), 17.0f * s_);
        const int colors = pushColors();
        const int vars   = pushMetrics();

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(winW, winH));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("GrooveMindRoot", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar();

        ImGui::BeginDisabled(showSupporters_);
        drawHeader(eng, tel, sfzTel, winW);
        if (eng == nullptr)
            w_.text(kDesignW * 0.5f, kDesignH * 0.5f, 18.0f, kColLabel, "GrooveMind's editor needs to run next to the plug-in.", 0);
        else if (page_ == Page::Drummer)
            drawDrummerPage(*eng, tel);
        else if (!showSupporters_) // the cards of a tool page would lie on top of the supporters
            drawToolPage(eng, tel, sfzTel);
        if (!showSupporters_)
            drawMessage();
        drawFallbackMidiSaveModal();
        drawFallbackSfzLoadModal();
        ImGui::EndDisabled();

        duskdaf::drawSupportersOverlay(w_.panel, ImGui::GetWindowDrawList(),
                                       kDesignW, kDesignH, showSupporters_,
                                       "GrooveMind", GM_VERSION_STRING, &supportersOverlay_);
        // Logic Pro gives plug-in windows no handle to resize them with.
        const duskdaf::ResizeGripState grip = w_.panel.resizeGrip(ImGui::GetWindowDrawList(), winW, winH,
                                                                  kDesignW, kDesignH, kMinScale, kMaxScale);
        ImGui::End();
        ImGui::PopStyleVar(vars);
        ImGui::PopStyleColor(colors);
        if (grip.resized)
            setSize(grip.width, grip.height); // may come back in here at once, hence outside the frame's window
    }

private:
    // Labels are at least 16 px and values 17 px high in the smallest window.
    static constexpr float kMinScale = 1.0f;
    static constexpr float kMaxScale = 4.0f;

    enum class BrowserAction { None, LoadSfz, ExportMidi };
    enum class Page { Drummer, Kit, Song, BarEditor, Mixer, Setup, Count };
    enum class Tab { Main, Details, Manual, Count };

    static constexpr const char* kPageNames[static_cast<int>(Page::Count)] = {
        "Drummer", "Kit & Feel", "Song", "Bar Editor", "Mixer", "MIDI & Packs"
    };

    static int pushColors()
    {
        const std::pair<ImGuiCol, ImU32> colors[] = {
            { ImGuiCol_WindowBg,         kColGround },
            { ImGuiCol_ChildBg,          kColCard },
            { ImGuiCol_PopupBg,          IM_COL32(38, 39, 45, 255) },
            { ImGuiCol_ModalWindowDimBg, IM_COL32(0, 0, 0, 140) },
            { ImGuiCol_Text,             kColWhite },
            { ImGuiCol_TextDisabled,     kColDim },
            { ImGuiCol_Border,           kColCardEdge },
            { ImGuiCol_Separator,        kColCardEdge },
            { ImGuiCol_FrameBg,          kColBtn },
            { ImGuiCol_FrameBgHovered,   kColBtnHot },
            { ImGuiCol_FrameBgActive,    kColBtnHot },
            { ImGuiCol_Button,           kColBtn },
            { ImGuiCol_ButtonHovered,    kColBtnHot },
            { ImGuiCol_ButtonActive,     kColAmberDeep },
            { ImGuiCol_Header,           kColAmberDeep },
            { ImGuiCol_HeaderHovered,    kColBtnHot },
            { ImGuiCol_HeaderActive,     kColAmberDeep },
            { ImGuiCol_CheckMark,        kColAmber },
            { ImGuiCol_ScrollbarBg,      IM_COL32(0, 0, 0, 0) },
            { ImGuiCol_ScrollbarGrab,    kColTrack },
            { ImGuiCol_TableHeaderBg,    kColWell },
            { ImGuiCol_TableRowBgAlt,    IM_COL32(255, 255, 255, 8) },
            { ImGuiCol_NavCursor,        IM_COL32(255, 171, 65, 120) },
        };
        for (const auto& [slot, col] : colors)
            ImGui::PushStyleColor(slot, col);
        return static_cast<int>(std::size(colors));
    }

    int pushMetrics() const
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,     ImVec2(12.0f * s_, 10.0f * s_));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,      ImVec2(9.0f * s_, 4.0f * s_));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,       ImVec2(8.0f * s_, 6.0f * s_));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,     6.0f * s_);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,     10.0f * s_);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding,     10.0f * s_);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,    0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize,   0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,  0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize,     12.0f * s_);
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 6.0f * s_);
        return 11;
    }

    DrummerEngine* getEngine() const noexcept
    {
       #if DAF_PLUGIN_WANT_DIRECT_ACCESS
        if (grooveMindGetEngine != nullptr)
            if (void* const inst = getPluginInstancePointer())
                return grooveMindGetEngine(inst);
       #endif
        return nullptr;
    }

    bool on(uint32_t paramIdx) const noexcept { return values_[paramIdx] >= 0.5f; }

    int paramChoice(uint32_t paramIdx) const noexcept
    {
        return std::clamp(static_cast<int>(values_[paramIdx] + 0.5f), 0,
                          std::max(0, static_cast<int>(kParamSpecs[paramIdx].choiceCount) - 1));
    }

    // A change made with one click: a gesture of its own for the host.
    void choose(uint32_t paramIdx, float value)
    {
        beginEdit(paramIdx);
        setParam(paramIdx, value);
        endEdit(paramIdx);
    }
    void choose(uint32_t paramIdx, int choice) { choose(paramIdx, static_cast<float>(choice)); }
    void flip(uint32_t paramIdx)               { choose(paramIdx, on(paramIdx) ? 0.0f : 1.0f); }

    static void post(DrummerEngine& eng, EngineCommandKind kind, int a = 0, int b = 0, float f0 = 0.0f, float f1 = 0.0f)
    {
        EngineCommand cmd;
        cmd.kind = kind;
        cmd.a    = a;
        cmd.b    = b;
        cmd.f0   = f0;
        cmd.f1   = f1;
        eng.postCommand(cmd);
    }

    // --- Messages ------------------------------------------------------------------------------
    void say(std::string message)
    {
        message_     = std::move(message);
        messageTime_ = std::chrono::steady_clock::now();
    }

    // Shown at the foot of the window for a few seconds.
    void drawMessage()
    {
        const float age = std::chrono::duration<float>(std::chrono::steady_clock::now() - messageTime_).count();
        if (message_.empty() || age > 6.0f)
            return;
        const float alpha = std::clamp((6.0f - age) * 2.0f, 0.0f, 1.0f);
        const float half  = std::min(470.0f, w_.textWidth(17.0f, message_.c_str()) * 0.5f + 18.0f);
        const float mid   = kDesignW * 0.5f;
        ImDrawList* const dl = ImGui::GetForegroundDrawList();
        dl->AddRectFilled(w_.at(mid - half, kBottom - 32.0f), w_.at(mid + half, kBottom - 2.0f),
                          duskdaf::scaleAlpha(kColWhite, alpha), 15.0f * s_);
        const ImVec2 size = ImGui::CalcTextSize(message_.c_str());
        dl->PushClipRect(w_.at(mid - half + 8.0f, 0.0f), w_.at(mid + half - 8.0f, kDesignH));
        dl->AddText(ImVec2(std::max(w_.at(mid - half + 14.0f, 0.0f).x, w_.at(mid, 0.0f).x - size.x * 0.5f),
                           w_.at(0.0f, kBottom - 17.0f).y - size.y * 0.5f),
                    duskdaf::scaleAlpha(kColInk, alpha), message_.c_str());
        dl->PopClipRect();
    }

    // --- Files ---------------------------------------------------------------------------------
    void triggerMidiExport(std::vector<uint8_t> bytes, const char* defaultFileName)
    {
        if (bytes.empty())
        {
            say("There is nothing to export yet.");
            return;
        }
        pendingMidiBytes_ = std::move(bytes);
        browserAction_ = BrowserAction::ExportMidi;
       #if DAF_UI_FILE_BROWSER
        FileBrowserOptions opts;
        opts.saving      = true;
        opts.title       = "Export MIDI";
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
        opts.title  = "Load an SFZ Drum Kit";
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

    void requestSfzKit(const std::filesystem::path& sfzPath, KitKeymap keymapOverride)
    {
        const std::string request = std::string(keymapOverrideToState(keymapOverride)) + ":" + sfzPath.u8string();
        setState(kLoadSfzKitRequest, request.c_str());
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
                    say("There is no SFZ file at that path.");
                }
                else
                {
                    requestSfzKit(p, KitKeymap::Count);
                    say("Loading " + p.filename().u8string());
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
                    say("Saved " + p.filename().u8string());
                else
                    say("Could not write the MIDI file.");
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

    // --- Triggers --------------------------------------------------------------------------------
    // They go through the host, so that it can record them. Many hosts hand on only the last value of
    // a block, so a trigger is let go a moment after it was pressed.
    void press(uint32_t trigger)
    {
        if (values_[trigger] >= 0.5f)
            release(trigger);
        beginEdit(trigger);
        setParam(trigger, 1.0f);
        pressedAt_ = ImGui::GetTime();
    }

    void release(uint32_t trigger)
    {
        setParam(trigger, 0.0f);
        endEdit(trigger);
    }

    void releaseTriggers(bool atOnce = false)
    {
        if (!atOnce && ImGui::GetTime() - pressedAt_ < 0.1)
            return;
        for (const uint32_t trigger : { PARAM_FILL_TRIGGER, PARAM_REGENERATE })
            if (values_[trigger] >= 0.5f)
                release(trigger);
    }

    // --- Lists -----------------------------------------------------------------------------------
    // Opens a list right below (or beside) the control that asked for it.
    void openList(const char* id, float x, float y)
    {
        listAt_ = w_.at(x, y);
        ImGui::OpenPopup(id);
    }

    bool beginList(const char* id, float minWidth, float maxHeight = kDesignH) const
    {
        ImGui::SetNextWindowPos(listAt_, ImGuiCond_Appearing);
        ImGui::SetNextWindowSizeConstraints(ImVec2(minWidth * s_, 0.0f), ImVec2(kDesignW * s_, maxHeight * s_));
        return ImGui::BeginPopup(id);
    }

    static void listTitle(const char* title) { textCol(kColDim, "%s", title); }

    void listGap() const { ImGui::Dummy(ImVec2(0.0f, 3.0f * s_)); }

    // Choice of an enum parameter from a list.
    void drawChoiceList(const char* id, uint32_t paramIdx, const char* const* names = nullptr)
    {
        if (!beginList(id, 130.0f))
            return;
        const auto& spec = kParamSpecs[paramIdx];
        for (int i = 0; i < spec.choiceCount; ++i)
            if (ImGui::Selectable((names != nullptr ? names : spec.choices)[i], i == paramChoice(paramIdx)))
                choose(paramIdx, i);
        ImGui::EndPopup();
    }

    // Styles or drummers. Built-in entries are the parameter itself; the ones from packs, which
    // follow them in the catalog, are selected with a command.
    template <typename Catalog>
    void drawCatalog(DrummerEngine& eng, const Catalog& catalog, int current, uint32_t paramIdx,
                     EngineCommandKind selectFromPack)
    {
        for (int i = 0; i < catalog.count(); ++i)
        {
            ImGui::PushID(i);
            if (ImGui::Selectable(catalog.get(i).name.c_str(), i == current, ImGuiSelectableFlags_NoAutoClosePopups))
            {
                const bool builtIn = i < static_cast<int>(kParamSpecs[paramIdx].choiceCount);
                post(eng, selectFromPack, builtIn ? -1 : i);
                if (builtIn)
                    choose(paramIdx, i);
            }
            ImGui::PopID();
        }
    }

    // --- Header ----------------------------------------------------------------------------------
    void drawHeader(DrummerEngine* eng, const EngineTelemetrySnapshot& tel, const SfzSamplerTelemetry& sfz, float winW)
    {
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(winW, w_.at(0.0f, 52.0f).y), kColHeader);

        if (w_.hit("##About", kLeft, 10.0f, 122.0f, 42.0f))
            showSupporters_ = true;
        const bool nameHot = ImGui::IsItemHovered();
        w_.tip("Version " GM_VERSION_STRING ", supporters and crash log");
        w_.title(kLeft + 4.0f, 11.0f, 25.0f, nameHot ? kColWhite : kColAmber, "GROOVEMIND");

        const bool playing = on(PARAM_INTERNAL_PLAY);
        if (w_.button("##Play", 138.0f, 10.0f, 178.0f, 42.0f, nullptr, playing ? Icon::Stop : Icon::Play, playing))
            flip(PARAM_INTERNAL_PLAY);
        w_.tip("Listen to the drummer without starting your project.");

        if (w_.button("##Fill", 186.0f, 10.0f, 236.0f, 42.0f, "Fill", Icon::None, tel.inFill))
            press(PARAM_FILL_TRIGGER);
        w_.tip("Play a fill right now.");

        char position[64];
        std::snprintf(position, sizeof(position), "%.0f BPM    Bar %d.%d", tel.bpm, tel.currentBar + 1,
                      static_cast<int>(tel.beatInBar) + 1);
        w_.text(254.0f, 17.0f, 16.0f, tel.playing ? kColWhite : kColLabel, position);

        drawKitChooser(eng, sfz);

        if (w_.button("##More", kRight - 78.0f, 10.0f, kRight, 42.0f, "More", Icon::More, page_ != Page::Drummer))
            openList("##MorePages", kRight - 170.0f, 46.0f);
        if (beginList("##MorePages", 170.0f))
        {
            for (int i = 0; i < static_cast<int>(Page::Count); ++i)
            {
                if (ImGui::Selectable(kPageNames[i], static_cast<int>(page_) == i))
                    page_ = static_cast<Page>(i);
                if (i == 0)
                    ImGui::Separator();
            }
            ImGui::EndPopup();
        }
    }

    void drawKitChooser(DrummerEngine* eng, const SfzSamplerTelemetry& sfz)
    {
        const int   chosen    = paramChoice(PARAM_KIT);
        const auto& inUse     = stockKit(eng != nullptr ? eng->stockKitInUse() : chosen);
        const bool  usersKit  = sfz.sfzLoaded && sfz.stockKit < 0;
        const bool  installed = eng != nullptr && !eng->expansions().stockKits().empty();

        char label[128];
        if (sfz.loadingInProgress)
            std::snprintf(label, sizeof(label), "Loading kit...");
        else
            std::snprintf(label, sizeof(label), "%s", usersKit ? sfz.kitName.c_str() : installed ? inUse.name : "Built-in kit");

        const float right = kRight - 86.0f, left = right - 230.0f;
        if (w_.dropDown("##Kit", left, 10.0f, right, 42.0f, label))
            openList("##KitList", left - 200.0f, 46.0f);
        w_.tip("The drum kit you hear.");
        if (!beginList("##KitList", 430.0f, 520.0f))
            return;

        if (!installed)
        {
            textCol(kColLabel, "The sampled kits are not installed.\nA simple built-in kit plays instead.");
            listGap();
        }
        for (const int i : kStockKitsInOrder)
        {
            const auto& kit = stockKit(i);
            if (ImGui::Selectable(kit.name, !usersKit && i == chosen))
            {
                choose(PARAM_KIT, i);
                if (eng == nullptr || !eng->sampler().getPersistedKitPath().empty())
                    setState("sfz_kit_path", "");
            }
            ImGui::SameLine(140.0f * s_);
            if (i == KIT_OF_THE_DRUMMER && chosen == i && installed)
                textCol(kColLabel, "Now: %s", inUse.name);
            else
                textCol(kColDim, "%s", kit.sound);
            if (i == KIT_OF_THE_DRUMMER)
                ImGui::Separator();
        }
        if (eng != nullptr && !eng->expansions().kits().empty())
        {
            listGap();
            listTitle("Your SFZ kits");
            const auto& kits = eng->expansions().kits();
            for (size_t i = 0; i < kits.size(); ++i)
            {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(kits[i].name.c_str(), usersKit && sfz.kitPath == kits[i].sfzPath.u8string()))
                    loadKit(kits[i].sfzPath, kits[i].keymapHint, kits[i].name);
                ImGui::PopID();
            }
        }
        ImGui::Separator();
        if (ImGui::Selectable("Load an SFZ kit..."))
            openSfzLoadDialog();
        ImGui::EndPopup();
    }

    void loadKit(const std::filesystem::path& sfzPath, KitKeymap keymap, const std::string& name)
    {
        requestSfzKit(sfzPath, keymap);
        say("Loading " + name);
    }

    // --- Drummer page: region --------------------------------------------------------------------
    void drawDrummerPage(DrummerEngine& eng, const EngineTelemetrySnapshot& tel)
    {
        // Follow every change at once, and what the parameters do not show (new takes, song parts,
        // edits) ten times a second.
        const double now = ImGui::GetTime();
        const bool elsewhere = tel.currentBar < plan_.firstBar || tel.currentBar >= plan_.firstBar + plan_.bars;
        if (region_.empty() || elsewhere || now >= nextLook_ || now + 1.0 < nextLook_ || lookedAt_ != values_)
        {
            plan_     = eng.getSessionRegionPlan(tel.currentBar);
            region_   = eng.composeRegion(plan_);
            lookedAt_ = values_;
            nextLook_ = now + 0.1;
        }
        // What cannot be known ahead: the free-running drummer, a LiveLoop, manual fills.
        live_        = eng.getDisplayBarSnapshot();
        improvising_ = !on(PARAM_SESSION_MODE) || tel.liveLoopActive;
        const bool showLive = improvising_ || (tel.playing && live_.barIndex == tel.currentBar);
        const ComposedBar& shown = showLive ? live_ : region_.front();

        drawRegion(eng, tel);

        static constexpr const char* kTabNames[] = { "Main", "Details", "Manual" };
        const int tab = w_.segments("##Tabs", 365.0f, 190.0f, 635.0f, 220.0f, kTabNames, 3, static_cast<int>(tab_), 17.0f);
        if (tab >= 0)
            tab_ = static_cast<Tab>(tab);

        switch (tab_)
        {
            case Tab::Details: drawDetailsTab(eng, tel); break;
            case Tab::Manual:  drawManualTab(eng, tel, shown); break;
            case Tab::Main:
            default:           drawMainTab(eng, tel, shown); break;
        }
    }

    void drawRegion(DrummerEngine& eng, const EngineTelemetrySnapshot& tel)
    {
        const float top = 62.0f, bottom = 180.0f;
        w_.card(kLeft, top, kRight, bottom);

        const char* const section = kSectionNames[std::clamp(plan_.sectionIndex, 0, static_cast<int>(kNumSections) - 1)];
        float x = kLeft + 12.0f;
        if (tel.arrangerEnabled) // the song decides then
        {
            char part[64];
            std::snprintf(part, sizeof(part), "Song part %d: %s", tel.activePartIndex + 1, section);
            if (w_.dropDown("##SongPart", x, top + 8.0f, x + 200.0f, top + 34.0f, part))
                page_ = Page::Song;
            w_.tip("The song decides which part is played. Click to edit it.");
            x += 212.0f;
        }
        else
        {
            if (w_.dropDown("##Section", x, top + 8.0f, x + 122.0f, top + 34.0f, section))
                openList("##SectionList", x, top + 38.0f);
            w_.tip("The part of the song the drummer plays for. A chorus gets more than a verse.");
            drawChoiceList("##SectionList", PARAM_SECTION);
            x += 130.0f;
            if (w_.dropDown("##Length", x, top + 8.0f, x + 100.0f, top + 34.0f, kRegionLengthNames[paramChoice(PARAM_REGION_LENGTH)]))
                openList("##LengthList", x, top + 38.0f);
            w_.tip("How long the part is. The biggest fill comes at its end.");
            drawChoiceList("##LengthList", PARAM_REGION_LENGTH);
            x += 112.0f;
        }
        if (!improvising_ && plan_.feel != TempoFeel::Normal)
            w_.text(x, top + 12.0f, 16.0f, kColLabel, plan_.feel == TempoFeel::HalfTime ? "Half-time" : "Double-time");

        if (w_.button("##Export", kRight - 124.0f, top + 8.0f, kRight - 12.0f, top + 34.0f, "Export MIDI", Icon::Export))
            openList("##ExportList", kRight - 182.0f, top + 38.0f);
        drawExportList(eng, tel);
        if (tel.liveLoopActive)
        {
            if (w_.button("##LoopOff", kRight - 290.0f, top + 8.0f, kRight - 132.0f, top + 34.0f, "LiveLoop is on", Icon::Stop, true))
                choose(PARAM_LIVELOOP_ENABLED, 0);
            w_.tip("The same bars play over and over. Click to give the drummer back control.");
        }
        else if (!on(PARAM_SESSION_MODE))
        {
            if (w_.button("##FreeOff", kRight - 290.0f, top + 8.0f, kRight - 132.0f, top + 34.0f, "Free play is on", Icon::Stop, true))
                choose(PARAM_SESSION_MODE, 1);
            w_.tip("The drummer makes up every bar as it comes and knows no regions. Click to go back to planned regions.");
        }

        // One block per bar with its hits: cymbals on top, snare and toms, kick at the bottom.
        const float  stripTop = top + 42.0f, stripBottom = bottom - 10.0f;
        const float  left = kLeft + 12.0f, width = kRight - kLeft - 24.0f;
        const ImU32  color = kSectionColors[std::clamp(plan_.sectionIndex, 0, 6)];
        const int    count = improvising_ ? 1 : static_cast<int>(region_.size());
        const float  barW  = width / static_cast<float>(count);
        for (int i = 0; i < count; ++i)
        {
            const int  number  = improvising_ ? tel.currentBar : plan_.firstBar + i;
            const bool useLive = improvising_ || (tel.playing && number == tel.currentBar && live_.barIndex == number);
            const float x0 = left + barW * static_cast<float>(i), x1 = x0 + barW - 2.0f;
            drawBar(useLive ? live_ : region_[static_cast<size_t>(i)], x0, x1, stripTop, stripBottom, color, number, tel);
            drawFollowedAccents(number - plan_.firstBar, x0, x1, 0.5f * (stripBottom + bottom));
        }
        if (plan_.followed.bars() > 0)
        {
            w_.hit("##Accents", left, stripBottom, left + width, bottom);
            w_.tip("The accents of the track the kick goes along with.");
        }
    }

    // Dots for what the followed track plays in bar `bar` of the region, below the hits of that bar.
    void drawFollowedAccents(int bar, float x0, float x1, float y)
    {
        if (!plan_.followed.knows(bar))
            return;
        const float stepW = (x1 - x0 - 6.0f) / static_cast<float>(plan_.steps);
        for (int st = 0; st < plan_.steps; ++st)
        {
            const float accent = plan_.followed.accent(bar, st);
            if (accent > 0.0f)
                ImGui::GetWindowDrawList()->AddCircleFilled(
                    w_.at(x0 + 3.0f + stepW * static_cast<float>(st) + std::clamp(stepW * 0.30f, 0.6f, 2.5f), y),
                    (1.3f + 1.2f * accent) * s_, kColTeal, 12);
        }
    }

    void drawBar(const ComposedBar& bar, float x0, float x1, float y0, float y1, ImU32 color, int number,
                 const EngineTelemetrySnapshot& tel)
    {
        ImDrawList* const dl = ImGui::GetWindowDrawList();
        const bool playheadIsHere = number == tel.currentBar;
        const bool playing        = playheadIsHere && tel.playing;
        w_.rect(x0, y0, x1, y1, duskdaf::scaleAlpha(color, playing ? 1.0f : 0.72f), 5.0f);

        const int   steps = std::max(1, bar.subdivisions);
        const float inner = x1 - x0 - 6.0f;
        const float stepW = inner / static_cast<float>(steps);
        if (bar.isFillBar && bar.fillStartStep < steps)
            w_.rect(x0 + 3.0f + stepW * static_cast<float>(bar.fillStartStep) - 1.0f, y0 + 3.0f, x1 - 2.0f, y1 - 3.0f,
                    IM_COL32(20, 14, 10, 110), 4.0f);

        const float h = y1 - y0;
        drawSwirls(bar, tel.bpm, [&](double beat) { return w_.at(x0 + 3.0f + inner * static_cast<float>(beat * 0.25), 0.0f).x; },
                   w_.at(0.0f, y0 + h * 0.65f).y, h * 0.07f * s_, 1.3f * s_, IM_COL32(255, 253, 245, 200));
        const Limb stirring = stirringHand(bar);
        for (int e = 0; e < bar.count; ++e)
        {
            const auto& ev = bar.events[static_cast<size_t>(e)];
            if (ev.muted || isStirring(ev, stirring))
                continue;
            const DrumFamily family = pieceToFamily(ev.piece);
            const float lane = family == DrumFamily::Kick ? 0.96f
                             : family == DrumFamily::Snare || family == DrumFamily::Tom ? 0.73f : 0.50f;
            const float size = h * 0.20f * std::clamp(0.25f + 0.75f * ev.velocity, 0.25f, 1.0f);
            const float x    = x0 + 3.0f + stepW * static_cast<float>(ev.stepIndex);
            const float w    = std::clamp(stepW * 0.60f, 1.2f, 5.0f);
            dl->AddRectFilled(w_.at(x, y0 + h * lane - size), w_.at(x + w, y0 + h * lane),
                              ev.layer == EventLayer::Fill ? kColAmber : IM_COL32(255, 253, 245, 235), 1.0f * s_);
        }
        if (x1 - x0 > 22.0f)
        {
            char num[8];
            std::snprintf(num, sizeof(num), "%d", number + 1);
            w_.title(x0 + 5.0f, y0 + 0.5f, 16.0f, IM_COL32(255, 255, 255, playing ? 255 : 170), num);
        }
        if (playheadIsHere)
        {
            const float px = x0 + 3.0f + inner * static_cast<float>(std::clamp(tel.beatInBar / 4.0, 0.0, 1.0));
            w_.rect(px - 1.0f, y0 - 2.0f, px + 1.0f, y1 + 2.0f, playing ? kColWhite : duskdaf::scaleAlpha(kColWhite, 0.6f), 1.0f);
        }
    }

    void drawExportList(DrummerEngine& eng, const EngineTelemetrySnapshot& tel)
    {
        if (!beginList("##ExportList", 170.0f))
            return;
        if (on(PARAM_SESSION_MODE) && ImGui::Selectable("This region"))
            triggerMidiExport(eng.exportRegionMidi(tel.currentBar), "groovemind_region.mid");
        if (ImGui::Selectable("This bar"))
            triggerMidiExport(eng.exportCurrentBarMidi(), "groovemind_bar.mid");
        if (ImGui::Selectable("LiveLoop"))
            triggerMidiExport(eng.exportLiveLoopMidi(), "groovemind_liveloop.mid");
        if (ImGui::Selectable("Whole song"))
            triggerMidiExport(eng.exportArrangementMidi(), "groovemind_song.mid");
        ImGui::EndPopup();
    }

    // --- Steps -----------------------------------------------------------------------------------
    struct StepRow
    {
        std::array<float, 16>    level{};
        std::array<EventLayer, 16> layer{};
    };

    // The loudest hit per step among those `wanted`.
    template <typename Wanted>
    static StepRow stepsOf(const ComposedBar& bar, Wanted wanted)
    {
        StepRow row;
        for (int e = 0; e < bar.count; ++e)
        {
            const auto& ev = bar.events[static_cast<size_t>(e)];
            const size_t st = ev.stepIndex;
            if (ev.muted || st >= row.level.size() || !wanted(ev) || ev.velocity <= row.level[st])
                continue;
            row.level[st] = ev.velocity;
            row.layer[st] = ev.layer;
        }
        return row;
    }

    // Time can be kept on the snare too: then its soft strokes are the pulse, and only the main ones
    // belong to the pattern.
    bool isPulseOnSnare(const DrumEvent& ev) const noexcept
    {
        return on(PARAM_SESSION_MODE) && plan_.timekeeper == TimekeeperFocus::Snare
            && ev.layer == EventLayer::Groove && !ev.anchor;
    }
    bool isTimekeeping(const DrumEvent& ev) const noexcept
    {
        const DrumFamily family = pieceToFamily(ev.piece);
        return !ev.overdub && ev.piece != DrumPiece::HiHatPedal && !isSustained(ev.piece)
            && (family == DrumFamily::HiHat || family == DrumFamily::Tom || family == DrumFamily::Cymbal
                || (family == DrumFamily::Snare && isPulseOnSnare(ev)));
    }
    bool isSnare(const DrumEvent& ev) const noexcept
    {
        const bool leansIn = ev.piece == DrumPiece::BrushSweep && ev.layer == EventLayer::Groove;
        return !ev.overdub && pieceToFamily(ev.piece) == DrumFamily::Snare && !isSustained(ev.piece)
            && !leansIn && !isPulseOnSnare(ev);
    }
    static bool isKick(const DrumEvent& ev) noexcept       { return !ev.overdub && pieceToFamily(ev.piece) == DrumFamily::Kick; }
    static bool isPercussion(const DrumEvent& ev) noexcept { return ev.overdub; }

    // One dot per step, four groups for the four beats: the louder the hit, the bigger. They ride on
    // a wave of `reach` pixels that comes round every `turn` beats. Pixels.
    void drawDots(const StepRow& row, int steps, ImVec2 at, float width, float largest, int playing,
                  float reach = 0.0f, double turn = 4.0) const
    {
        const float gap    = largest * 1.4f;
        const float pitch  = (width - 3.0f * gap) / static_cast<float>(steps);
        const int   beat   = steps / 4;
        ImDrawList* const dl = ImGui::GetWindowDrawList();
        for (int st = 0; st < steps; ++st)
        {
            const ImVec2 c(at.x + pitch * (static_cast<float>(st) + 0.5f) + gap * static_cast<float>(st / beat),
                           at.y - reach * swirlHeight(4.0 * st / steps, turn));
            const float level = row.level[static_cast<size_t>(st)];
            if (st == playing)
                dl->AddCircleFilled(c, largest + 2.0f * s_, w_.tint(IM_COL32(255, 255, 255, 40)), 20);
            if (level <= 0.0f)
                dl->AddCircleFilled(c, largest * 0.38f, w_.tint(kColTrack), 12);
            else
                dl->AddCircleFilled(c, largest * std::clamp(0.45f + 0.60f * level, 0.5f, 1.0f),
                                    w_.tint(row.layer[static_cast<size_t>(st)] == EventLayer::Fill ? kColCoral : kColAmber,
                                            std::clamp(0.35f + level, 0.5f, 1.0f)), 20);
        }
    }

    // The hand that goes round on the snare in this bar, or Count.
    static Limb stirringHand(const ComposedBar& bar) noexcept
    {
        for (int e = 0; e < bar.count; ++e)
            if (isSustained(bar.events[static_cast<size_t>(e)].piece) && !bar.events[static_cast<size_t>(e)].muted)
                return bar.events[static_cast<size_t>(e)].limb;
        return Limb::Count;
    }
    // A swirl, or a spot where it gets heavier.
    static bool isStirring(const DrumEvent& ev, Limb hand) noexcept
    {
        return isSustained(ev.piece) || (ev.piece == DrumPiece::BrushSweep && ev.layer == EventLayer::Groove && ev.limb == hand);
    }

    static float swirlHeight(double beat, double turn) noexcept
    {
        return static_cast<float>(std::cos(2.0 * 3.14159265358979 * beat / turn));
    }

    // Swirls as a wave, one period for each time the brush comes round, thicker where the hand
    // leans in. `xOf` places a beat of the bar. Pixels.
    template <typename XOf>
    void drawSwirls(const ComposedBar& bar, double bpm, XOf xOf, float y, float reach, float line, ImU32 color,
                    Limb hand = Limb::Count) const
    {
        const Limb stirring = stirringHand(bar);
        if (stirring == Limb::Count || (hand != Limb::Count && hand != stirring))
            return;
        const double turn = swirlTurnBeats(bpm);
        ImDrawList* const dl = ImGui::GetWindowDrawList();
        for (int e = 0; e < bar.count; ++e)
        {
            const auto& ev = bar.events[static_cast<size_t>(e)];
            const double from = ev.playedBeat, length = std::min<double>(ev.lengthBeats, bar.barLengthBeats - from);
            if (ev.muted || length <= 0.0 || !isStirring(ev, stirring))
                continue;
            std::array<ImVec2, 49> points;
            const int n = std::clamp(static_cast<int>(length * 12.0) + 1, 2, static_cast<int>(points.size()));
            for (int i = 0; i < n; ++i)
            {
                const double beat = from + length * i / (n - 1);
                points[static_cast<size_t>(i)] = ImVec2(xOf(beat), y - reach * swirlHeight(beat, turn));
            }
            const bool leansIn = !isSustained(ev.piece);
            dl->AddPolyline(points.data(), n, w_.tint(color, std::clamp((leansIn ? 0.55f : 0.40f) + 0.6f * ev.velocity, 0.0f, 1.0f)),
                            0, leansIn ? 2.2f * line : line);
        }
    }

    // A row of dots strung on the swirls of the bar, if it has any.
    void drawSwirlDots(const ComposedBar& bar, const StepRow& row, double bpm, int steps, ImVec2 at, float width,
                       float largest, int playing) const
    {
        const float gap = largest * 1.4f, pitch = (width - 3.0f * gap) / static_cast<float>(steps);
        const float reach = stirringHand(bar) == Limb::Count ? 0.0f : largest * 1.4f;
        const auto  xOf   = [&](double beat) { // straight from dot to dot, whatever is between them
            const double st = beat * 0.25 * steps, whole = std::floor(st);
            const auto dotAt = [&](double s) { return pitch * (static_cast<float>(s) + 0.5f) + gap * static_cast<float>(static_cast<int>(s) / (steps / 4)); };
            return at.x + std::min(width, dotAt(whole) + (dotAt(whole + 1.0) - dotAt(whole)) * static_cast<float>(st - whole));
        };
        drawSwirls(bar, bpm, xOf, at.y, reach, 1.6f * s_, kColAmber);
        drawDots(row, steps, at, width, largest, playing, reach, swirlTurnBeats(bpm));
    }

    static int gridOf(const ComposedBar& bar) noexcept { return bar.subdivisions == 12 ? 12 : 16; }

    static int stepNow(const EngineTelemetrySnapshot& tel, int steps) noexcept
    {
        return tel.playing ? std::clamp(static_cast<int>(tel.beatInBar * 0.25 * steps), 0, steps - 1) : -1;
    }

    // --- Drummer page: Main ----------------------------------------------------------------------
    void drawMainTab(DrummerEngine& eng, const EngineTelemetrySnapshot& tel, const ComposedBar& shown)
    {
        const bool planned = on(PARAM_SESSION_MODE);
        drawPlayerCard(eng, tel);

        drawUpright("##Complexity", PARAM_COMPLEXITY, "Complexity", 262.0f, "How much the drummer plays.");
        drawUpright("##Intensity", PARAM_ENERGY, "Intensity", 338.0f,
                    "How hard the drummer plays, from soft taps to open hi-hats and crashes.");

        w_.beginDisabled(!planned);
        const float left = 390.0f, right = 836.0f, rowH = (kBottom - kBodyTop) / 3.0f;
        w_.card(left, kBodyTop, right, kBottom);
        for (int i = 1; i < 3; ++i)
            w_.rect(left + 14.0f, kBodyTop + rowH * static_cast<float>(i) - 0.5f, right - 14.0f,
                    kBodyTop + rowH * static_cast<float>(i) + 0.5f, kColCardEdge, 0.0f);

        const int steps = gridOf(shown), now = stepNow(tel, steps);
        const ImVec2 dots = w_.at(566.0f, 0.0f);
        const float  dotsW = 256.0f * s_, dot = 6.5f * s_;
        const auto   dotsAt = [&](float y) { return ImVec2(dots.x, w_.at(0.0f, y).y); };

        // Percussion
        float y = kBodyTop;
        const bool percussion = paramChoice(PARAM_PERCUSSION) != 0;
        w_.text(left + 16.0f, y + 10.0f, 16.0f, kColLabel, "Percussion");
        if (drawInstrument("##Percussion", Icon::Tambourine, left + 14.0f, y + 47.0f, percussion,
                           "A second player with a tambourine. Click to bring it in or leave it out."))
        {
            if (percussion)
                percussionChoice_ = paramChoice(PARAM_PERCUSSION);
            choose(PARAM_PERCUSSION, percussion ? 0 : percussionChoice_);
        }
        drawPatternChooser(eng, tel, "##PercussionList", PARAM_PERCUSSION, kPercussionNames, y + 10.0f, isPercussion);
        drawDots(stepsOf(shown, isPercussion), steps, dotsAt(y + 75.0f), dotsW, dot, now);

        // Hi-hat, toms or cymbals: the hand that keeps time
        y += rowH;
        const bool automatic = paramChoice(PARAM_TIMEKEEPER) == 0;
        w_.text(left + 16.0f, y + 10.0f, 16.0f, kColLabel, "Keeping time");
        static constexpr Icon        kHands[]     = { Icon::HiHat, Icon::Tom, Icon::Cymbal, Icon::Snare };
        static constexpr const char* kHandIds[]   = { "##HandHat", "##HandToms", "##HandCymbals", "##HandSnare" };
        static constexpr const char* kHandTips[]  = {
            "Keep time on the hi-hat. Click again to let the drummer choose.",
            "Keep time on the toms. Click again to let the drummer choose.",
            "Keep time on the cymbals. Click again to let the drummer choose.",
            "Keep time on the snare: brushes stir or roll there. Click again to let the drummer choose."
        };
        for (int i = 0; i < 4; ++i)
        {
            const bool chosen = static_cast<int>(plan_.timekeeper) == i + 1;
            if (drawInstrument(kHandIds[i], kHands[i], left + 12.0f + 39.0f * static_cast<float>(i), y + 51.0f, chosen, kHandTips[i], 38.0f))
                choose(PARAM_TIMEKEEPER, !automatic && chosen ? 0 : i + 1);
        }
        w_.text(left + 160.0f, y + 10.0f, 16.0f, kColDim, automatic ? "auto" : "", 1);
        static constexpr const char* kHandPatterns[kNumTimekeeperPatternNames] = {
            "By style", "Quarters", "Eighths", "Eighths, on the beat", "Eighths, off the beat",
            "Sixteenths", "Sixteenths, accented", "Gallop", "Off-beats", "Broken"
        };
        const auto keepsTime = [this](const DrumEvent& ev) { return isTimekeeping(ev); };
        const auto onSnare   = [this](const DrumEvent& ev) { return isSnare(ev); };
        drawPatternChooser(eng, tel, "##HandList", PARAM_TIMEKEEPER_PATTERN, kHandPatterns, y + 10.0f, keepsTime);
        const bool stirsForTime = plan_.timekeeper == TimekeeperFocus::Snare; // or next to the hand that keeps it
        if (stirsForTime)
            drawSwirlDots(shown, stepsOf(shown, keepsTime), tel.bpm, steps, dotsAt(y + 75.0f), dotsW, dot, now);
        else
            drawDots(stepsOf(shown, keepsTime), steps, dotsAt(y + 75.0f), dotsW, dot, now);

        // Kick & snare
        y += rowH;
        w_.text(left + 16.0f, y + 10.0f, 16.0f, kColLabel, "Kick & snare");
        if (drawInstrument("##Kick", Icon::Kick, left + 14.0f, y + 47.0f, on(PARAM_KICK_ENABLED), "Click to leave out the kick."))
            flip(PARAM_KICK_ENABLED);
        if (drawInstrument("##Snare", Icon::Snare, left + 64.0f, y + 47.0f, on(PARAM_SNARE_ENABLED), "Click to leave out the snare."))
            flip(PARAM_SNARE_ENABLED);
        if (drawInstrument("##Brushes", Icon::Brush, left + 114.0f, y + 47.0f, plan_.brushes,
                           plan_.brushes ? "Played with brushes. Click for sticks." : "Played with sticks. Click for brushes."))
        {
            // Back to letting the drummer choose where that comes to the same.
            const bool wanted = !plan_.brushes;
            choose(PARAM_BRUSHES, eng.prefersBrushes(tel.styleIndex, tel.drummerIndex) == wanted ? 0 : wanted ? 2 : 1);
        }
        if (on(PARAM_MANUAL_PATTERN))
        {
            if (w_.button("##OwnPattern", 566.0f, y + 10.0f, 822.0f, y + 38.0f, "My own pattern"))
                tab_ = Tab::Manual;
            w_.tip("You typed in the kick and snare on the Manual page. Click to go there.");
        }
        else
        {
            drawPatternChooser(eng, tel, "##KickSnareList", PARAM_KICK_SNARE_PATTERN, kKickSnarePatternNames, y + 10.0f,
                               [this](const DrumEvent& ev) { return isKick(ev) || isSnare(ev); });
        }
        if (stirsForTime)
            drawDots(stepsOf(shown, onSnare), steps, dotsAt(y + 63.0f), dotsW, dot, now);
        else
            drawSwirlDots(shown, stepsOf(shown, onSnare), tel.bpm, steps, dotsAt(y + 61.0f), dotsW, dot, now);
        drawDots(stepsOf(shown, isKick), steps, dotsAt(y + 89.0f), dotsW, dot, now);
        if (!on(PARAM_MANUAL_PATTERN))
            drawFollowLine(eng, tel, 566.0f, y + 101.0f, 822.0f);
        w_.endDisabled();

        drawFillsAndSwing(planned);
    }

    // Which track the kick goes along with, as far as GrooveMind can tell. Click for the settings.
    void drawFollowLine(DrummerEngine& eng, const EngineTelemetrySnapshot& tel, float x0, float y, float x1)
    {
        if (w_.hit("##FollowLine", x0, y, x1, y + 20.0f))
            tab_ = Tab::Details;
        const bool hot = ImGui::IsItemHovered();
        w_.tip("The kick can go along with another track: choose that track as the side chain of GrooveMind "
               "and play the song once. Click for more.");

        const int bars = eng.heardTrack().barsHeard();
        const bool follow = on(PARAM_FOLLOW_ENABLED);
        char state[48];
        if (!follow || (bars == 0 && !tel.hearsTrack))
            std::snprintf(state, sizeof(state), "%s", follow ? "no side chain yet" : "off");
        else if (bars == 0)
            std::snprintf(state, sizeof(state), "listening");
        else
            std::snprintf(state, sizeof(state), "side chain, %d bar%s heard", bars, bars == 1 ? "" : "s");
        const ImU32 color = hot ? kColWhite : kColDim;
        w_.text(x0, y, 16.0f, color, "Follow:");
        w_.text(x0 + 38.0f, y, 16.0f, !hot && follow && bars > 0 ? kColTeal : color, state);
        if (follow && tel.hearsTrack)
            ImGui::GetWindowDrawList()->AddCircleFilled(w_.at(x1 - 6.0f, y + 10.0f), 4.0f * s_, w_.tint(kColGreen), 16);
    }

    // Who plays: the kit as the drummer sees it, with the hits as they fall. Click for the list.
    void drawPlayerCard(DrummerEngine& eng, const EngineTelemetrySnapshot& tel)
    {
        const float x0 = kLeft, x1 = 206.0f, y1 = 544.0f, mid = 0.5f * (x0 + x1);
        if (w_.hit("##Player", x0, kBodyTop, x1, y1))
            openList("##PlayerList", x1 + 8.0f, kBodyTop);
        const bool hot = ImGui::IsItemHovered();
        w_.tip("Choose a style and a drummer.");
        w_.rect(x0, kBodyTop, x1, y1, hot ? kColCardEdge : kColCard, 10.0f);

        const auto& style   = eng.styles().get(tel.styleIndex);
        const auto& drummer = eng.drummers().get(tel.drummerIndex);
        picture_.renderPicture(ImGui::GetWindowDrawList(), w_.at(x0 + 4.0f, kBodyTop + 6.0f),
                               ImVec2((x1 - x0 - 8.0f) * s_, 214.0f * s_), tel.pieceEnergy, tel.swirlTurn, drummer.leftHanded,
                               ImGui::GetIO().DeltaTime, s_);
        w_.title(mid, 462.0f, 25.0f, kColAmber, style.name.c_str(), 0);
        w_.text(mid, 494.0f, 17.0f, kColWhite, drummer.name.c_str(), 0);
        w_.icon(Icon::Down, mid, 528.0f, 12.0f, kColLabel);

        if (beginList("##PlayerList", 400.0f))
        {
            const float  rows = static_cast<float>(1 + std::max(eng.styles().count(), eng.drummers().count()));
            const ImVec2 column(200.0f * s_, std::min(340.0f * s_, rows * ImGui::GetTextLineHeightWithSpacing() + 4.0f * s_));
            ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f * s_, 2.0f * s_));
            if (ImGui::BeginChild("##Styles", column, ImGuiChildFlags_AlwaysUseWindowPadding))
            {
                listTitle("Style");
                drawCatalog(eng, eng.styles(), tel.styleIndex, PARAM_STYLE, EngineCommandKind::SetExpansionStyleIndex);
            }
            ImGui::EndChild();
            ImGui::SameLine(0.0f, 8.0f * s_);
            if (ImGui::BeginChild("##Drummers", column, ImGuiChildFlags_AlwaysUseWindowPadding))
            {
                listTitle("Drummer");
                drawCatalog(eng, eng.drummers(), tel.drummerIndex, PARAM_DRUMMER, EngineCommandKind::SetExpansionDrummerIndex);
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            ImGui::EndPopup();
        }

        w_.beginDisabled(!on(PARAM_SESSION_MODE));
        if (w_.button("##Regenerate", x0, 554.0f, x1, kBottom, "Regenerate", Icon::Refresh, false, 18.0f))
            press(PARAM_REGENERATE);
        w_.tip("Play another take of the same part. Close the lock next to Fill amount to keep the fills.");
        w_.endDisabled();
    }

    void drawUpright(const char* id, uint32_t paramIdx, const char* label, float cx, const char* tip)
    {
        w_.title(cx, kBodyTop + 2.0f, 17.0f, kColWhite, label, 0);
        w_.upright(id, paramIdx, values_[paramIdx], kParamSpecs[paramIdx].def, cx, kBodyTop + 42.0f, kBottom - 40.0f);
        w_.tip(tip);
        w_.title(cx, kBottom - 20.0f, 17.0f, kColLabel, percent(values_[paramIdx]).data(), 0);
    }

    static std::array<char, 16> percent(float value, const char* fmt = "%.0f%%")
    {
        std::array<char, 16> str{};
        std::snprintf(str.data(), str.size(), fmt, static_cast<double>(value) * 100.0);
        return str;
    }

    bool drawInstrument(const char* id, Icon icon, float x, float y, bool lit, const char* tip, float size = 46.0f)
    {
        const bool clicked = w_.hit(id, x, y, x + size, y + size);
        const bool hot = ImGui::IsItemHovered();
        w_.tip(tip);
        if (lit || hot)
            w_.rect(x, y, x + size, y + size, lit ? IM_COL32(255, 171, 65, 34) : kColBtn, 9.0f);
        w_.icon(icon, x + size * 0.5f, y + size * 0.5f, size * 0.70f, lit ? kColAmber : hot ? kColWhite : kColDim, 1.7f);
        return clicked;
    }

    // The bar whose patterns the lists show: the one being played, unless a fill covers them up.
    int previewBar(const EngineTelemetrySnapshot& tel) const
    {
        const int i = tel.currentBar - plan_.firstBar;
        const bool clear = tel.playing && i >= 0 && i < plan_.bars && !plan_.bar[static_cast<size_t>(i)].fill.active;
        return clear ? tel.currentBar : plan_.firstBar;
    }

    // Name of a pattern with arrows to step through them. A click on the name lists them all, each
    // with the hits it would play in this bar.
    template <typename Wanted>
    void drawPatternChooser(DrummerEngine& eng, const EngineTelemetrySnapshot& tel, const char* listId,
                            uint32_t paramIdx, const char* const* names, float y, Wanted wanted)
    {
        const float x0 = 566.0f, x1 = 822.0f, y1 = y + 28.0f, arrow = 30.0f;
        const int   count   = kParamSpecs[paramIdx].choiceCount;
        const int   current = paramChoice(paramIdx);
        ImGui::PushID(listId);
        w_.rect(x0, y, x1, y1, kColBtn, 7.0f);
        const auto step = [&](const char* id, float x, Icon icon, int by) {
            const bool clicked = w_.hit(id, x, y, x + arrow, y1);
            const bool hot = ImGui::IsItemHovered();
            if (hot)
                w_.rect(x, y, x + arrow, y1, kColBtnHot, 7.0f);
            w_.icon(icon, x + arrow * 0.5f, 0.5f * (y + y1), 11.0f, hot ? kColWhite : kColLabel);
            if (clicked)
                choose(paramIdx, (current + by + count) % count);
        };
        step("##Before", x0, Icon::Left, -1);
        step("##Next", x1 - arrow, Icon::Right, 1);
        if (w_.hit("##Name", x0 + arrow, y, x1 - arrow, y1))
        {
            openList("##Patterns", x0, y1 + 4.0f);
            previews_.clear();
            for (int i = 0; i < count; ++i)
            {
                const ComposedBar bar = eng.previewPattern(previewBar(tel), paramIdx, i);
                previews_.emplace_back(stepsOf(bar, wanted), gridOf(bar));
            }
        }
        if (ImGui::IsItemHovered())
            w_.rect(x0 + arrow, y, x1 - arrow, y1, kColBtnHot, 0.0f);
        w_.title(0.5f * (x0 + x1), y + 3.5f, 17.0f, kColWhite, names[current], 0);

        if (beginList("##Patterns", x1 - x0))
        {
            for (int i = 0; i < count && i < static_cast<int>(previews_.size()); ++i)
            {
                ImGui::PushID(i);
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const ImVec2 size(360.0f * s_, 24.0f * s_);
                if (ImGui::Selectable("##Pattern", i == current, 0, size))
                    choose(paramIdx, i);
                ImGui::GetWindowDrawList()->AddText(ImVec2(at.x + 4.0f * s_, at.y + 0.5f * (size.y - ImGui::GetTextLineHeight())),
                                                    kColWhite, names[i]);
                drawDots(previews_[static_cast<size_t>(i)].first, previews_[static_cast<size_t>(i)].second,
                         ImVec2(at.x + 150.0f * s_, at.y + size.y * 0.5f), 206.0f * s_, 4.5f * s_, -1);
                ImGui::PopID();
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }

    void drawFillsAndSwing(bool planned)
    {
        const float x0 = 846.0f, x1 = kRight, cx = 0.5f * (x0 + x1), rowH = (kBottom - kBodyTop) / 3.0f, r = 23.0f;
        w_.card(x0, kBodyTop, x1, kBottom);

        float y = kBodyTop;
        w_.beginDisabled(!planned || paramChoice(PARAM_FILL_MODE) != 0);
        drawKnob("##FillAmount", PARAM_FILL_AMOUNT, "Fill amount", cx - 8.0f, y, cx, r,
                 "How often the drummer plays a fill. Turned up, fills come every few bars and not only at the end.");
        const bool locked = on(PARAM_FILL_LOCK);
        if (w_.hit("##FillLock", x1 - 34.0f, y + 4.0f, x1 - 6.0f, y + 32.0f))
            flip(PARAM_FILL_LOCK);
        const bool lockHot = ImGui::IsItemHovered();
        w_.tip(locked ? "Regenerate keeps the fills. Click to let it change them too."
                      : "Click to keep the fills when you regenerate.");
        w_.icon(locked ? Icon::Locked : Icon::Unlocked, x1 - 20.0f, y + 18.0f, 16.0f, locked ? kColAmber : lockHot ? kColWhite : kColDim);
        w_.endDisabled();

        y += rowH;
        w_.beginDisabled(paramChoice(PARAM_FILL_MODE) == 2);
        drawKnob("##FillComplexity", PARAM_FILL_COMPLEXITY, "Fill complexity", cx, y, cx, r, "How much happens in a fill, and how long it gets.");
        w_.endDisabled();

        y += rowH;
        drawKnob("##Swing", PARAM_SWING, "Swing", cx, y, cx, 21.0f, "From straight to a full shuffle.", -8.0f);
        w_.beginDisabled(!planned);
        static constexpr const char* kGrids[] = { "8th", "16th" };
        const int grid = w_.segments("##SwingGrid", cx - 46.0f, y + 96.0f, cx + 46.0f, y + 118.0f, kGrids, 2, paramChoice(PARAM_SWING_GRID));
        if (grid >= 0)
            choose(PARAM_SWING_GRID, grid);
        w_.endDisabled();
    }

    // Knob for a value in percent with its name above it, in a row that starts at `y`.
    void drawKnob(const char* id, uint32_t paramIdx, const char* label, float labelX, float y, float cx, float radius,
                  const char* tip, float shift = 0.0f)
    {
        const auto& spec = kParamSpecs[paramIdx];
        w_.title(labelX, y + 8.0f, 16.0f, kColWhite, label, 0);
        w_.knob(id, paramIdx, values_[paramIdx], spec.min, spec.max, spec.def, cx, y + 61.0f + shift, radius,
                percent(values_[paramIdx], spec.min < 0.0f ? "%+.0f" : "%.0f%%").data(), spec.min < 0.0f);
        w_.tip(tip);
    }

    // --- Drummer page: Details -------------------------------------------------------------------
    // One line of a card: what it is about on the left, the choices to the right of it.
    void drawChoiceRow(const char* id, const char* label, uint32_t paramIdx, float x, float y, float width,
                       const char* tip, const char* const* names = nullptr, float height = 30.0f)
    {
        w_.text(x, y + 0.5f * height - 10.0f, 16.0f, kColLabel, label);
        const auto& spec = kParamSpecs[paramIdx];
        const float labelW = 78.0f;
        const int choice = w_.segments(id, x + labelW, y, x + width, y + height, names != nullptr ? names : spec.choices,
                                       spec.choiceCount, paramChoice(paramIdx));
        w_.tip(tip);
        if (choice >= 0)
            choose(paramIdx, choice);
    }

    void drawDetailsTab(DrummerEngine& eng, const EngineTelemetrySnapshot& tel)
    {
        const bool  planned = on(PARAM_SESSION_MODE);
        const float gap = 10.0f, cardW = 0.5f * (kRight - kLeft - gap), cardH = 0.5f * (kBottom - kBodyTop - gap);
        const float x1 = kLeft, x2 = kLeft + cardW + gap, y1 = kBodyTop, y2 = kBodyTop + cardH + gap;
        const float pad = 16.0f, rowW = cardW - 2.0f * pad;
        for (const float x : { x1, x2 })
            for (const float y : { y1, y2 })
                w_.card(x, y, x + cardW, y + cardH);

        // Feel
        const float column = cardW / 4.0f;
        const auto  centre = [&](int i) { return x1 + column * (static_cast<float>(i) + 0.5f); };
        const float knobY  = y1 + 27.0f;
        w_.title(x1 + pad, y1 + 10.0f, 17.0f, kColAmber, "Feel");
        w_.beginDisabled(!planned);
        drawKnob("##Ghosts", PARAM_GHOST_NOTES, "Ghost notes", centre(0), knobY, centre(0), 23.0f,
                 "Soft snare strokes between the loud ones.");
        drawKnob("##Dynamics", PARAM_DYNAMICS, "Dynamics", centre(1), knobY, centre(1), 23.0f,
                 "The difference between loud and soft hits.");
        w_.endDisabled();
        drawKnob("##Humanize", PARAM_HUMANIZE, "Humanize", centre(2), knobY, centre(2), 23.0f,
                 "How loosely the drummer keeps time.");
        drawKnob("##PushPull", PARAM_PUSH_PULL, "Push / pull", centre(3), knobY, centre(3), 23.0f,
                 "To the right the drummer pushes ahead of the beat, to the left it leans back.");
        w_.beginDisabled(!planned);
        static constexpr const char* kFeels[] = { "Auto", "Normal", "Half-time", "Double-time" };
        drawChoiceRow("##TempoFeel", "Tempo", PARAM_TEMPO_FEEL, x1 + pad, y1 + 139.0f, rowW,
                      "Auto plays half-time when the song is much faster than the style.", kFeels);
        w_.endDisabled();

        // Fills
        static constexpr const char* kWhen[]    = { "Automatic", "When asked", "Never" };
        static constexpr const char* kLengths[] = { "1 beat", "2 beats", "1 bar", "2 bars", "Auto" };
        w_.title(x2 + pad, y1 + 10.0f, 17.0f, kColAmber, "Fills");
        drawChoiceRow("##FillMode", "Play them", PARAM_FILL_MODE, x2 + pad, y1 + 44.0f, rowW,
                      "When asked: only the Fill button, the song and MIDI start a fill.", kWhen);
        w_.beginDisabled(paramChoice(PARAM_FILL_MODE) == 2);
        drawChoiceRow("##FillLength", "Length", PARAM_FILL_LENGTH, x2 + pad, y1 + 84.0f, rowW,
                      "Auto lets Fill complexity decide.", kLengths);
        // Too many for a segmented row, so a dropdown lists them.
        const int fillEnd = std::clamp(paramChoice(PARAM_FILL_END), 0, static_cast<int>(kNumFillEndNames) - 1);
        w_.text(x2 + pad, y1 + 160.0f, 16.0f, kColLabel, "Fill end");
        if (w_.dropDown("##FillEnd", x2 + pad + 78.0f, y1 + 156.0f, x2 + pad + rowW, y1 + 179.0f, kFillEndNames[fillEnd]))
            openList("##FillEndList", x2 + pad + 78.0f, y1 + 183.0f);
        w_.tip("What the drummer plays as a fill lands on the next downbeat.");
        drawChoiceList("##FillEndList", PARAM_FILL_END);
        w_.endDisabled();
        w_.beginDisabled(!planned);
        if (w_.toggle("##KeepFills", x2 + pad + 78.0f, y1 + 129.0f, on(PARAM_FILL_LOCK), "Keep them when regenerating", 16.0f))
            flip(PARAM_FILL_LOCK);

        // Sounds
        static constexpr const char* kSnares[]  = { "Auto", "Center", "Rimshot", "Sidestick", "High tom" };
        static constexpr const char* kHats[]    = { "Auto", "Closed", "Open", "Barks", "Pedal" };
        static constexpr const char* kToms[]    = { "Auto", "Floor", "Low", "Mid", "Floor + mid" };
        static constexpr const char* kCymbals[] = { "Auto", "Ride", "Bell", "Left crash", "Right crash" };
        static constexpr const char* kStrokes[] = { "Auto", "Taps", "Sweeps", "Both", "Rim" };
        struct Hand { const char* name; const char* const* sounds; const char* tip; };
        const auto hand = [&]() -> Hand {
            static constexpr const char* kTip = "What the hand that keeps time plays. Auto follows Intensity.";
            switch (plan_.timekeeper)
            {
                case TimekeeperFocus::Toms:    return { "Toms", kToms, kTip };
                case TimekeeperFocus::Cymbals: return { "Cymbals", kCymbals, kTip };
                case TimekeeperFocus::Snare:   return { "Pulse", kStrokes, "How time is kept on the snare. Sweeps need brushes." };
                default:                       return { "Hi-hat", kHats, kTip };
            }
        }();
        const float rowH = 28.0f, rowAt[] = { y2 + 38.0f, y2 + 72.0f, y2 + 106.0f, y2 + 140.0f };
        w_.title(x1 + pad, y2 + 10.0f, 17.0f, kColAmber, "Sounds");
        drawChoiceRow("##SnareSound", "Snare", PARAM_SNARE_ARTICULATION, x1 + pad, rowAt[1], rowW,
                      "How the snare is hit. Auto follows Intensity.", kSnares, rowH);
        drawChoiceRow("##HandSound", hand.name, PARAM_TIMEKEEPER_ARTICULATION, x1 + pad, rowAt[2], rowW, hand.tip, hand.sounds, rowH);
        w_.endDisabled();
        const bool  bothHandsPlay = eng.styles().get(tel.styleIndex).session.swirl <= 0.0f;
        const float swirlX = x1 + pad + 284.0f;
        w_.beginDisabled(!planned || !plan_.brushes || bothHandsPlay);
        ImGui::SetCursorScreenPos(w_.at(swirlX, rowAt[0]));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(9.0f * s_, 0.5f * (rowH * s_ - ImGui::GetFontSize())));
        drawParamSlider("##Swirl", PARAM_SWIRL, "Swirl %.0f%%", (x1 + pad + rowW - swirlX) * s_);
        ImGui::PopStyleVar();
        w_.tip(!plan_.brushes ? "Only brushes can stir."
               : bothHandsPlay ? "This style is played with both hands, so none is left to stir."
                               : "How much the free hand stirs the snare. At 0 both hands play. One circle always takes whole beats.");
        w_.endDisabled();
        drawChoiceRow("##Brushes", "Play with", PARAM_BRUSHES, x1 + pad, rowAt[0], 276.0f,
                      "Auto picks up brushes when the style, the drummer or the kit is about them.", nullptr, rowH);
        static constexpr std::pair<uint32_t, const char*> kPieces[] = {
            { PARAM_KICK_ENABLED, "Kick" }, { PARAM_SNARE_ENABLED, "Snare" }, { PARAM_HIHAT_ENABLED, "Hi-hat" },
            { PARAM_TOMS_ENABLED, "Toms" }, { PARAM_CYMBALS_ENABLED, "Cymbals" }
        };
        w_.text(x1 + pad, rowAt[3] + 4.0f, 16.0f, kColLabel, "In use");
        const float pieceW = (rowW - 78.0f - 4.0f * 6.0f) / 5.0f;
        for (int i = 0; i < 5; ++i)
        {
            const float x = x1 + pad + 78.0f + (pieceW + 6.0f) * static_cast<float>(i);
            if (w_.button(kPieces[i].second, x, rowAt[3], x + pieceW, rowAt[3] + rowH, kPieces[i].second, Icon::None, on(kPieces[i].first)))
                flip(kPieces[i].first);
            w_.tip("Click to leave this part of the kit out or bring it back.");
        }

        drawFollowCard(eng, tel, x2 + pad, y2, rowW);
    }

    void drawFollowCard(DrummerEngine& eng, const EngineTelemetrySnapshot& tel, float x, float y, float width)
    {
        const bool follow = on(PARAM_FOLLOW_ENABLED);
        const int  bars   = eng.heardTrack().barsHeard();
        w_.title(x, y + 10.0f, 17.0f, kColAmber, "Follow another track");
        if (w_.toggle("##Follow", x, y + 44.0f, follow, "The kick goes along with the side chain", 16.0f))
            flip(PARAM_FOLLOW_ENABLED);

        w_.beginDisabled(!follow);
        char heard[48];
        std::snprintf(heard, sizeof(heard), "%d bar%s heard.", bars, bars == 1 ? "" : "s");
        const bool listening = tel.hearsTrack;
        w_.text(x, y + 80.0f, 16.0f, listening ? kColGreen : bars > 0 ? kColTeal : kColLabel,
                bars > 0 ? heard : listening ? "Listening." : "Choose a track as the side chain of GrooveMind");
        w_.text(x, y + 100.0f, 16.0f, kColLabel,
                bars > 0 ? "Play the song again when that track has changed." : "and play the song once, so that it can be heard.");
        drawKnob("##FollowAmount", PARAM_FOLLOW_AMOUNT, "Amount", x + width - 42.0f, y + 36.0f, x + width - 42.0f, 23.0f,
                 "Turned down, the kick keeps more of its own pattern.");
        w_.endDisabled();
        w_.beginDisabled(bars == 0);
        if (w_.button("##Forget", x, y + 136.0f, x + 196.0f, y + 164.0f, "Forget what was heard"))
            eng.forgetTrack();
        w_.tip("The kick goes back to its own pattern until the song plays again.");
        w_.endDisabled();
    }

    // --- Drummer page: Manual --------------------------------------------------------------------
    // Kick and snare as clickable steps, the rest of the kit around them to look at.
    void drawManualTab(DrummerEngine& eng, const EngineTelemetrySnapshot& tel, const ComposedBar& shown)
    {
        const bool planned = on(PARAM_SESSION_MODE), manualOn = on(PARAM_MANUAL_PATTERN);
        const ManualPattern manual = eng.manualPattern();
        manualPage_ = std::clamp(manualPage_, 0, manual.bars - 1);
        const auto start = [&] {
            if (manualOn)
                return;
            if (manual.kick == 0 && manual.snare == 0) // go on from what is playing instead of from silence
            {
                copyBarToManual(eng, shown);
                manualPage_ = 0; // the only one now
            }
            choose(PARAM_MANUAL_PATTERN, 1);
        };

        w_.beginDisabled(!planned);
        w_.card(kLeft, kBodyTop, kRight, kBottom);
        if (w_.toggle("##Manual", kLeft + 16.0f, kBodyTop + 15.0f, manualOn, "Play my own kick & snare"))
        {
            if (manualOn) choose(PARAM_MANUAL_PATTERN, 0);
            else          start();
        }
        if (manualOn)
        {
            static constexpr const char* kLengths[] = { "1 bar", "2 bars", "4 bars" };
            static constexpr const char* kPages[]   = { "1", "2", "3", "4" };
            const int length = w_.segments("##ManualLength", 300.0f, kBodyTop + 10.0f, 490.0f, kBodyTop + 40.0f, kLengths, 3,
                                           manual.bars == 4 ? 2 : manual.bars - 1);
            if (length >= 0)
                setManualLength(eng, manual, 1 << length);
            if (manual.bars > 1)
            {
                w_.text(516.0f, kBodyTop + 15.0f, 16.0f, kColLabel, "Edit bar");
                const int page = w_.segments("##ManualPage", 572.0f, kBodyTop + 10.0f, 572.0f + 34.0f * static_cast<float>(manual.bars),
                                             kBodyTop + 40.0f, kPages, manual.bars, manualPage_);
                if (page >= 0)
                    manualPage_ = page;
            }
            if (w_.button("##ManualClear", kRight - 86.0f, kBodyTop + 10.0f, kRight - 12.0f, kBodyTop + 40.0f, "Clear"))
                eng.clearManualPattern();
        }
        else
        {
            w_.text(300.0f, kBodyTop + 15.0f, 16.0f, kColDim, "Or just click a kick or snare step to begin with what you hear now.");
        }

        const int   steps = gridOf(shown), perBeat = steps / 4, now = stepNow(tel, steps);
        const float gridX = 150.0f, stepW = (kRight - 12.0f - gridX) / static_cast<float>(steps);
        const auto  xOf   = [&](int st) { return gridX + stepW * static_cast<float>(st); };
        for (int beat = 0; beat < 4; ++beat)
        {
            char num[4];
            std::snprintf(num, sizeof(num), "%d", beat + 1);
            w_.title(xOf(beat * perBeat) + 3.0f, kBodyTop + 48.0f, 16.0f, kColLabel, num);
        }

        const auto cell = [&](int st, float y0, float y1) {
            w_.rect(xOf(st), y0, xOf(st) + stepW - 3.0f, y1, st == now ? kColCardEdge : st % perBeat == 0 ? kColBtn : kColWell, 5.0f);
        };
        const auto lane = [&](const char* name, Icon icon, float y0, float y1, const StepRow& row) {
            w_.icon(icon, kLeft + 30.0f, 0.5f * (y0 + y1), 24.0f, kColDim, 1.4f);
            w_.text(kLeft + 52.0f, 0.5f * (y0 + y1) - 10.0f, 16.0f, kColLabel, name);
            for (int st = 0; st < steps; ++st)
            {
                cell(st, y0, y1);
                const float level = row.level[static_cast<size_t>(st)];
                if (level > 0.0f)
                    w_.rect(xOf(st), y1 - (y1 - y0) * std::clamp(level, 0.2f, 1.0f), xOf(st) + stepW - 3.0f, y1,
                            row.layer[static_cast<size_t>(st)] == EventLayer::Fill ? IM_COL32(240, 93, 94, 130) : IM_COL32(170, 172, 180, 110), 5.0f);
            }
        };

        float y = kBodyTop + 70.0f;
        const bool percussion = paramChoice(PARAM_PERCUSSION) != 0;
        const float small = percussion ? 32.0f : 40.0f;
        if (percussion)
        {
            lane("Percussion", Icon::Tambourine, y, y + small, stepsOf(shown, isPercussion));
            y += small + 5.0f;
        }
        const bool cymbals = plan_.timekeeper == TimekeeperFocus::Cymbals, pulse = plan_.timekeeper == TimekeeperFocus::Snare;
        lane(pulse ? "Soft snare" : cymbals ? "Cymbals" : "Hi-hat", pulse ? Icon::Snare : cymbals ? Icon::Cymbal : Icon::HiHat,
             y, y + small, stepsOf(shown, [this](const DrumEvent& ev) {
                 return isTimekeeping(ev) && pieceToFamily(ev.piece) != DrumFamily::Tom; }));
        y += small + 5.0f;
        lane("Toms", Icon::Tom, y, y + small, stepsOf(shown, [](const DrumEvent& ev) {
                 return !ev.overdub && pieceToFamily(ev.piece) == DrumFamily::Tom; }));
        y += small + 5.0f;

        const float tall = 0.5f * (kBottom - 12.0f - y - 5.0f);
        for (const bool snare : { true, false })
        {
            const StepRow played = stepsOf(shown, [&](const DrumEvent& ev) { return snare ? isSnare(ev) : isKick(ev); });
            w_.icon(snare ? Icon::Snare : Icon::Kick, kLeft + 30.0f, y + tall * 0.5f, 30.0f, manualOn ? kColAmber : kColWhite);
            w_.title(kLeft + 52.0f, y + tall * 0.5f - 11.0f, 18.0f, kColWhite, snare ? "Snare" : "Kick");
            ImGui::PushID(snare ? "##SnareSteps" : "##KickSteps");
            for (int st = 0; st < steps; ++st)
            {
                const auto slot = [&] { return manualPage_ * ManualPattern::kSlotsPerBar + (st / perBeat) * 4 + st % perBeat; };
                const bool set  = manualOn && (((snare ? manual.snare : manual.kick) >> slot()) & 1u) != 0u;
                const float level = manualOn ? (set ? 1.0f : 0.0f) : played.level[static_cast<size_t>(st)];
                cell(st, y, y + tall);
                ImGui::PushID(st);
                if (w_.hit("##Step", xOf(st), y, xOf(st) + stepW - 3.0f, y + tall))
                {
                    start();
                    eng.setManualStep(snare, slot(), level <= 0.0f);
                }
                const bool hot = ImGui::IsItemHovered();
                ImGui::PopID();
                if (level > 0.0f)
                    w_.rect(xOf(st), y + tall * (1.0f - std::clamp(level, 0.25f, 1.0f)), xOf(st) + stepW - 3.0f, y + tall,
                            manualOn ? kColAmber : IM_COL32(255, 171, 65, 120), 5.0f);
                if (hot)
                    ImGui::GetWindowDrawList()->AddRect(w_.at(xOf(st), y), w_.at(xOf(st) + stepW - 3.0f, y + tall),
                                                        w_.tint(kColWhite), 5.0f * s_, 0, 1.5f * s_);
            }
            ImGui::PopID();
            y += tall + 5.0f;
        }
        w_.endDisabled();
    }

    // Bars that are added go on with the ones there are, unless something was typed into them before.
    static void setManualLength(DrummerEngine& eng, const ManualPattern& manual, int bars)
    {
        constexpr int kSlots = ManualPattern::kSlotsPerBar;
        const auto set = [](uint64_t lane, int slot) { return ((lane >> slot) & 1u) != 0u; };
        for (int bar = manual.bars; bar < bars; ++bar)
        {
            bool typed = false;
            for (int i = 0; i < kSlots; ++i)
                typed |= set(manual.kick | manual.snare, bar * kSlots + i);
            for (int i = 0; i < kSlots && !typed; ++i)
            {
                eng.setManualStep(true,  bar * kSlots + i, set(manual.snare, (bar % manual.bars) * kSlots + i));
                eng.setManualStep(false, bar * kSlots + i, set(manual.kick,  (bar % manual.bars) * kSlots + i));
            }
        }
        eng.setManualBars(bars);
    }

    void copyBarToManual(DrummerEngine& eng, const ComposedBar& bar) const
    {
        const int perBeat = bar.subdivisions == 12 ? 3 : 4;
        eng.setManualBars(1);
        for (int e = 0; e < bar.count; ++e)
        {
            const auto& ev = bar.events[static_cast<size_t>(e)];
            const bool snare = isSnare(ev), ghost = snare && !ev.anchor && ev.velocity < 0.40f; // played by Ghost Notes
            if (ev.muted || ev.layer != EventLayer::Groove || ghost || (!snare && !isKick(ev)))
                continue;
            eng.setManualStep(snare, (ev.stepIndex / perBeat) * 4 + ev.stepIndex % perBeat, true);
        }
    }

    // --- Tool pages ------------------------------------------------------------------------------
    void drawToolPage(DrummerEngine* eng, const EngineTelemetrySnapshot& tel, const SfzSamplerTelemetry& sfz)
    {
        if (w_.button("##Back", kLeft, 62.0f, kLeft + 104.0f, 92.0f, "Drummer", Icon::Left))
            page_ = Page::Drummer;
        w_.title(kLeft + 120.0f, 65.0f, 21.0f, kColWhite, kPageNames[static_cast<int>(page_)]);
        if (page_ == Page::Kit && kit3D_.cameraMoved()
            && w_.button("##ResetView", kLeft + kKitCardW - 100.0f, 62.0f, kLeft + kKitCardW, 92.0f, "Reset view"))
            kit3D_.resetCamera();

        ImGui::SetCursorScreenPos(w_.at(kLeft, 102.0f));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
        const bool open = ImGui::BeginChild("##Tool", ImVec2((kRight - kLeft) * s_, (kBottom - 102.0f) * s_), 0,
                                            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleColor();
        if (open)
        {
            switch (page_)
            {
                case Page::Kit:       drawKitPage(*eng, tel); break;
                case Page::Song:      drawSongPage(*eng, tel); break;
                case Page::BarEditor: drawBarEditorPage(*eng, tel); break;
                case Page::Mixer:     drawMixerPage(*eng, tel, sfz); break;
                case Page::Setup:     drawSetupPage(*eng, sfz); break;
                case Page::Drummer:
                case Page::Count:
                default:              break;
            }
        }
        ImGui::EndChild();
    }

    // A card inside a tool page. End it with ImGui::EndChild().
    bool beginCard(const char* id, float width, float height, ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar) const
    {
        return ImGui::BeginChild(id, ImVec2(width, height), ImGuiChildFlags_AlwaysUseWindowPadding, flags);
    }

    void cardTitle(const char* str) const
    {
        const FontScope font(w_.bold(), 17.0f * s_);
        textCol(kColAmber, "%s", str);
    }

    // Slider for a parameter, with its name written into it.
    void drawParamSlider(const char* id, uint32_t paramIdx, const char* fmt, float width = -1.0f, float scale = 100.0f)
    {
        const auto& spec = kParamSpecs[paramIdx];
        float shown = values_[paramIdx] * scale;
        ImGui::SetNextItemWidth(width);
        const bool moved = barSlider(id, &shown, spec.min * scale, spec.max * scale, fmt, false, spec.def * scale);
        if (ImGui::IsItemActivated())   beginEdit(paramIdx);
        if (moved)                      setParam(paramIdx, shown / scale);
        if (ImGui::IsItemDeactivated()) endEdit(paramIdx);
    }

    bool drawCheck(const char* label, uint32_t paramIdx)
    {
        bool set = on(paramIdx);
        if (!ImGui::Checkbox(label, &set))
            return false;
        choose(paramIdx, set ? 1.0f : 0.0f);
        return true;
    }

    // --- Kit & Feel ------------------------------------------------------------------------------
    void drawKitPage(DrummerEngine& eng, const EngineTelemetrySnapshot& tel)
    {
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float  gap   = 10.0f * s_;

        if (beginCard("##Kit3D", kKitCardW * s_, avail.y))
        {
            const auto touched = kit3D_.render(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail(),
                                               tel.pieceEnergy, tel.swirlTurn, tel.limbEnergy, eng.drummers().get(tel.drummerIndex).leftHanded,
                                               ImGui::GetIO().DeltaTime, s_);
            if (touched.clickedPiece)
            {
                post(eng, EngineCommandKind::AuditionPiece, static_cast<int>(touched.piece), 0, touched.auditionVel);
                editorBrushPiece_ = touched.piece;
            }
        }
        ImGui::EndChild();
        ImGui::SameLine(0.0f, gap);

        ImGui::BeginGroup();
        if (beginCard("##Strength", 0.0f, 104.0f * s_))
        {
            cardTitle("Strength");
            drawParamSlider("##Loudness", PARAM_LOUDNESS, "Loudness %.0f%%");
            drawParamSlider("##Accents", PARAM_ACCENT_AMOUNT, "Accents %.0f%%");
        }
        ImGui::EndChild();

        if (beginCard("##Timing", 0.0f, 190.0f * s_))
        {
            cardTitle("Timing");
            drawParamSlider("##Pocket", PARAM_GROOVE, "Pocket %.0f%%");
            w_.tip("How much of the drummer's own early and late hits you hear.");
            drawParamSlider("##TimingVariation", PARAM_HUMANIZE, "Uneven timing %.0f%%");
            float power = eng.powerVariation() * 100.0f;
            ImGui::SetNextItemWidth(-1.0f);
            if (barSlider("##PowerVariation", &power, 0.0f, 100.0f, "Uneven strength %.0f%%", false, 50.0f))
                post(eng, EngineCommandKind::SetPowerVariation, 0, 0, power * 0.01f);

            const auto delay = [&](const char* id, const char* fmt, DrumFamily family, float width) {
                float ms = eng.pocketTrimMs(family);
                ImGui::SetNextItemWidth(width);
                if (barSlider(id, &ms, -20.0f, 20.0f, fmt, true, 0.0f))
                    post(eng, EngineCommandKind::SetPocketTrim, static_cast<int>(family), 0, ms);
            };
            textCol(kColLabel, "Play earlier or later");
            const float third = (ImGui::GetContentRegionAvail().x - 2.0f * ImGui::GetStyle().ItemSpacing.x) / 3.0f;
            delay("##DelayKick",  "Kick %+.0f ms",  DrumFamily::Kick,  third); ImGui::SameLine();
            delay("##DelaySnare", "Snare %+.0f ms", DrumFamily::Snare, third); ImGui::SameLine();
            delay("##DelayHat",   "Hat %+.0f ms",   DrumFamily::HiHat, third);
        }
        ImGui::EndChild();

        if (beginCard("##Layers", 0.0f, 0.0f))
        {
            cardTitle("Playing");
            bool groove = eng.grooveLayerEnabled(), accents = eng.accentLayerEnabled(), fills = eng.fillLayerEnabled();
            bool changed = ImGui::Checkbox("Groove", &groove); ImGui::SameLine(0.0f, 16.0f * s_);
            changed |= ImGui::Checkbox("Accents", &accents);   ImGui::SameLine(0.0f, 16.0f * s_);
            changed |= ImGui::Checkbox("Fills", &fills);
            if (changed)
                post(eng, EngineCommandKind::SetLayerFlags, (groove ? 1 : 0) | (accents ? 2 : 0) | (fills ? 4 : 0));
            bool freePlay = !on(PARAM_SESSION_MODE);
            if (ImGui::Checkbox("Free play", &freePlay))
                choose(PARAM_SESSION_MODE, freePlay ? 0 : 1);
            ImGui::PushTextWrapPos(0.0f);
            textCol(kColDim, "Free play makes up every bar as it comes, without regions, patterns or planned fills.");
            ImGui::PopTextWrapPos();
        }
        ImGui::EndChild();
        ImGui::EndGroup();
    }

    // --- Song ------------------------------------------------------------------------------------
    void drawSongPage(DrummerEngine& eng, const EngineTelemetrySnapshot& tel)
    {
        const SongArranger arr = eng.getArrangerSnapshot();
        selectedPartIdx_ = std::clamp(selectedPartIdx_, 0, std::max(0, arr.partCount() - 1));

        if (beginCard("##Parts", 0.0f, 196.0f * s_))
        {
            drawCheck("Play this song", PARAM_ARRANGER_ENABLED);
            ImGui::SameLine(0.0f, 20.0f * s_);
            if (ImGui::Button("Add part"))
            {
                EngineCommand cmd;
                cmd.kind = EngineCommandKind::AddArrangerPart;
                cmd.songPart = SongPart{};
                cmd.songPart.sectionIndex = 3; // Chorus
                cmd.songPart.bars = 8;
                eng.postCommand(cmd);
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(arr.partCount() <= 1);
            if (ImGui::Button("Delete part"))
                post(eng, EngineCommandKind::RemoveArrangerPart, selectedPartIdx_);
            ImGui::EndDisabled();
            for (const int by : { -1, 1 })
            {
                const int to = selectedPartIdx_ + by;
                ImGui::SameLine();
                ImGui::BeginDisabled(to < 0 || to >= arr.partCount());
                if (ImGui::Button(by < 0 ? "Move left" : "Move right"))
                {
                    post(eng, EngineCommandKind::MoveArrangerPart, selectedPartIdx_, to);
                    selectedPartIdx_ = to;
                }
                ImGui::EndDisabled();
            }
            ImGui::SameLine();
            if (ImGui::Button("Start over"))
                post(eng, EngineCommandKind::ResetArranger);
            ImGui::SameLine();
            const char* const exportLabel = "Export song as MIDI";
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x
                                 - ImGui::CalcTextSize(exportLabel).x - 2.0f * ImGui::GetStyle().FramePadding.x);
            if (ImGui::Button(exportLabel))
                triggerMidiExport(eng.exportArrangementMidi(), "groovemind_song.mid");

            textCol(kColDim, "%d parts, %d bars. Click a part to change it.", arr.partCount(), arr.totalBars());
            drawSongStrip(arr, tel);
        }
        ImGui::EndChild();

        if (beginCard("##Part", 0.0f, 180.0f * s_) && selectedPartIdx_ < arr.partCount())
            drawSongPart(eng, arr.part(selectedPartIdx_));
        ImGui::EndChild();

        if (beginCard("##LiveLoop", 0.0f, 0.0f))
        {
            cardTitle("LiveLoop");
            ImGui::SameLine();
            textCol(kColDim, "Holds on to the bars just played and repeats them.");
            const bool looping = on(PARAM_LIVELOOP_ENABLED);
            bool wanted = looping;
            if (ImGui::Checkbox("Loop", &wanted))
            {
                if (wanted)
                    post(eng, EngineCommandKind::CaptureLiveLoop);
                choose(PARAM_LIVELOOP_ENABLED, wanted ? 1.0f : 0.0f);
            }
            ImGui::SameLine(0.0f, 20.0f * s_);
            for (const int bars : { 1, 2, 4 })
            {
                char label[16];
                std::snprintf(label, sizeof(label), bars > 1 ? "%d bars" : "%d bar", bars);
                if (litButton(label, tel.liveLoopBars == bars))
                    post(eng, EngineCommandKind::SetLiveLoopLength, bars);
                ImGui::SameLine();
            }
            ImGui::SameLine(0.0f, 20.0f * s_);
            if (ImGui::Button("Take the bars playing now"))
            {
                post(eng, EngineCommandKind::CaptureLiveLoop);
                choose(PARAM_LIVELOOP_ENABLED, 1);
            }
            ImGui::SameLine();
            if (ImGui::Button("Another take"))
            {
                post(eng, EngineCommandKind::RerollLiveLoop);
                choose(PARAM_LIVELOOP_ENABLED, 1);
            }
            ImGui::SameLine();
            if (ImGui::Button("Export loop as MIDI"))
                triggerMidiExport(eng.exportLiveLoopMidi(), "groovemind_liveloop.mid");
        }
        ImGui::EndChild();
    }

    static bool litButton(const char* label, bool lit)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, lit ? kColAmber : kColBtn);
        ImGui::PushStyleColor(ImGuiCol_Text, lit ? kColInk : kColWhite);
        if (lit)
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kColAmber);
        const bool clicked = ImGui::Button(label);
        ImGui::PopStyleColor(lit ? 3 : 2);
        return clicked;
    }

    void drawSongStrip(const SongArranger& arr, const EngineTelemetrySnapshot& tel)
    {
        const ImVec2 p0 = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
        ImDrawList* const dl = ImGui::GetWindowDrawList();
        const FontScope font(w_.bold(), 16.0f * s_);

        // Every part stays wide enough to click; the rest of the width goes by length.
        const float least = std::min(54.0f * s_, size.x / static_cast<float>(std::max(1, arr.partCount())));
        const float perBar = (size.x - least * static_cast<float>(arr.partCount())) / static_cast<float>(std::max(1, arr.totalBars()));
        float x = p0.x;
        for (int i = 0; i < arr.partCount(); ++i)
        {
            const auto&  part = arr.part(i);
            const ImVec2 b0(x, p0.y), b1(x + least + perBar * static_cast<float>(part.bars) - 3.0f * s_, p0.y + size.y);
            x = b1.x + 3.0f * s_;
            ImGui::SetCursorScreenPos(b0);
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##SongPart", ImVec2(std::max(4.0f, b1.x - b0.x), size.y)))
                selectedPartIdx_ = i;
            const bool hot = ImGui::IsItemHovered();
            ImGui::PopID();

            const bool playing = tel.arrangerEnabled && tel.playing && i == tel.activePartIndex;
            const ImU32 color = kSectionColors[std::clamp(part.sectionIndex, 0, 6)];
            dl->AddRectFilled(b0, b1, i == selectedPartIdx_ || hot ? color : duskdaf::scaleAlpha(color, 0.62f), 6.0f * s_);
            if (part.transitionFill)
                dl->AddRectFilled(ImVec2(b1.x - 8.0f * s_, b0.y + 5.0f * s_), ImVec2(b1.x - 4.0f * s_, b1.y - 5.0f * s_), kColAmber, 2.0f * s_);
            if (i == selectedPartIdx_)
                dl->AddRect(b0, b1, kColWhite, 6.0f * s_, 0, 2.0f * s_);
            if (playing)
            {
                const float at = (static_cast<float>(tel.barInPart) + static_cast<float>(tel.beatInBar) * 0.25f)
                               / static_cast<float>(std::max(1, part.bars));
                const float px = b0.x + std::clamp(at, 0.0f, 1.0f) * (b1.x - b0.x);
                dl->AddLine(ImVec2(px, b0.y), ImVec2(px, b1.y), kColWhite, 2.0f * s_);
            }
            char label[48];
            std::snprintf(label, sizeof(label), "%s\n%d %s", kSectionNames[std::clamp(part.sectionIndex, 0, 6)], part.bars,
                          part.bars > 1 ? "bars" : "bar");
            dl->PushClipRect(b0, ImVec2(b1.x - 8.0f * s_, b1.y), true);
            dl->AddText(ImVec2(b0.x + 8.0f * s_, b0.y + 6.0f * s_), kColWhite, label);
            dl->PopClipRect();
        }
    }

    void drawSongPart(DrummerEngine& eng, SongPart part)
    {
        bool changed = false;
        const float columnW = (ImGui::GetContentRegionAvail().x - 24.0f * s_) * 0.5f;
        const float half    = (columnW - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        const ImVec2 start  = ImGui::GetCursorPos();

        // Slider that belongs to a switch: a negative value means the switch is off.
        const auto own = [&](const char* label, const char* id, const char* fmt, float& value, float initial) {
            bool set = value >= 0.0f;
            if (ImGui::Checkbox(label, &set))
            {
                value   = set ? initial : -1.0f;
                changed = true;
            }
            ImGui::SameLine(half + ImGui::GetStyle().ItemSpacing.x);
            ImGui::BeginDisabled(!set);
            float shown = std::max(0.0f, value) * 100.0f;
            ImGui::SetNextItemWidth(half);
            if (barSlider(id, &shown, 5.0f, 100.0f, set ? fmt : "as on the Drummer page"))
            {
                value   = shown * 0.01f;
                changed = true;
            }
            ImGui::EndDisabled();
        };

        ImGui::BeginGroup();
        char title[48];
        std::snprintf(title, sizeof(title), "Part %d", selectedPartIdx_ + 1);
        cardTitle(title);
        ImGui::SetNextItemWidth(half);
        changed |= combo("##PartSection", &part.sectionIndex, kSectionNames, kNumSections);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(half);
        changed |= barSlider("##PartBars", &part.bars, 1, 32, part.bars > 1 ? "%d bars" : "%d bar");
        own("Own intensity", "##PartIntensity", "Intensity %.0f%%", part.energyOverride, 0.70f);
        own("Own complexity", "##PartComplexity", "Complexity %.0f%%", part.complexityOverride, std::max(0.05f, values_[PARAM_COMPLEXITY]));
        ImGui::EndGroup();

        ImGui::SetCursorPos(ImVec2(start.x + columnW + 24.0f * s_, start.y));
        ImGui::BeginGroup();
        cardTitle("Fills");
        const float left = ImGui::GetCursorPosX();
        const auto  percentSlider = [&](const char* id, const char* fmt, float& value) {
            float shown = value * 100.0f;
            ImGui::SetNextItemWidth(half);
            if (barSlider(id, &shown, 10.0f, 100.0f, fmt))
            {
                value   = shown * 0.01f;
                changed = true;
            }
        };
        changed |= ImGui::Checkbox("Fill into the next part", &part.transitionFill);
        ImGui::BeginDisabled(!part.transitionFill);
        int length = kNumFillLengths - 1; // Auto, and before it the longest fill there is
        if (part.transitionFillBeats > 0)
            for (length = 0; length + 2 < kNumFillLengths && kFillLengthBeats[length] < part.transitionFillBeats;)
                ++length;
        ImGui::SetNextItemWidth(half);
        if (beginCombo("##PartFillLength", kFillLengthNames[length]))
        {
            for (int i = 0; i < kNumFillLengths; ++i)
                if (ImGui::Selectable(kFillLengthNames[i], i == length))
                {
                    part.transitionFillBeats = kFillLengthBeats[i];
                    changed = true;
                }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        percentSlider("##PartFillComplexity", "Complexity %.0f%%", part.transitionIntensity);
        ImGui::EndDisabled();

        ImGui::SetCursorPosX(left);
        ImGui::SetNextItemWidth(columnW);
        changed |= barSlider("##PartRepeat", &part.repetitionFillEvery, 0, 8,
                             part.repetitionFillEvery < 2 ? "No small fills in between" : "Small fill every %d bars");
        ImGui::BeginDisabled(part.repetitionFillEvery < 2);
        ImGui::SetNextItemWidth(half);
        changed |= barSlider("##PartRepeatBeats", &part.repetitionFillBeats, 1, 4, part.repetitionFillBeats > 1 ? "%d beats" : "%d beat");
        ImGui::SameLine();
        percentSlider("##PartRepeatComplexity", "Complexity %.0f%%", part.repetitionIntensity);
        ImGui::EndDisabled();
        ImGui::EndGroup();

        if (changed)
        {
            EngineCommand cmd;
            cmd.kind = EngineCommandKind::UpdateArrangerPart;
            cmd.a = selectedPartIdx_;
            cmd.songPart = part;
            eng.postCommand(cmd);
        }
    }

    // --- Bar Editor ------------------------------------------------------------------------------
    void drawBarEditorPage(DrummerEngine& eng, const EngineTelemetrySnapshot& tel)
    {
        const ComposedBar bar = eng.getDisplayBarSnapshot();
        const UserBarEditSet edits = eng.getUserEditsSnapshot();
        const int steps = std::max(12, bar.subdivisions);

        if (beginCard("##Brush", 0.0f, 48.0f * s_))
        {
            ImGui::AlignTextToFramePadding();
            textCol(kColLabel, "Put in");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(160.0f * s_);
            if (beginCombo("##BrushPiece", getPieceInfo(editorBrushPiece_).name))
            {
                for (int i = 0; i < kNumDrumPieces; ++i)
                {
                    const auto p = static_cast<DrumPiece>(i);
                    if (isSustained(p)) // goes on through the steps instead of falling on one
                        continue;
                    if (ImGui::Selectable(getPieceInfo(p).name, p == editorBrushPiece_))
                        editorBrushPiece_ = p;
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            float strength = editorBrushVel_ * 100.0f;
            ImGui::SetNextItemWidth(150.0f * s_);
            if (barSlider("##BrushStrength", &strength, 10.0f, 100.0f, "Strength %.0f%%"))
                editorBrushVel_ = strength * 0.01f;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150.0f * s_);
            barSlider("##BrushTiming", &editorBrushNudgeMs_, -25.0f, 25.0f, "Timing %+.0f ms", true, 0.0f);
            ImGui::SameLine();
            if (ImGui::Button("Undo all edits"))
                post(eng, EngineCommandKind::ClearLimbEdits);

            ImGui::SameLine(0.0f, 24.0f * s_);
            textCol(kLayerColors[0], "Groove"); ImGui::SameLine();
            textCol(kLayerColors[1], "Accent"); ImGui::SameLine();
            textCol(kLayerColors[2], "Fill");   ImGui::SameLine();
            textCol(kLayerColors[3], "Yours");
        }
        ImGui::EndChild();

        // One lane per hand and foot
        if (beginCard("##Limbs", 0.0f, 0.0f))
        {
            textCol(kColDim, "Click a step to put a hit in or take yours out again. Right-click to silence what the drummer plays there.");

            const ImVec2 avail     = ImGui::GetContentRegionAvail();
            const ImVec2 origin    = ImGui::GetCursorScreenPos();
            const float  labelColW = 100.0f * s_;
            const float  cellW     = (avail.x - labelColW) / static_cast<float>(steps);
            const float  gridTop   = origin.y + 22.0f * s_;
            const float  rowH      = (avail.y - 22.0f * s_) / static_cast<float>(kNumLimbs);
            const int    perBeat   = steps / 4;
            const int    curStep   = stepNow(tel, steps);
            const Limb   stirring  = stirringHand(bar);
            ImDrawList* const dl = ImGui::GetWindowDrawList();

            for (int beat = 0; beat * perBeat < steps; ++beat)
            {
                char num[16];
                std::snprintf(num, sizeof(num), "%d", beat + 1);
                dl->AddText(ImVec2(origin.x + labelColW + static_cast<float>(beat * perBeat) * cellW + 4.0f * s_, origin.y),
                            curStep >= 0 && curStep / perBeat == beat ? kColAmber : kColLabel, num);
            }

            for (int l = 0; l < kNumLimbs; ++l)
            {
                const auto  limb = static_cast<Limb>(l);
                const float y0   = gridTop + static_cast<float>(l) * rowH;
                dl->AddText(ImVec2(origin.x, y0 + (rowH - ImGui::GetTextLineHeight()) * 0.5f), kColWhite, kLimbNames[l]);

                for (int st = 0; st < steps; ++st)
                {
                    const float x0 = origin.x + labelColW + static_cast<float>(st) * cellW;
                    const ImVec2 c0(x0, y0 + 2.0f * s_);
                    const ImVec2 c1(x0 + cellW - 3.0f * s_, y0 + rowH - 3.0f * s_);

                    const DrumEvent* foundEv = nullptr;
                    for (int e = 0; e < bar.count; ++e)
                    {
                        const auto& ev = bar.events[static_cast<size_t>(e)];
                        if (!ev.muted && !ev.overdub && !isSustained(ev.piece) && ev.limb == limb && static_cast<int>(ev.stepIndex) == st)
                        {
                            foundEv = &ev;
                            break;
                        }
                    }
                    const UserLimbEdit* uEdit = edits.find(static_cast<uint8_t>(st), limb);
                    const bool userMuted = (uEdit != nullptr && uEdit->muteProcedural && !uEdit->addHit);

                    ImGui::SetCursorScreenPos(c0);
                    ImGui::PushID(l * 100 + st);
                    ImGui::InvisibleButton("##LimbStep", ImVec2(std::max(4.0f, c1.x - c0.x), std::max(4.0f, c1.y - c0.y)));
                    ImGui::PopID();
                    const bool hot = ImGui::IsItemHovered();

                    dl->AddRectFilled(c0, c1, st == curStep ? kColCardEdge : st % perBeat == 0 ? kColBtn : kColWell, 5.0f * s_);
                    if (foundEv != nullptr)
                    {
                        const ImU32 col = kLayerColors[static_cast<size_t>(foundEv->layer) & 3u];
                        const float barTop = c1.y - std::clamp(foundEv->velocity, 0.12f, 1.0f) * (c1.y - c0.y);
                        dl->AddRectFilled(ImVec2(c0.x, barTop), c1, duskdaf::scaleAlpha(col, 0.80f), 5.0f * s_);
                        dl->AddText(ImVec2(c0.x + 5.0f * s_, c0.y + 4.0f * s_), kColWhite, getPieceInfo(foundEv->piece).shortName);

                        // Left of the middle = early, right of it = late.
                        const float offset = std::clamp(foundEv->timingOffsetMs / 25.0f, -1.0f, 1.0f);
                        dl->AddCircleFilled(ImVec2(0.5f * (c0.x + c1.x) + offset * cellW * 0.34f, c1.y - 8.0f * s_), 2.5f * s_, kColWhite);
                    }
                    else if (userMuted)
                    {
                        dl->AddText(ImVec2(c0.x + 5.0f * s_, c0.y + 4.0f * s_), kColDim, "silent");
                    }
                    if (hot)
                        dl->AddRect(c0, c1, kColWhite, 5.0f * s_, 0, 1.5f * s_);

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
                            // Feet play what feet can play, whatever piece is chosen.
                            if (limb == Limb::RightFoot)      cmd.limbEdit.piece = DrumPiece::Kick;
                            else if (limb == Limb::LeftFoot)  cmd.limbEdit.piece = DrumPiece::HiHatPedal;
                            else                              cmd.limbEdit.piece = getPieceInfo(editorBrushPiece_).isFootPiece ? DrumPiece::Snare : editorBrushPiece_;
                            cmd.limbEdit.velocity       = editorBrushVel_;
                            cmd.limbEdit.timingOffsetMs = editorBrushNudgeMs_;
                            cmd.limbEdit.addHit         = true;
                            cmd.limbEdit.muteProcedural = false;
                            cmd.limbEdit.active         = true;
                        }
                        eng.postCommand(cmd);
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
                        eng.postCommand(cmd);
                    }
                }
                if (stirring == limb)
                {
                    dl->AddText(ImVec2(origin.x, y0 + 0.5f * rowH + 0.6f * ImGui::GetTextLineHeight()), kColDim, "stirring");
                    drawSwirls(bar, tel.bpm, [&](double beat) {
                                   return origin.x + labelColW + static_cast<float>(beat * perBeat) * cellW; },
                               y0 + 0.55f * rowH, 0.20f * rowH, 2.0f * s_, IM_COL32(255, 253, 245, 200));
                }
            }
        }
        ImGui::EndChild();
    }

    // --- Mixer -----------------------------------------------------------------------------------
    void drawMixerPage(DrummerEngine& eng, const EngineTelemetrySnapshot& tel, const SfzSamplerTelemetry& sfz)
    {
        static constexpr const char* kStripNames[kNumMixerBuses] = {
            "Main", "Kick", "Snare", "Hi-hat", "Toms", "Overheads", "Room", "Percussion"
        };
        const float gap     = 6.0f * s_;
        const float bottomH = 116.0f * s_;
        const float stripsH = ImGui::GetContentRegionAvail().y - bottomH - 8.0f * s_;
        const float stripW  = (ImGui::GetContentRegionAvail().x - 7.0f * gap) / 8.0f;
        auto& mix = eng.mixer();

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f * s_, 8.0f * s_));
        for (int b = 0; b < kNumMixerBuses; ++b)
        {
            if (b > 0) ImGui::SameLine(0.0f, gap);
            ImGui::PushID(b);
            if (beginCard("##Strip", stripW, stripsH))
            {
                auto ch = mix.getChannelSettings(b);
                const auto  m = tel.mixerMeters[static_cast<size_t>(b)];
                const float w = ImGui::GetContentRegionAvail().x;
                {
                    const FontScope font(w_.bold(), 17.0f * s_);
                    textCol(b == BUS_MAIN ? kColAmber : kColWhite, "%s", kStripNames[b]);
                }

                // Level on top, gain reduction from the right below it
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float  h = 10.0f * s_, level = std::clamp(std::max(m.peakL, m.peakR), 0.0f, 1.0f);
                ImDrawList* const dl = ImGui::GetWindowDrawList();
                dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), kColWell, 2.0f * s_);
                dl->AddRectFilled(p, ImVec2(p.x + w * level, p.y + h * 0.60f), level > 0.88f ? kColCoral : kColGreen, 2.0f * s_);
                dl->AddRectFilled(ImVec2(p.x + w * (1.0f - std::clamp(m.grDb / 18.0f, 0.0f, 1.0f)), p.y + h * 0.65f),
                                  ImVec2(p.x + w, p.y + h), kColAmber, 2.0f * s_);
                ImGui::Dummy(ImVec2(w, h));

                const auto slider = [&](const char* id, float* v, float lo, float hi, const char* fmt, bool centred = false) {
                    ImGui::SetNextItemWidth(w);
                    return centred ? barSlider(id, v, lo, hi, fmt, true, 0.0f) : barSlider(id, v, lo, hi, fmt);
                };
                ImGui::SetNextItemWidth(w);
                if (b == BUS_MAIN)
                    drawParamSlider("##Gain", PARAM_MAIN_GAIN_DB, "%+.1f dB", w, 1.0f);
                else if (barSlider("##Gain", &ch.gainDb, -48.0f, 12.0f, "%+.1f dB", false, 0.0f))
                    mix.setChannelGainDb(b, ch.gainDb);
                float pan = ch.pan * 100.0f;
                if (slider("##Pan", &pan, -100.0f, 100.0f, pan < -0.5f ? "Left %.0f" : pan > 0.5f ? "Right %.0f" : "Center", true))
                    mix.setChannelPan(b, pan * 0.01f);

                const float button = (w - (b > 0 ? 2.0f : 0.0f) * 4.0f * s_) / (b > 0 ? 3.0f : 1.0f);
                if (stripButton("Mute", button, ch.mute, kColCoral)) mix.setChannelMute(b, !ch.mute);
                if (b > 0)
                {
                    ImGui::SameLine(0.0f, 4.0f * s_);
                    if (stripButton("Solo", button, ch.solo, kColAmber)) mix.setChannelSolo(b, !ch.solo);
                    ImGui::SameLine(0.0f, 4.0f * s_);
                    if (stripButton("Mix", button, ch.routeToMain, kColTeal)) mix.setChannelRouteToMain(b, !ch.routeToMain);
                    w_.tip("Send this channel to Main as well as to its own output.");
                }

                bool eqChanged = slider("##High", &ch.eqHighDb, -12.0f, 12.0f, "High %+.1f", true);
                eqChanged |= slider("##Mid", &ch.eqMidDb, -12.0f, 12.0f, "Mid %+.1f", true);
                eqChanged |= slider("##Low", &ch.eqLowDb, -12.0f, 12.0f, "Low %+.1f", true);
                if (eqChanged) mix.setChannelEq(b, ch.eqLowDb, ch.eqMidDb, ch.eqHighDb);

                if (stripButton("Compressor", w, ch.compEnabled, kColAmber))
                    mix.setChannelCompEnabled(b, !ch.compEnabled);
                ImGui::BeginDisabled(!ch.compEnabled);
                bool compChanged = slider("##Threshold", &ch.compThresholdDb, -36.0f, 0.0f, "Above %.0f dB");
                compChanged |= slider("##Ratio", &ch.compRatio, 1.0f, 12.0f, "%.1f : 1");
                if (compChanged) mix.setChannelComp(b, ch.compThresholdDb, ch.compRatio, ch.compMakeupDb);
                ImGui::EndDisabled();

                if (b > 0)
                {
                    float send = ch.delaySend * 100.0f;
                    if (slider("##Send", &send, 0.0f, 100.0f, "Delay %.0f%%"))
                        mix.setChannelDelaySend(b, send * 0.01f);
                }
            }
            ImGui::EndChild();
            ImGui::PopID();
        }
        ImGui::PopStyleVar();

        const float halfW = (ImGui::GetContentRegionAvail().x - 8.0f * s_) * 0.5f;
        if (beginCard("##Delay", halfW, 0.0f))
        {
            static constexpr const char* kSyncNames[] = { "1/16", "1/8", "1/8 dotted", "1/4" };
            cardTitle("Delay");
            auto ds = mix.getDelaySettings();
            bool changed = ImGui::Checkbox("On", &ds.enabled);
            ImGui::SameLine(0.0f, 16.0f * s_);
            ImGui::SetNextItemWidth(130.0f * s_);
            changed |= combo("##Sync", &ds.syncIndex, kSyncNames, 4);

            const float w = (ImGui::GetContentRegionAvail().x - 2.0f * ImGui::GetStyle().ItemSpacing.x) / 3.0f;
            float feedback = ds.feedback * 100.0f, wide = ds.pingPong * 100.0f;
            ImGui::SetNextItemWidth(w);
            if (barSlider("##Feedback", &feedback, 0.0f, 85.0f, "Feedback %.0f%%")) { ds.feedback = feedback * 0.01f; changed = true; }
            ImGui::SameLine();
            drawParamSlider("##DelayMix", PARAM_DELAY_MIX, "Mix %.0f%%", w);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(w);
            if (barSlider("##Width", &wide, 0.0f, 100.0f, "Width %.0f%%")) { ds.pingPong = wide * 0.01f; changed = true; }
            if (changed) mix.setDelaySettings(ds);
        }
        ImGui::EndChild();

        ImGui::SameLine(0.0f, 8.0f * s_);
        if (beginCard("##Sampler", 0.0f, 0.0f))
        {
            cardTitle("Drum sounds");
            const float w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            drawParamSlider("##LayerDepth", PARAM_DYNAMIC_SCALING, "Soft and loud samples %.0f%%", w);
            ImGui::SameLine();
            drawParamSlider("##Ring", PARAM_ACCUMULATION, "Ringing on %.0f%%", w);

            int keymap = static_cast<int>(sfz.activeKeymap);
            ImGui::SetNextItemWidth(130.0f * s_);
            if (combo("##Keymap", &keymap, kKeymapNames, 2))
                setState("kit_keymap", keymap == 1 ? "smdrums" : "gm");
            w_.tip("Which note plays which drum in the loaded kit.");
            ImGui::SameLine();
            if (sfz.sfzLoaded)
                textCol(kColLabel, "%d samples mapped, %d voices", sfz.regionCount, sfz.activeVoices);
            else
                textCol(kColLabel, "Built-in kit");
        }
        ImGui::EndChild();
    }

    bool stripButton(const char* label, float width, bool lit, ImU32 color) const
    {
        const FontScope font(w_.regular(), 16.0f * s_);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(1.0f, 3.0f * s_));
        ImGui::PushStyleColor(ImGuiCol_Button, lit ? color : kColBtn);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, lit ? color : kColBtnHot);
        ImGui::PushStyleColor(ImGuiCol_Text, lit ? kColInk : kColLabel);
        const bool clicked = ImGui::Button(label, ImVec2(width, 0.0f));
        ImGui::PopStyleColor(3);
        ImGui::PopStyleVar();
        return clicked;
    }

    // --- MIDI & Packs ----------------------------------------------------------------------------
    void drawSetupPage(DrummerEngine& eng, const SfzSamplerTelemetry& sfz)
    {
        const float halfW = (ImGui::GetContentRegionAvail().x - 10.0f * s_) * 0.5f;

        if (beginCard("##MidiMap", halfW, 0.0f))
        {
            auto& mm = eng.midiMap();
            cardTitle("MIDI controllers");
            if (ImGui::Button("Standard layout")) mm.resetDefaults();
            ImGui::SameLine();
            if (ImGui::Button("Clear all")) mm.clearAll();
            ImGui::SameLine();
            const int lastCc = mm.lastReceivedCc();
            textCol(kColDim, lastCc >= 0 ? "Last moved: CC %d" : "Nothing received yet", lastCc);

            const auto learning = mm.learningTarget();
            if (ImGui::BeginTable("##Controllers", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY))
            {
                ImGui::TableSetupColumn("Control",    ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Controller", ImGuiTableColumnFlags_WidthFixed, 80.0f * s_);
                ImGui::TableSetupColumn("##Learn",    ImGuiTableColumnFlags_WidthFixed, 130.0f * s_);
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableHeadersRow();
                for (int t = 0; t < kNumMidiTargets; ++t)
                {
                    const auto target = static_cast<MidiControlTarget>(t);
                    const int assigned = mm.ccForTarget(target);
                    const bool isLearning = learning == target;

                    ImGui::PushID(t);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(kMidiTargetNames[t]);
                    ImGui::TableSetColumnIndex(1);
                    if (assigned >= 0) ImGui::Text("CC %d", assigned);
                    else               textCol(kColDim, "none");
                    ImGui::TableSetColumnIndex(2);
                    if (ImGui::SmallButton(isLearning ? "Move it now..." : "Learn"))
                    {
                        if (isLearning) mm.cancelLearn();
                        else            mm.startLearn(target);
                    }
                    if (assigned >= 0 && !isLearning)
                    {
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Remove"))
                            mm.unmapTarget(target);
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        ImGui::EndChild();
        ImGui::SameLine(0.0f, 10.0f * s_);

        if (beginCard("##Packs", 0.0f, 0.0f))
        {
           #if defined(_WIN32)
            static constexpr const char* kPackFolder = "%APPDATA%\\Dusk Audio\\GrooveMind\\Expansions";
           #elif defined(__APPLE__)
            static constexpr const char* kPackFolder = "~/Library/Application Support/Dusk Audio/GrooveMind/Expansions";
           #else
            static constexpr const char* kPackFolder = "~/.local/share/Dusk Audio/GrooveMind/Expansions";
           #endif
            const auto& paks = eng.expansions().loadedPaks();
            cardTitle("Packs");
            if (paks.empty())
            {
                ImGui::PushTextWrapPos(0.0f);
                textCol(kColDim, "Packs add styles, drummers and kits.\nPut .gmpak folders in here and open GrooveMind again:");
                textCol(kColLabel, "%s", kPackFolder);
                ImGui::PopTextWrapPos();
            }
            for (const auto& pk : paks)
            {
                ImGui::Text("%s %s by %s", pk.name.c_str(), pk.version.c_str(), pk.author.c_str());
                textCol(kColDim, "Styles: %d   Drummers: %d   Kits: %d", pk.stylesAdded, pk.drummersAdded, pk.kitsAdded);
            }

            listGap();
            cardTitle("SFZ drum kits");
            if (ImGui::Button("Look for kits again"))
            {
                eng.refreshSfzKits();
                say("Looked for SFZ kits again.");
            }
            ImGui::SameLine();
            if (ImGui::Button("Load a file..."))
                openSfzLoadDialog();

            const auto& kits = eng.expansions().kits();
            if (kits.empty())
                textCol(kColDim, "No kits found. Kits installed in Dusk Studio show up here.");
            ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
            if (ImGui::BeginChild("##KitTable", ImVec2(0.0f, 0.0f)))
            {
                for (size_t i = 0; i < kits.size(); ++i)
                {
                    const auto& k = kits[i];
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(k.name.c_str(), sfz.sfzLoaded && sfz.kitPath == k.sfzPath.u8string()))
                        loadKit(k.sfzPath, k.keymapHint, k.name);
                    w_.tip(("From " + k.source + ", " + (k.keymapHint == KitKeymap::SMDrums ? "SM Drums" : "General MIDI") + " notes").c_str());
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();
    }

    std::array<float, PARAM_COUNT> values_{};
    Widgets                        w_;
    float                          s_    = 1.0f;
    Page                           page_ = Page::Drummer;
    Tab                            tab_  = Tab::Main;
    ImVec2                         listAt_{};

    // The region on screen
    SessionRegionPlan              plan_{};
    std::vector<ComposedBar>       region_;
    ComposedBar                    live_{};
    bool                           improvising_ = false; // what comes next cannot be shown ahead
    std::array<float, PARAM_COUNT> lookedAt_{};
    double                         nextLook_ = 0.0;
    std::vector<std::pair<StepRow, int>> previews_;      // of the open pattern list, with their grids

    Kit3DView                      picture_;
    Kit3DView                      kit3D_;
    int                            percussionChoice_   = 1;
    int                            manualPage_         = 0;
    int                            selectedPartIdx_    = 0;
    DrumPiece                      editorBrushPiece_   = DrumPiece::Snare;
    float                          editorBrushVel_     = 0.85f;
    float                          editorBrushNudgeMs_ = 0.0f;

    BrowserAction                  browserAction_ = BrowserAction::None;
    std::vector<uint8_t>           pendingMidiBytes_;
    std::array<char, 2048>         fallbackSavePath_{};
    bool                           openFallbackSaveModal_ = false;
    std::array<char, 2048>         fallbackSfzPath_{};
    bool                           openFallbackSfzModal_ = false;
    std::string                    message_;
    std::chrono::steady_clock::time_point messageTime_{};
    uint32_t                       failedLoads_        = 0;   // of kits, as far as they were reported
    double                         pressedAt_          = 0.0; // when a trigger was, see press()

    duskdaf::SupportersOverlay     supportersOverlay_;
    bool                           showSupporters_ = false;
};

UI* createUI()
{
    return new GrooveMindUI();
}

END_NAMESPACE_DAF
