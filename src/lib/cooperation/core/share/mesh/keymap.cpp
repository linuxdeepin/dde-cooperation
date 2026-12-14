// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "keymap.h"

#include <cstddef>

namespace coop {
namespace share {
namespace mesh {

namespace {

struct KeyPair {
    uint32_t keyId;
    uint32_t keysym;
};

// Dead keys use the Unicode combining character as KeyID (legacy protocol quirk).
constexpr KeyPair kDeadKeys[] = {
    {0x0300, 0xFE50}, // grave
    {0x0301, 0xFE51}, // acute
    {0x0302, 0xFE52}, // circumflex
    {0x0303, 0xFE53}, // tilde
    {0x0304, 0xFE54}, // macron
    {0x0306, 0xFE55}, // breve
    {0x0307, 0xFE56}, // abovedot
    {0x0308, 0xFE57}, // diaeresis
    {0x030A, 0xFE58}, // abovering
    {0x030B, 0xFE59}, // doubleacute
    {0x030C, 0xFE5A}, // caron
    {0x0327, 0xFE5B}, // cedilla
    {0x0328, 0xFE5C}, // ogonek
};

// Keys whose KeyID is not keysym-0x1000 (0xee00/0xef00 special ranges).
constexpr KeyPair kSpecialKeys[] = {
    {0xEE20, 0xFE20}, // ISO_Left_Tab
    {0xEE08, 0xFE08}, // ISO_Next_Group
    {0xEE0A, 0xFE0A}, // ISO_Prev_Group
    {0xEF7E, 0xFE03}, // ISO_Level3_Shift (AltGr)
};

// "Internet"/media keys: KeyID 0xe0xx <-> keysym 0x1008ffxx.
constexpr KeyPair kMediaKeys[] = {
    {0xE001, 0x1008FF2C}, // Eject
    {0xE0A6, 0x1008FF26}, // WWWBack
    {0xE0A7, 0x1008FF27}, // WWWForward
    {0xE0A8, 0x1008FF29}, // WWWRefresh
    {0xE0A9, 0x1008FF28}, // WWWStop
    {0xE0AA, 0x1008FF1B}, // WWWSearch
    {0xE0AB, 0x1008FF30}, // WWWFavorites
    {0xE0AC, 0x1008FF18}, // WWWHome
    {0xE0AD, 0x1008FF12}, // AudioMute
    {0xE0AE, 0x1008FF11}, // AudioDown
    {0xE0AF, 0x1008FF13}, // AudioUp
    {0xE0B0, 0x1008FF17}, // AudioNext
    {0xE0B1, 0x1008FF16}, // AudioPrev
    {0xE0B2, 0x1008FF15}, // AudioStop
    {0xE0B3, 0x1008FF14}, // AudioPlay
    {0xE0B4, 0x1008FF19}, // AppMail
    {0xE0B5, 0x1008FF32}, // AppMedia
    {0xE0B6, 0x1008FF40}, // AppUser1
    {0xE0B7, 0x1008FF41}, // AppUser2
    {0xE0B8, 0x1008FF03}, // BrightnessDown
    {0xE0B9, 0x1008FF02}, // BrightnessUp
    {0xE0BA, 0x1008FF06}, // KbdBrightnessDown
    {0xE0BB, 0x1008FF05}, // KbdBrightnessUp
    {0xE0C0, 0x1008FF4A}, // MissionControl
    {0xE0C1, 0x1008FF4B}, // Launchpad
};

template <std::size_t N>
uint32_t lookupKeysym(const KeyPair (&table)[N], uint32_t keyId)
{
    for (const KeyPair &pair : table) {
        if (pair.keyId == keyId)
            return pair.keysym;
    }
    return 0;
}

template <std::size_t N>
uint32_t lookupKeyId(const KeyPair (&table)[N], uint32_t keysym)
{
    for (const KeyPair &pair : table) {
        if (pair.keysym == keysym)
            return pair.keyId;
    }
    return 0;
}

} // namespace

uint32_t keysymToKeyId(uint32_t keysym)
{
    if (keysym == 0)
        return 0;

    if (uint32_t keyId = lookupKeyId(kDeadKeys, keysym))
        return keyId;
    if (uint32_t keyId = lookupKeyId(kSpecialKeys, keysym))
        return keyId;
    if (uint32_t keyId = lookupKeyId(kMediaKeys, keysym))
        return keyId;

    if (keysym >= 0xFF00 && keysym <= 0xFFFF)
        return keysym - 0xFF00 + 0xEF00;

    if (keysym <= 0xFF)
        return keysym;

    if ((keysym & 0xFF000000u) == 0x01000000u)
        return keysym & 0x00FFFFFFu;

    return 0;
}

uint32_t keyIdToKeysym(uint32_t keyId)
{
    if (keyId == 0)
        return 0;

    if (uint32_t keysym = lookupKeysym(kDeadKeys, keyId))
        return keysym;
    if (uint32_t keysym = lookupKeysym(kSpecialKeys, keyId))
        return keysym;
    if (uint32_t keysym = lookupKeysym(kMediaKeys, keyId))
        return keysym;

    if (keyId >= 0xEF00 && keyId <= 0xEFFF)
        return keyId - 0xEF00 + 0xFF00;

    if (keyId <= 0xFF)
        return keyId;

    if (keyId <= 0x10FFFF)
        return 0x01000000u | keyId;

    return 0;
}

} // namespace mesh
} // namespace share
} // namespace coop
