// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "system/uuid.h"

#include <set>
#include <string>

using BaseKit::UUID;

// ---------------------------------------------------------------------------
// Format: 36 chars, 8-4-4-4-12 hex digits with dashes
// ---------------------------------------------------------------------------

static bool isValidUuidFormat(const std::string &s)
{
    if (s.size() != 36) return false;
    const char *dashes = "............";
    for (int i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return false;
        } else {
            if (!std::isxdigit(static_cast<unsigned char>(s[i]))) return false;
        }
    }
    (void)dashes;
    return true;
}

// ---------------------------------------------------------------------------
// UUID v4 (Random / Secure)
// ---------------------------------------------------------------------------

TEST(UuidTest, RandomFormat)
{
    UUID uuid = UUID::Random();
    std::string s = uuid.string();
    ASSERT_EQ(s.size(), 36u);
    EXPECT_TRUE(isValidUuidFormat(s));

    // Version nibble at byte[6] (hex char at position 14) should be 4.
    EXPECT_EQ(s[14], '4');

    // Variant bits: byte[8] high two bits must be 10 (binary),
    // so the hex digit at position 19 must be 8, 9, a, or b.
    char variant = s[19];
    EXPECT_TRUE(variant == '8' || variant == '9' ||
                variant == 'a' || variant == 'b')
        << "variant digit was: " << variant;
}

TEST(UuidTest, RandomUniqueness)
{
    std::set<std::string> seen;
    for (int i = 0; i < 100; ++i) {
        std::string s = UUID::Random().string();
        EXPECT_TRUE(seen.insert(s).second) << "duplicate UUID: " << s;
    }
}

TEST(UuidTest, SecureFormat)
{
    UUID uuid = UUID::Secure();
    std::string s = uuid.string();
    ASSERT_EQ(s.size(), 36u);
    EXPECT_EQ(s[14], '4');
}

// ---------------------------------------------------------------------------
// UUID v1 (Sequential / time-based)
// ---------------------------------------------------------------------------

TEST(UuidTest, SequentialFormat)
{
    UUID uuid = UUID::Sequential();
    std::string s = uuid.string();
    ASSERT_EQ(s.size(), 36u);
    EXPECT_TRUE(isValidUuidFormat(s));

    // Version nibble at position 14 should be 1.
    EXPECT_EQ(s[14], '1');

    // Variant: same as v4 — position 19 must be 8/9/a/b.
    char variant = s[19];
    EXPECT_TRUE(variant == '8' || variant == '9' ||
                variant == 'a' || variant == 'b')
        << "variant digit was: " << variant;
}

TEST(UuidTest, SequentialUniqueness)
{
    std::set<std::string> seen;
    for (int i = 0; i < 100; ++i) {
        std::string s = UUID::Sequential().string();
        EXPECT_TRUE(seen.insert(s).second) << "duplicate UUID: " << s;
    }
}

// ---------------------------------------------------------------------------
// Nil UUID
// ---------------------------------------------------------------------------

TEST(UuidTest, NilIsAllZeros)
{
    UUID nil = UUID::Nil();
    std::string s = nil.string();
    EXPECT_EQ(s, "00000000-0000-0000-0000-000000000000");
}

// ---------------------------------------------------------------------------
// String round-trip
// ---------------------------------------------------------------------------

TEST(UuidTest, StringRoundTrip)
{
    UUID original = UUID::Random();
    std::string s = original.string();
    UUID parsed(s);
    EXPECT_EQ(original, parsed);
    EXPECT_EQ(parsed.string(), s);
}

// ---------------------------------------------------------------------------
// Bool conversion (non-nil is truthy)
// ---------------------------------------------------------------------------

TEST(UuidTest, BoolConversion)
{
    EXPECT_FALSE(static_cast<bool>(UUID::Nil()));
    EXPECT_TRUE(static_cast<bool>(UUID::Random()));
    EXPECT_TRUE(static_cast<bool>(UUID::Sequential()));
}
