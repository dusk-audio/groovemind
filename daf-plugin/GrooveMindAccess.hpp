// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// GrooveMindAccess.hpp — Weak-symbol same-process DSP bridge between
// GrooveMindPlugin and GrooveMindUI (safe nullptr fallback when split).

#pragma once

#include "DrummerEngine.hpp"
#include "DuskAccessBridge.hpp"

DUSK_ACCESS_DECL(groovemind::DrummerEngine*, grooveMindGetEngine);
