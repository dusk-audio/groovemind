// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// GrooveMindAccess.hpp — Weak-symbol same-process DSP bridge between
// GrooveMindPlugin and GrooveMindUI (safe nullptr fallback when split), and the
// kit requests and state values both of them speak.

#pragma once

#include "DrummerEngine.hpp"
#include "DuskAccessBridge.hpp"

#include <optional>
#include <string>

DUSK_ACCESS_DECL(groovemind::DrummerEngine*, grooveMindGetEngine);

namespace groovemind
{

// Sent by the UI to switch to an SFZ kit, as "<keymap>:<path>". Not a stored state. One
// message names both, so that the keymap comes into force with its kit or not at all.
inline constexpr const char* kLoadSfzKitRequest = "load_sfz_kit";

// Keymap overrides as written in the "kit_keymap" state (Count = auto-detect).
inline const char* keymapOverrideToState(KitKeymap km) noexcept
{
    return km == KitKeymap::SMDrums ? "smdrums" : km == KitKeymap::GM ? "gm" : "auto";
}

inline std::optional<KitKeymap> keymapOverrideFromState(const std::string& value) noexcept
{
    for (const KitKeymap km : { KitKeymap::GM, KitKeymap::SMDrums, KitKeymap::Count })
        if (value == keymapOverrideToState(km))
            return km;
    return std::nullopt;
}

} // namespace groovemind
