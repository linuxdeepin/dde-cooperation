// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "deskmesh/types.h"

#include <cstdint>

// Keysym <-> Windows virtual-key translation.
//
// This header and its implementation intentionally do not include <windows.h>
// so the tables can be unit-tested on any host. The numeric VK_* values used
// here are stable Win32 constants.
namespace deskmesh::win {

// RegisterHotKey modifier bits (winuser.h).
inline constexpr uint32_t ModAlt = 0x0001;
inline constexpr uint32_t ModControl = 0x0002;
inline constexpr uint32_t ModShift = 0x0004;
inline constexpr uint32_t ModWin = 0x0008;
inline constexpr uint32_t ModNoRepeat = 0x4000;

// Unicode injection marker used by the injector: when keysymToVk() returns
// false and the keysym carries a Unicode code point, SendInput receives a
// KEYEVENTF_UNICODE event instead of a virtual key.
struct VkMapping {
    uint16_t vk = 0;
    bool extended = false;
};

// Map an X11 keysym to a virtual key. Returns false when the keysym has no
// native virtual key (non-ASCII characters, multimedia keys Windows exposes
// only through other mechanisms, ...).
bool keysymToVk(uint32_t keysym, VkMapping *mapping);

// Best-effort unshifted keysym for a virtual key. Returns 0 for VK_PACKET and
// unknown keys. Used by the capture hook as a fallback when the active
// keyboard layout cannot translate the key.
uint32_t vkToKeysym(uint16_t vk, bool extended);

// US-layout shifted keysym for an unshifted character keysym ("a" -> "A",
// "1" -> "!"). Returns 0 when the keysym has no shifted form.
uint32_t shiftedKeysym(uint32_t keysym);

// Translate X11 modifier masks to RegisterHotKey MOD_* flags. Returns false
// when a modifier bit has no Windows equivalent.
bool hotkeyModifiers(uint32_t x11Modifiers, uint32_t *winModifiers);

// Canonical ModifierFlag for a modifier keysym, or 0 for a non-modifier key.
// Meta is reported as Super because Windows has no distinct Meta key.
uint32_t modifierBitForKeysym(uint32_t keysym);

// Canonical modifier keysym used by IInputState::setModifierState. Returns 0
// for Meta/unknown bits, which Windows cannot synthesize separately.
uint32_t modifierKeysym(uint32_t modifierFlag);

} // namespace deskmesh::win
