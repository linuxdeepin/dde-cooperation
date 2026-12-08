// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace coop {
namespace share {
namespace mesh {

// Legacy modifier mask bits (identical to deskmesh::ModifierFlag for the
// low six bits; the lock bits are protocol-specific).
inline constexpr uint16_t kModifierShift = 0x0001;
inline constexpr uint16_t kModifierControl = 0x0002;
inline constexpr uint16_t kModifierAlt = 0x0004;
inline constexpr uint16_t kModifierMeta = 0x0008;
inline constexpr uint16_t kModifierSuper = 0x0010;
inline constexpr uint16_t kModifierAltGr = 0x0020;
inline constexpr uint16_t kModifierCapsLock = 0x1000;
inline constexpr uint16_t kModifierNumLock = 0x2000;
inline constexpr uint16_t kModifierScrollLock = 0x4000;

// Convert between the protocol's 32-bit KeyID and the X11 keysym used by deskmesh.
// Unknown values map to 0 (the protocol's "no key").
//
// KeyID encoding (legacy key_types.h):
//   * Latin-1 characters: KeyID == keysym (0x00-0xff)
//   * most control/misc keys: keysym 0xff00-0xffff -> KeyID keysym-0x1000
//   * Unicode characters: KeyID == code point, keysym 0x01000000|code point
//   * dead keys, group switches, media keys: explicit tables below
uint32_t keyIdToKeysym(uint32_t keyId);
uint32_t keysymToKeyId(uint32_t keysym);

} // namespace mesh
} // namespace share
} // namespace coop
