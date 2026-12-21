// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// DuskSfzLibrary.hpp — Pure C++17 discovery of Dusk Studio's managed SFZ
// library (sfz-library-locations.json + packs/*/.dusk-pack.json) and standard
// system SFZ roots, using Dusk Studio's Drum/Percussion category classifier.

#pragma once

#include "DrumTypes.hpp"
#include "MiniJson.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace groovemind
{

struct DiscoveredSfzKit
{
    std::string           id;
    std::string           name;
    std::string           source;      // "Dusk Studio Library", "MiniPak", "System SFZ"
    std::filesystem::path sfzPath;
    KitKeymap             keymapHint = KitKeymap::GM;
    bool                  isDrumKit  = true;
};

namespace dusk_sfz
{

inline std::string toLowerAscii(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

inline std::string normalizeWords(const std::string& text)
{
    std::string out = " ";
    unsigned char prev = 0;
    for (char ch : text)
    {
        const auto c = static_cast<unsigned char>(ch);
        if (c >= 'A' && c <= 'Z' && prev >= 'a' && prev <= 'z')
            out += ' ';
        if (std::isalnum(c))
            out += static_cast<char>(std::tolower(c));
        else if (out.back() != ' ')
            out += ' ';
        prev = c;
    }
    if (out.back() != ' ')
        out += ' ';
    return out;
}

// Mirrors Dusk Studio's duskstudio::sfz::instrumentCategory drum classification.
inline bool isDrumOrPercussionName(const std::string& name, const std::string& folder = {})
{
    const std::string w = normalizeWords(name + " " + folder);
    static constexpr const char* kDrumTerms[] = {
        " drum ", " drums ", " drumkit ", " drum kit ", " drum set ",
        " kit ", " kick ", " snare ", " hihat ", " hi hat ",
        " cymbal ", " tom ", " toms ", " percussion ", " perc ",
        " sm drums ", " smdrums ", " salamander drum ", " acoustic kit ",
        " 808 ", " 909 ", " tr808 ", " tr909 ", " cajon ", " taiko ", " conga ", " bongo "
    };
    for (const char* term : kDrumTerms)
    {
        if (w.find(term) != std::string::npos)
            return true;
    }
    return false;
}

inline KitKeymap detectKeymapHint(const std::filesystem::path& sfzPath)
{
    const std::string low = toLowerAscii(sfzPath.u8string());
    if (low.find("sm_drums") != std::string::npos || low.find("smdrums") != std::string::npos)
        return KitKeymap::SMDrums;
    return KitKeymap::GM;
}

inline bool isInternalMappingSubfile(const std::filesystem::path& relPath)
{
    const std::string low = toLowerAscii(relPath.u8string());
    if (low.rfind("mappings/", 0) == 0 || low.rfind("mappings\\", 0) == 0
        || low.find("/mappings/") != std::string::npos || low.find("\\mappings\\") != std::string::npos)
        return true;
    if (low.find("_curves.sfz") != std::string::npos || low.find("curves.sfz") != std::string::npos)
        return true;
    return false;
}

inline std::filesystem::path duskStudioConfigDir()
{
#if defined(_WIN32)
    if (const char* env = std::getenv("DUSKSTUDIO_CONFIG_DIR"); env && *env)
        return std::filesystem::path(env);
    if (const char* appData = std::getenv("APPDATA"); appData && *appData)
        return std::filesystem::path(appData) / "Dusk Studio";
    return {};
#elif defined(__APPLE__)
    if (const char* env = std::getenv("DUSKSTUDIO_CONFIG_DIR"); env && *env)
        return std::filesystem::path(env);
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::filesystem::path(home) / "Library" / "Application Support" / "Dusk Studio";
    return {};
#else
    if (const char* env = std::getenv("DUSKSTUDIO_CONFIG_DIR"); env && *env)
        return std::filesystem::path(env);
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg)
        return std::filesystem::path(xdg) / "Dusk Studio";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::filesystem::path(home) / ".config" / "Dusk Studio";
    return {};
#endif
}

inline std::filesystem::path duskStudioDataDir()
{
#if defined(_WIN32)
    if (const char* env = std::getenv("DUSKSTUDIO_CONFIG_DIR"); env && *env)
        return std::filesystem::path(env);
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local)
        return std::filesystem::path(local) / "Dusk Studio";
    return {};
#elif defined(__APPLE__)
    return duskStudioConfigDir();
#else
    if (const char* env = std::getenv("DUSKSTUDIO_CONFIG_DIR"); env && *env)
        return std::filesystem::path(env);
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
        return std::filesystem::path(xdg) / "Dusk Studio";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::filesystem::path(home) / ".local" / "share" / "Dusk Studio";
    return {};
#endif
}

inline std::vector<std::filesystem::path> discoverDuskStudioLibraryRoots()
{
    std::vector<std::filesystem::path> roots;
    std::set<std::string> seen;
    auto addUnique = [&](const std::filesystem::path& p) {
        if (p.empty()) return;
        std::error_code ec;
        if (!std::filesystem::is_directory(p, ec)) return;
        const auto canon = std::filesystem::weakly_canonical(p, ec);
        const std::string key = (ec ? p : canon).u8string();
        if (seen.insert(key).second)
            roots.push_back(p);
    };

    // 1. Read Dusk Studio's sfz-library-locations.json if present.
    const auto locFile = duskStudioConfigDir() / "sfz-library-locations.json";
    std::error_code ec;
    if (std::filesystem::is_regular_file(locFile, ec))
    {
        JsonValue root;
        if (MiniJsonParser::parseFile(locFile, root) && root.isObject())
        {
            const auto& act = root["active"];
            if (act.isObject() && !act["path"].asString().empty())
                addUnique(std::filesystem::u8path(act["path"].asString()));
            const auto& prev = root["previous"];
            if (prev.isArray())
            {
                for (const auto& item : prev.asArray())
                {
                    if (item.isObject() && !item["path"].asString().empty())
                        addUnique(std::filesystem::u8path(item["path"].asString()));
                }
            }
        }
    }

    // 2. Dusk Studio default internal SFZ library path.
    addUnique(duskStudioDataDir() / "sfz-library");
    addUnique(duskStudioConfigDir() / "sfz-library");

    return roots;
}

inline std::vector<std::filesystem::path> defaultSystemSfzRoots()
{
    std::vector<std::filesystem::path> roots;
#if defined(_WIN32)
    if (const char* home = std::getenv("USERPROFILE"); home && *home)
        roots.push_back(std::filesystem::path(home) / "Documents" / "Soundfonts");
#elif defined(__APPLE__)
    roots.push_back("/Library/Audio/Sounds/Banks");
    if (const char* home = std::getenv("HOME"); home && *home)
    {
        roots.push_back(std::filesystem::path(home) / "Library" / "Audio" / "Sounds" / "Banks");
        roots.push_back(std::filesystem::path(home) / "Music" / "Soundfonts");
    }
#else
    if (const char* home = std::getenv("HOME"); home && *home)
    {
        const std::filesystem::path h(home);
        roots.push_back(h / ".local" / "share" / "sfz");
        roots.push_back(h / ".local" / "share" / "soundfonts");
        roots.push_back(h / "soundfonts");
    }
#endif
    return roots;
}

// Scan Dusk Studio managed packs + standard system SFZ folders for drum kits.
// Non-RT: call on setup or UI refresh thread.
inline std::vector<DiscoveredSfzKit> scanDrumSfzKits(bool drumsOnly = true)
{
    std::vector<DiscoveredSfzKit> kits;
    std::set<std::string> seenPaths;

    auto registerKit = [&](const std::filesystem::path& sfzFile,
                           const std::string& displayName,
                           const std::string& source,
                           const std::string& contextName) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(sfzFile, ec))
            return;
        const auto canon = std::filesystem::weakly_canonical(sfzFile, ec);
        const std::string key = (ec ? sfzFile : canon).u8string();
        if (!seenPaths.insert(key).second)
            return;

        const bool isDrum = isDrumOrPercussionName(displayName, contextName);
        if (drumsOnly && !isDrum)
            return;

        DiscoveredSfzKit kit;
        kit.id         = key;
        kit.name       = displayName;
        kit.source     = source;
        kit.sfzPath    = sfzFile;
        kit.keymapHint = detectKeymapHint(sfzFile);
        kit.isDrumKit  = isDrum;
        kits.push_back(std::move(kit));
    };

    // 1. Scan Dusk Studio managed pack store (packs/*/.dusk-pack.json).
    for (const auto& libRoot : discoverDuskStudioLibraryRoots())
    {
        const auto packsDir = libRoot / "packs";
        std::error_code ec;
        if (!std::filesystem::is_directory(packsDir, ec))
            continue;

        for (std::filesystem::directory_iterator it(packsDir, ec), end; !ec && it != end; it.increment(ec))
        {
            if (!it->is_directory(ec))
                continue;
            const auto packDir = it->path();
            const auto receiptFile = packDir / ".dusk-pack.json";
            if (!std::filesystem::is_regular_file(receiptFile, ec))
                continue;

            JsonValue doc;
            if (!MiniJsonParser::parseFile(receiptFile, doc) || !doc.isObject())
                continue;

            std::string packName;
            const auto& prov = doc["provider"];
            if (prov.isObject())
                packName = prov["name"].asString();

            const auto& instruments = doc["instruments"];
            if (!instruments.isArray())
                continue;

            for (const auto& inst : instruments.asArray())
            {
                if (!inst.isObject())
                    continue;
                const std::string rel = inst["path"].asString();
                if (rel.empty())
                    continue;
                const auto relPath = std::filesystem::u8path(rel);
                if (isInternalMappingSubfile(relPath))
                    continue;
                const auto full = packDir / relPath;
                if (toLowerAscii(full.extension().u8string()) != ".sfz")
                    continue;

                std::string label = full.stem().u8string();
                std::replace(label.begin(), label.end(), '_', ' ');
                registerKit(full, label, "Dusk Studio Library", packName + " " + rel);
            }
        }
    }

    // 2. Scan standard system SFZ directories (capped depth 4, symlink-loop safe).
    constexpr int kMaxDepth = 4;
    std::set<std::string> visitedDirs;
    for (const auto& root : defaultSystemSfzRoots())
    {
        std::error_code ec;
        if (!std::filesystem::is_directory(root, ec))
            continue;
        struct Frame { std::filesystem::path dir; int depth; };
        std::vector<Frame> stack { { root, 0 } };
        while (!stack.empty())
        {
            const Frame cur = stack.back();
            stack.pop_back();
            const auto canon = std::filesystem::weakly_canonical(cur.dir, ec);
            if (!visitedDirs.insert((ec ? cur.dir : canon).u8string()).second)
                continue;
            for (std::filesystem::directory_iterator it(cur.dir, ec), end; !ec && it != end; it.increment(ec))
            {
                std::error_code entryEc;
                if (it->is_directory(entryEc) && !entryEc && cur.depth < kMaxDepth)
                {
                    stack.push_back({ it->path(), cur.depth + 1 });
                    continue;
                }
                if (entryEc) continue;
                const auto p = it->path();
                if (toLowerAscii(p.extension().u8string()) != ".sfz")
                    continue;
                if (isInternalMappingSubfile(p))
                    continue;
                std::string label = p.stem().u8string();
                std::replace(label.begin(), label.end(), '_', ' ');
                registerKit(p, label, "System SFZ", p.parent_path().filename().u8string());
            }
        }
    }

    // Sort kits cleanly: whole-kit SFZ entries first (e.g. "SM Drums kit"), then alphabetical.
    std::sort(kits.begin(), kits.end(), [](const DiscoveredSfzKit& a, const DiscoveredSfzKit& b) {
        const bool aKit = toLowerAscii(a.name).find("kit") != std::string::npos;
        const bool bKit = toLowerAscii(b.name).find("kit") != std::string::npos;
        if (aKit != bKit) return aKit > bKit;
        return toLowerAscii(a.name) < toLowerAscii(b.name);
    });

    return kits;
}

} // namespace dusk_sfz

} // namespace groovemind
