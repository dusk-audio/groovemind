// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// ExpansionManager.hpp — Expansion & MiniPak (.gmpak) loader adding custom
// StyleModels, DrummerModels, and SFZ Drum Kits, unified with Dusk Studio's
// managed SFZ library.

#pragma once

#include "DrummerModel.hpp"
#include "DuskSfzLibrary.hpp"
#include "StyleModel.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace groovemind
{

struct MiniPakInfo
{
    std::string           id;
    std::string           name;
    std::string           version;
    std::string           author;
    std::string           description;
    std::filesystem::path rootDir;
    int                   stylesAdded   = 0;
    int                   drummersAdded = 0;
    int                   kitsAdded     = 0;
};

class ExpansionManager
{
public:
    ExpansionManager() = default;

    // Scan one directory for *.gmpak MiniPak folders and load their styles,
    // drummers, and SFZ kits into the libraries (non-RT).
    int scanDirectory(const std::filesystem::path& expansionsDir,
                      StyleLibrary& styles,
                      DrummerLibrary& drummers);

    // Load a single .gmpak directory containing manifest.json (non-RT).
    bool loadMiniPak(const std::filesystem::path& pakDir,
                     StyleLibrary& styles,
                     DrummerLibrary& drummers,
                     std::string* errorOut = nullptr);

    // Also index drum SFZ kits from Dusk Studio's managed SFZ library and system SFZ roots.
    void refreshSfzKits(bool drumsOnly = true);

    const std::vector<MiniPakInfo>&      loadedPaks() const noexcept { return paks_; }
    const std::vector<DiscoveredSfzKit>& kits() const noexcept       { return kits_; }

private:
    std::vector<MiniPakInfo>      paks_;
    std::vector<DiscoveredSfzKit> pakKits_;
    std::vector<DiscoveredSfzKit> kits_;
};

} // namespace groovemind
