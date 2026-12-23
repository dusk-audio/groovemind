// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// MidiFileWriter.hpp — Framework-free Format-0 Standard MIDI File (.mid)
// exporter for single bars, LiveLoops, and full SongArranger timelines.
// Non-RT utility called from the UI or tests.

#pragma once

#include "DrumTypes.hpp"
#include "SongArranger.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#if defined(_WIN32)
  #ifndef NOMINMAX
    #define NOMINMAX 1
  #endif
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN 1
  #endif
  #include <fcntl.h>
  #include <io.h>
  #include <windows.h>
  #include <aclapi.h>
  #if defined(_MSC_VER)
    #pragma comment(lib, "advapi32.lib")
  #endif
#else
  #include <fcntl.h>
  #include <unistd.h>
#endif

namespace groovemind
{

class MidiFileWriter
{
public:
    static constexpr uint16_t kPpq = 480;

    static std::vector<uint8_t> buildSmfFromBars(const std::vector<ComposedBar>& bars,
                                                 double bpm,
                                                 KitKeymap keymap = KitKeymap::GM,
                                                 const std::string& trackName = "GrooveMind Drums")
    {
        struct TimedMsg
        {
            uint32_t tick;
            uint8_t  status;
            uint8_t  d1;
            uint8_t  d2;
            uint8_t  order; // 0 = note-off, 1 = note-on
        };

        struct Note
        {
            uint32_t from, to; // ticks
            uint8_t  pitch, velocity;
        };

        std::vector<Note> notes;
        notes.reserve(bars.size() * 32);

        double barStartBeat = 0.0;
        // A crisp 32nd-note gate for hits. Sweeps and swirls last as long as they are played, minus
        // a moment, so that one swirl does not cut off the next.
        auto lengthInTicks = [](const DrumEvent& ev) {
            const double gate = std::max(1.0 / 8.0, static_cast<double>(ev.lengthBeats) - kNoteGapBeats);
            return static_cast<uint32_t>(std::llround(gate * static_cast<double>(kPpq)));
        };

        for (const auto& bar : bars)
        {
            for (int i = 0; i < bar.count; ++i)
            {
                const auto& ev = bar.events[static_cast<size_t>(i)];
                if (ev.muted)
                    continue;

                const double absBeat = std::max(0.0, barStartBeat + ev.playedBeat);
                const uint32_t tickOn = static_cast<uint32_t>(std::llround(absBeat * static_cast<double>(kPpq)));
                const uint8_t note = pieceToMidiNote(ev.piece, keymap);
                const uint8_t vel  = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(ev.velocity * 127.0f)), 1, 127));

