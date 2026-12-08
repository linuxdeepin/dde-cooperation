// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "deskmesh/types.h"

#include <cstdint>

// Keysym <-> macOS virtual keycode translation.
//
// This header and its implementation do not include any Apple headers so the
// ANSI keycode tables can be unit-tested on any host. The values are the
// stable kVK_* constants from <HIToolbox/Events.h>.
namespace deskmesh::mac {

// Carbon EventModifiers values used by RegisterEventHotKey().
inline constexpr uint32_t CarbonCmdKey = 0x0100;
inline constexpr uint32_t CarbonShiftKey = 0x0200;
inline constexpr uint32_t CarbonOptionKey = 0x0800;
inline constexpr uint32_t CarbonControlKey = 0x1000;

enum class Modifier {
    None,
    Shift,
    Control,
    Option,
    Command,
    CapsLock
};

// Map an X11 keysym to a virtual keycode. Returns false when the keysym has
// no physical key on a standard ANSI keyboard; the injector then falls back
// to Unicode injection (or NotSupported for non-character keysyms).
bool keysymToKeycode(uint32_t keysym, uint16_t *keycode);

// Unshifted keysym for a virtual keycode (0 for unknown keycodes).
uint32_t keycodeToKeysym(uint16_t keycode);

// US-layout shifted keysym for an unshifted character keysym.
uint32_t shiftedKeysym(uint32_t keysym);

// Modifier represented by a keysym, if any.
Modifier modifierForKeysym(uint32_t keysym);

// Translate X11 modifier masks to Carbon modifier flags. Returns false when a
// modifier bit has no macOS equivalent.
bool hotkeyModifiers(uint32_t x11Modifiers, uint32_t *carbonModifiers);

// Canonical ModifierFlag for a modifier keysym, or 0 for a non-modifier key.
// Alt_R/ISO_Level3_Shift map to ModifierAltGr and Command/Meta to Super.
uint32_t modifierBitForKeysym(uint32_t keysym);

// Canonical modifier keysym used by IInputState::setModifierState. Returns 0
// for Meta/unknown bits, which macOS cannot synthesize separately.
uint32_t modifierKeysym(uint32_t modifierFlag);

} // namespace deskmesh::mac
