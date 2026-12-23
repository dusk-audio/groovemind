// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
#pragma once

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace groovemind
{

// Whether `file` exists and is in `dir`, wherever dots and links in its path lead. What a pack brings
// along by itself may only come from that pack. Non-RT.
inline bool liesIn(const std::filesystem::path& dir, const std::filesystem::path& file)
{
    std::error_code noDir, noFile;
    const auto from = std::filesystem::canonical(dir, noDir);
    const auto at   = std::filesystem::canonical(file, noFile);
    return !noDir && !noFile && std::mismatch(from.begin(), from.end(), at.begin(), at.end()).first == from.end();
}

} // namespace groovemind