                notes.push_back({ tickOn, tickOn + lengthInTicks(ev), note, vel });
            }
            barStartBeat += bar.barLengthBeats;
        }

        std::stable_sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) { return a.from < b.from; });
        // A note ends when the same drum sounds again: its note-off names only the pitch, and would cut
        // off the other one. Two on the same tick end where the next one after them begins.
        constexpr uint32_t kNever = 0xFFFFFFFFu;
        std::array<uint32_t, 128> next{}, after{};
        next.fill(kNever);
        after.fill(kNever);
        for (auto note = notes.rbegin(); note != notes.rend(); ++note)
        {
            uint32_t& begins = next[note->pitch];
            uint32_t& behind = after[note->pitch];
            if (note->from != begins)
            {
                behind = begins;
                begins = note->from;
            }
            note->to = std::min(note->to, behind);
        }

        std::vector<TimedMsg> msgs;
        msgs.reserve(notes.size() * 2);
        for (const auto& note : notes)
        {
            // Channel 10 (0-based channel 9)
            msgs.push_back({ note.from, 0x99u, note.pitch, note.velocity, 1u });
            msgs.push_back({ note.to,   0x89u, note.pitch, 0u, 0u });
        }
        std::stable_sort(msgs.begin(), msgs.end(), [](const TimedMsg& a, const TimedMsg& b) {
            if (a.tick != b.tick) return a.tick < b.tick;
            return a.order < b.order;
        });

        std::vector<uint8_t> track;
        track.reserve(msgs.size() * 6 + 64);

        auto writeVarLen = [&](uint32_t v) {
            uint8_t buf[5];
            int idx = 0;
            buf[idx++] = static_cast<uint8_t>(v & 0x7Fu);
            while ((v >>= 7) != 0)
                buf[idx++] = static_cast<uint8_t>((v & 0x7Fu) | 0x80u);
            while (idx > 0)
                track.push_back(buf[--idx]);
        };

        // Track name meta event
        writeVarLen(0);
        track.push_back(0xFF);
        track.push_back(0x03);
        writeVarLen(static_cast<uint32_t>(trackName.size()));
        track.insert(track.end(), trackName.begin(), trackName.end());

        // Tempo meta event (microseconds per quarter note)
        const double clampedBpm = std::clamp(bpm, 30.0, 300.0);
        const uint32_t usPerQuarter = static_cast<uint32_t>(std::llround(60000000.0 / clampedBpm));
        writeVarLen(0);
        track.push_back(0xFF);
        track.push_back(0x51);
        track.push_back(0x03);
        track.push_back(static_cast<uint8_t>((usPerQuarter >> 16) & 0xFF));
        track.push_back(static_cast<uint8_t>((usPerQuarter >> 8) & 0xFF));
        track.push_back(static_cast<uint8_t>(usPerQuarter & 0xFF));

        // Time signature 4/4 meta event
        writeVarLen(0);
        track.push_back(0xFF);
        track.push_back(0x58);
        track.push_back(0x04);
        track.push_back(0x04);
        track.push_back(0x02);
        track.push_back(0x18);
        track.push_back(0x08);

        uint32_t lastTick = 0;
        for (const auto& m : msgs)
        {
            const uint32_t delta = (m.tick >= lastTick) ? (m.tick - lastTick) : 0u;
            lastTick = std::max(lastTick, m.tick);
            writeVarLen(delta);
            track.push_back(m.status);
            track.push_back(m.d1);
            track.push_back(m.d2);
        }

        // End of track at full exported bar timeline end (preserving trailing empty
        // bars and resting beats without placing EOT before any pending note-off).
        const uint32_t timelineEndTick = static_cast<uint32_t>(
            std::llround(std::max(0.0, barStartBeat) * static_cast<double>(kPpq)));
        const uint32_t eotDelta = (timelineEndTick > lastTick) ? (timelineEndTick - lastTick) : 0u;
        writeVarLen(eotDelta);
        track.push_back(0xFF);
        track.push_back(0x2F);
        track.push_back(0x00);

        std::vector<uint8_t> smf;
        smf.reserve(14 + 8 + track.size());

        auto writeU16 = [&](uint16_t v) {
            smf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
            smf.push_back(static_cast<uint8_t>(v & 0xFF));
        };
        auto writeU32 = [&](uint32_t v) {
            smf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
            smf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
            smf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
            smf.push_back(static_cast<uint8_t>(v & 0xFF));
        };

        // MThd header
        smf.insert(smf.end(), { 'M', 'T', 'h', 'd' });
        writeU32(6);
        writeU16(0);    // Format 0
        writeU16(1);    // 1 track
        writeU16(kPpq);

        // MTrk chunk
        smf.insert(smf.end(), { 'M', 'T', 'r', 'k' });
        writeU32(static_cast<uint32_t>(track.size()));
        smf.insert(smf.end(), track.begin(), track.end());

        return smf;
    }

    static std::vector<uint8_t> exportArrangement(const SongArranger& arranger,
                                                  const GrooveComposer& composer,
                                                  const StyleLibrary& styles,
                                                  const DrummerLibrary& drummers,
                                                  const FeelEngine& feelEngine,
                                                  const CompositionContext& baseCtx,
                                                  KitKeymap keymap = KitKeymap::GM)
    {
        return exportBars(&arranger, 0, arranger.totalBars(), composer, styles, drummers,
                          feelEngine, baseCtx, nullptr, keymap, "GrooveMind Arrangement");
    }

    // Compose `numBars` bars from `firstBar` on, each one from where the hands and feet of the bar
    // before it ended up. `arranger` and `userEdits` may be null.
    static std::vector<ComposedBar> composeBars(const SongArranger* arranger,
                                                int firstBar,
                                                int numBars,
                                                const GrooveComposer& composer,
                                                const StyleLibrary& styles,
                                                const DrummerLibrary& drummers,
                                                const FeelEngine& feelEngine,
                                                const CompositionContext& baseCtx,
                                                const UserBarEditSet* userEdits)
    {
        const int total = std::max(1, numBars);
        std::vector<ComposedBar> bars;
        bars.reserve(static_cast<size_t>(total));

        LimbBoundaryState prevBoundary{};
        bool hasPrevBoundary = false;

        for (int b = 0; b < total; ++b)
        {
            CompositionContext ctx = baseCtx;
            ctx.barIndex = firstBar + b;
            if (arranger != nullptr)
                applyArrangerDecision(ctx, arranger->evaluateBar(ctx.barIndex));
            else
                applyFreePlay(ctx);
            resolveSessionBar(ctx, baseCtx, arranger, styles, drummers);

            ComposedBar bar;
            composer.composeBar(ctx, styles, drummers, feelEngine, userEdits, bar,
                                hasPrevBoundary ? &prevBoundary : nullptr);
            prevBoundary    = LimbSimulator::extractTerminalState(bar, drummers.get(ctx.drummerIndex), ctx.bpm, true);
            hasPrevBoundary = true;
            bars.push_back(bar);
        }
        return bars;
    }

    // composeBars(), written out as a MIDI file.
    static std::vector<uint8_t> exportBars(const SongArranger* arranger,
                                           int firstBar,
                                           int numBars,
                                           const GrooveComposer& composer,
                                           const StyleLibrary& styles,
                                           const DrummerLibrary& drummers,
                                           const FeelEngine& feelEngine,
                                           const CompositionContext& baseCtx,
                                           const UserBarEditSet* userEdits,
                                           KitKeymap keymap,
                                           const char* trackName)
    {
        return buildSmfFromBars(composeBars(arranger, firstBar, numBars, composer, styles, drummers,
                                            feelEngine, baseCtx, userEdits),
                                baseCtx.bpm, keymap, trackName);
    }

    static bool writeBytesToFile(const std::filesystem::path& path, const std::vector<uint8_t>& bytes)
    {
        if (path.empty() || bytes.empty())
            return false;

        std::error_code ec;
        // Never replace directories or other non-regular destinations.
        if (std::filesystem::is_directory(path, ec))
            return false;

        // Stage into a uniquely named sibling file created with EXCLUSIVE access,
        // then replace the destination only after the full write + flush + close
        // succeed. A failed save never truncates an existing export, and no other
        // export (or pre-existing sibling) can share or truncate our staging file.
        static std::atomic<uint64_t> tmpSequence{ 0 };
        const uint64_t pid = static_cast<uint64_t>(
        #if defined(_WIN32)
            ::GetCurrentProcessId()
        #else
            ::getpid()
        #endif
        );

        std::filesystem::path tmpPath;
        std::FILE* f = nullptr;
        for (int attempt = 0; attempt < 8 && f == nullptr; ++attempt)
        {
            const uint64_t seq = tmpSequence.fetch_add(1, std::memory_order_relaxed);
            tmpPath = path;
            tmpPath += ".tmp." + std::to_string(pid) + "." + std::to_string(seq);

        #if defined(_WIN32)
            const HANDLE h = ::CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                           CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                const int fd = ::_open_osfhandle(reinterpret_cast<intptr_t>(h), _O_WRONLY | _O_BINARY);
                if (fd >= 0)
                {
                    f = ::_fdopen(fd, "wb");
                    if (f == nullptr)
                    {
                        ::_close(fd);
                        std::error_code rmEc;
                        std::filesystem::remove(tmpPath, rmEc);
                    }
                }
                else
                {
                    ::CloseHandle(h);
                    std::error_code rmEc;
                    std::filesystem::remove(tmpPath, rmEc);
                }
            }
        #else
            const int fd = ::open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
            if (fd >= 0)
            {
                f = ::fdopen(fd, "wb");
                if (f == nullptr)
                {
                    ::close(fd);
                    std::error_code rmEc;
                    std::filesystem::remove(tmpPath, rmEc);
                }
            }
        #endif
        }
        if (f == nullptr)
            return false;

    #if defined(_WIN32)
        // A rename carries the staging file's directory-inherited permissions, so
        // when replacing an existing export copy its DACL onto the staging file
        // (a stricter destination DACL must not be broadened). Do it while the file
        // is still empty and held open exclusively: once the bytes are written and
        // the handle is closed, anyone the directory lets in could read them until
        // the stricter DACL arrives. Use the SetNamedSecurityInfo API so the
        // destination's protected/unprotected inheritance state carries over (an
        // unprotected DACL must keep following later parent ACL propagation). New
        // exports keep directory inheritance. Fail without replacing if the DACL
        // cannot be preserved.
        if (std::filesystem::exists(path, ec))
        {
            PACL oldDacl = nullptr;
            PSECURITY_DESCRIPTOR oldSd = nullptr;
            const DWORD getErr = ::GetNamedSecurityInfoW(
                path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                nullptr, nullptr, &oldDacl, nullptr, &oldSd);
            if (getErr != ERROR_SUCCESS || oldSd == nullptr)
            {
                if (oldSd != nullptr)
                    ::LocalFree(oldSd);
                std::fclose(f);
                std::error_code rmEc;
                std::filesystem::remove(tmpPath, rmEc);
                return false;
            }

            SECURITY_DESCRIPTOR_CONTROL sdControl = 0;
            DWORD sdRevision = 0;
            ::GetSecurityDescriptorControl(oldSd, &sdControl, &sdRevision);
            const SECURITY_INFORMATION setInfo = DACL_SECURITY_INFORMATION
                | ((sdControl & SE_DACL_PROTECTED) ? PROTECTED_DACL_SECURITY_INFORMATION
                                                   : UNPROTECTED_DACL_SECURITY_INFORMATION);
            const DWORD setErr = ::SetNamedSecurityInfoW(
                const_cast<LPWSTR>(tmpPath.c_str()), SE_FILE_OBJECT, setInfo,
                nullptr, nullptr, oldDacl, nullptr);
            ::LocalFree(oldSd);
            if (setErr != ERROR_SUCCESS)
            {
                std::fclose(f);
                std::error_code rmEc;
                std::filesystem::remove(tmpPath, rmEc);
                return false;
            }
        }
    #endif

        const bool wrote   = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
        const bool flushed = std::fflush(f) == 0;
        const bool closed  = std::fclose(f) == 0;
        if (!wrote || !flushed || !closed)
        {
            std::error_code rmEc;
            std::filesystem::remove(tmpPath, rmEc);
            return false;
        }

    #if defined(_WIN32)
        // MoveFileExW with MOVEFILE_REPLACE_EXISTING maps to an NTFS rename that
        // replaces the destination atomically and leaves it intact on failure.
        if (!::MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            std::error_code rmEc;
            std::filesystem::remove(tmpPath, rmEc);
            return false;
        }
    #else
        std::filesystem::rename(tmpPath, path, ec);
        if (ec)
        {
            // POSIX rename atomically replaces an existing file and leaves the
            // destination untouched on failure; remove only our own staging file.
            std::error_code rmEc;
            std::filesystem::remove(tmpPath, rmEc);
            return false;
        }
    #endif
        return true;
    }
};

} // namespace groovemind
