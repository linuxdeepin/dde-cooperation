// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include "co/flag.h"

// Define some test flags (these create non-static globals).
DEF_string(test_str, "default", "test string flag")
DEF_int32(test_i32, 42, "test int32 flag")
DEF_int64(test_i64, 9999999999LL, "test int64 flag")
DEF_bool(test_bool, false, "test bool flag")

TEST(FlagTest, DefaultValues) {
    EXPECT_STREQ("default", FLG_test_str.c_str());
    EXPECT_EQ(42, FLG_test_i32);
    EXPECT_EQ(9999999999LL, FLG_test_i64);
    EXPECT_FALSE(FLG_test_bool);
}

TEST(FlagTest, SetValue) {
    flag::set_value("test_str", "changed");
    EXPECT_STREQ("changed", FLG_test_str.c_str());

    flag::set_value("test_i32", "100");
    EXPECT_EQ(100, FLG_test_i32);

    flag::set_value("test_i64", "12345678");
    EXPECT_EQ(12345678LL, FLG_test_i64);

    flag::set_value("test_bool", "true");
    EXPECT_TRUE(FLG_test_bool);
}

TEST(FlagTest, LogDetailDefault) {
    // FLG_log_detail is defined in flag.cpp with default true.
    DEC_bool(log_detail);
    EXPECT_TRUE(FLG_log_detail);
}

TEST(FlagTest, SetLogDetail) {
    DEC_bool(log_detail);
    flag::set_value("log_detail", "false");
    EXPECT_FALSE(FLG_log_detail);
    // Restore for other tests.
    flag::set_value("log_detail", "true");
    EXPECT_TRUE(FLG_log_detail);
}
