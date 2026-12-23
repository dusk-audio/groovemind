// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "ExpansionManager.hpp"
#include "MiniJson.hpp"

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>

namespace groovemind
{

namespace
{
// Whether `file` is in `dir`, wherever dots and links in its path lead.
bool liesIn(const std::filesystem::path& dir, const std::filesystem::path& file)
{
    std::error_code noDir, noFile;
    const auto from = std::filesystem::canonical(dir, noDir);
    const auto at   = std::filesystem::canonical(file, noFile);
    return !noDir && !noFile && std::mismatch(from.begin(), from.end(), at.begin(), at.end()).first == from.end();
}
} // namespace

int ExpansionManager::scanDirectory(const std::filesystem::path& expansionsDir,
                                    StyleLibrary& styles,
                                    DrummerLibrary& drummers)
{
    std::error_code ec;
    int loadedCount = 0;
    if (std::filesystem::is_directory(expansionsDir, ec))
    {
        for (std::filesystem::directory_iterator it(expansionsDir, ec), end; !ec && it != end; it.increment(ec))
        {
            if (!it->is_directory(ec))
                continue;
            const auto dir = it->path();
            if (std::filesystem::is_regular_file(dir / "manifest.json", ec))
            {
                if (loadMiniPak(dir, styles, drummers))
                    ++loadedCount;
            }
        }
    }

    // Always refresh installed SFZ kits (including Dusk Studio's managed library),
    // even when the MiniPak expansion directory does not exist yet on first run.
    refreshSfzKits(true);
    return loadedCount;
}

bool ExpansionManager::loadMiniPak(const std::filesystem::path& pakDir,
                                   StyleLibrary& styles,
                                   DrummerLibrary& drummers,
                                   std::string* errorOut)
{
    const auto manifestPath = pakDir / "manifest.json";
    JsonValue doc;
    if (!MiniJsonParser::parseFile(manifestPath, doc) || !doc.isObject())
    {
        if (errorOut) *errorOut = "Invalid or missing MiniPak manifest.json";
        return false;
    }

    MiniPakInfo info;
    info.id          = doc["id"].asString(pakDir.stem().u8string());
    info.name        = doc["name"].asString(info.id);
    info.version     = doc["version"].asString("1.0.0");
    info.author      = doc["author"].asString("Community");
    info.description = doc["description"].asString("");
    info.rootDir     = pakDir;

    // Avoid duplicate registration of the same MiniPak id.
    for (const auto& existing : paks_)
    {
        if (existing.id == info.id)
            return true;
    }

    // 1. Style models
    if (const auto& arr = doc["styles"]; arr.isArray())
    {
        for (const auto& item : arr.asArray())
        {
            const std::string rel = item.asString();
            if (rel.empty()) continue;
            if (styles.loadExpansionJson(pakDir / std::filesystem::u8path(rel)))
                ++info.stylesAdded;
        }
    }

    // Recorded fills for styles of this pack or built-in ones
    if (const auto& arr = doc["fills"]; arr.isArray())
    {
        for (const auto& item : arr.asArray())
        {
            RecordedFillPool pool;
            if (!item["styles"].isArray() || !pool.load(fillPoolPath(pakDir, item["pool"].asString())))
                continue;
            bool wanted = false;
            for (const auto& style : item["styles"].asArray())
                wanted |= styles.addFills(style.asString(), pool);
            if (wanted)
                info.fillsAdded += static_cast<int>(pool.fills.size());
        }
    }

    // 2. Drummer models
    if (const auto& arr = doc["drummers"]; arr.isArray())
    {
        for (const auto& item : arr.asArray())
        {
            const std::string rel = item.asString();
            if (rel.empty()) continue;
            if (drummers.loadExpansionJson(pakDir / std::filesystem::u8path(rel)))
                ++info.drummersAdded;
        }
    }

    // 3. SFZ drum kits
    if (const auto& arr = doc["kits"]; arr.isArray())
    {
        for (const auto& item : arr.asArray())
        {
            std::string rel;
            std::string kitName;
            KitKeymap keymap = KitKeymap::Count; // unresolved -> infer below

            if (item.isString())
            {
                rel = item.asString();
            }
            else if (item.isObject())
            {
                rel = item["sfz"].asString();
                kitName = item["name"].asString();
                const std::string km = dusk_sfz::toLowerAscii(item["keymap"].asString());
                if (km == "smdrums")
                    keymap = KitKeymap::SMDrums;
                else if (km == "gm")
                    keymap = KitKeymap::GM;
            }
            if (rel.empty()) continue;

            const auto sfzPath = pakDir / std::filesystem::u8path(rel);
            std::error_code ec;
            if (!std::filesystem::is_regular_file(sfzPath, ec))
                continue;

            // GrooveMind's own kits are chosen by parameter, not from the list of SFZ kits. They load
            // without anybody asking for that file, so it has to be one of the pack's.
            if (info.id == kStockKitPackId)
            {
                if (!liesIn(pakDir, sfzPath))
                    continue;
                stockKits_.resize(kNumKits);
                for (int k = 1; k < kNumKits; ++k)
                {
                    if (sfzPath.filename() == kStockKits[static_cast<size_t>(k)].file)
                    {
                        stockKits_[static_cast<size_t>(k)] = sfzPath;
                        ++info.kitsAdded;
                    }
                }
                continue;
            }

            // String-form entries (and object entries without an explicit keymap)
            // use the same path-based hint as automatic discovery, while explicit
            // manifest keymap overrides are preserved.
            if (keymap == KitKeymap::Count)
                keymap = dusk_sfz::detectKeymapHint(sfzPath);

            DiscoveredSfzKit kit;
            kit.id         = info.id + ":" + rel;
            kit.name       = kitName.empty() ? sfzPath.stem().u8string() : kitName;
            kit.source     = "MiniPak: " + info.name;
            kit.sfzPath    = sfzPath;
            kit.keymapHint = keymap;
            kit.isDrumKit  = true;
            pakKits_.push_back(std::move(kit));
            ++info.kitsAdded;
        }
    }

    paks_.push_back(std::move(info));
    refreshSfzKits(true);
    return true;
}

void ExpansionManager::refreshSfzKits(bool drumsOnly)
{
    kits_.clear();
    std::set<std::string> seen;

    auto appendUnique = [&](const DiscoveredSfzKit& k) {
        std::error_code ec;
        const auto canon = std::filesystem::weakly_canonical(k.sfzPath, ec);
        const std::string key = (ec ? k.sfzPath : canon).u8string();
        if (seen.insert(key).second)
            kits_.push_back(k);
    };

    for (const auto& k : pakKits_)
        appendUnique(k);

    for (const auto& k : dusk_sfz::scanDrumSfzKits(drumsOnly))
        appendUnique(k);
}

} // namespace groovemind
