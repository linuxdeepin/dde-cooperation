// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "lib/cooperation/core/share/mesh/keymap.h"

using namespace coop::share::mesh;

TEST(KeyMapTest, Latin1CharactersRoundTrip)
{
    EXPECT_EQ(keysymToKeyId('a'), 0x61u);
    EXPECT_EQ(keyIdToKeysym(0x61), 0x61u);
    EXPECT_EQ(keysymToKeyId(0xE9), 0xE9u); // e acute
    EXPECT_EQ(keyIdToKeysym(0xE9), 0xE9u);
}

TEST(KeyMapTest, MiscControlKeysUseKeysymMinus0x1000)
{
    EXPECT_EQ(keysymToKeyId(0xFF08), 0xEF08u); // BackSpace
    EXPECT_EQ(keyIdToKeysym(0xEF08), 0xFF08u);
    EXPECT_EQ(keysymToKeyId(0xFFFF), 0xEFFFu); // Delete
    EXPECT_EQ(keyIdToKeysym(0xEFFF), 0xFFFFu);
    EXPECT_EQ(keysymToKeyId(0xFF51), 0xEF51u); // Left
    EXPECT_EQ(keyIdToKeysym(0xEF51), 0xFF51u);
    EXPECT_EQ(keysymToKeyId(0xFFBE), 0xEFBEu); // F1
    EXPECT_EQ(keyIdToKeysym(0xEFBE), 0xFFBEu);
    EXPECT_EQ(keysymToKeyId(0xFFB0), 0xEFB0u); // KP_0
    EXPECT_EQ(keyIdToKeysym(0xEFB0), 0xFFB0u);
}

TEST(KeyMapTest, ModifierKeysMapToX11Keysyms)
{
    EXPECT_EQ(keyIdToKeysym(0xEFE1), 0xFFE1u); // Shift_L
    EXPECT_EQ(keysymToKeyId(0xFFE1), 0xEFE1u);
    EXPECT_EQ(keyIdToKeysym(0xEFE3), 0xFFE3u); // Control_L
    EXPECT_EQ(keyIdToKeysym(0xEFE9), 0xFFE9u); // Alt_L
    EXPECT_EQ(keyIdToKeysym(0xEFEB), 0xFFEBu); // Super_L
    EXPECT_EQ(keyIdToKeysym(0xEFE5), 0xFFE5u); // Caps_Lock
    EXPECT_EQ(keyIdToKeysym(0xEF7F), 0xFF7Fu); // Num_Lock
}

TEST(KeyMapTest, UnicodeKeysymsUseExtendedEncoding)
{
    EXPECT_EQ(keysymToKeyId(0x01004E2Du), 0x4E2Du); // CJK middle
    EXPECT_EQ(keyIdToKeysym(0x4E2D), 0x01004E2Du);
    EXPECT_EQ(keysymToKeyId(0x0101F600u), 0x1F600u); // emoji
    EXPECT_EQ(keyIdToKeysym(0x1F600), 0x0101F600u);
}

TEST(KeyMapTest, SpecialGroupAndDeadKeys)
{
    EXPECT_EQ(keysymToKeyId(0xFE20), 0xEE20u); // ISO_Left_Tab
    EXPECT_EQ(keyIdToKeysym(0xEE20), 0xFE20u);
    EXPECT_EQ(keysymToKeyId(0xFE08), 0xEE08u); // Next group
    EXPECT_EQ(keyIdToKeysym(0xEE08), 0xFE08u);
    EXPECT_EQ(keysymToKeyId(0xFE0A), 0xEE0Au); // Prev group
    EXPECT_EQ(keyIdToKeysym(0xEE0A), 0xFE0Au);
    EXPECT_EQ(keysymToKeyId(0xFE03), 0xEF7Eu); // AltGr
    EXPECT_EQ(keyIdToKeysym(0xEF7E), 0xFE03u);

    EXPECT_EQ(keysymToKeyId(0xFE50), 0x0300u); // dead grave
    EXPECT_EQ(keyIdToKeysym(0x0300), 0xFE50u);
    EXPECT_EQ(keysymToKeyId(0xFE5C), 0x0328u); // dead ogonek
    EXPECT_EQ(keyIdToKeysym(0x0328), 0xFE5Cu);
}

TEST(KeyMapTest, MediaKeysRoundTrip)
{
    EXPECT_EQ(keysymToKeyId(0x1008FF12), 0xE0ADu); // AudioMute
    EXPECT_EQ(keyIdToKeysym(0xE0AD), 0x1008FF12u);
    EXPECT_EQ(keysymToKeyId(0x1008FF14), 0xE0B3u); // AudioPlay
    EXPECT_EQ(keyIdToKeysym(0xE0B3), 0x1008FF14u);
    EXPECT_EQ(keysymToKeyId(0x1008FF02), 0xE0B9u); // BrightnessUp
    EXPECT_EQ(keyIdToKeysym(0xE0B9), 0x1008FF02u);
    EXPECT_EQ(keysymToKeyId(0x1008FF03), 0xE0B8u); // BrightnessDown
}

TEST(KeyMapTest, UnknownValuesMapToNoKey)
{
    EXPECT_EQ(keysymToKeyId(0), 0u);
    EXPECT_EQ(keyIdToKeysym(0), 0u);
    EXPECT_EQ(keysymToKeyId(0x12345678u), 0u);
    EXPECT_EQ(keyIdToKeysym(0x110000u), 0u);
}
