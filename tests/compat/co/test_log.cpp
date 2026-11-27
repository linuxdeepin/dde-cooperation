// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include "co/log.h"

// This test verifies that the logging macros from co/log.h (which re-exports
// src/common/log.h) compile and can be invoked without crashing.
// The actual output goes through deepin_cross::Logger and is not captured here.

TEST(LogTest, DlogCompiles) {
    DLOG << "debug log from test";
    SUCCEED();
}

TEST(LogTest, LogCompiles) {
    LOG << "info log from test";
    SUCCEED();
}

TEST(LogTest, WlogCompiles) {
    WLOG << "warning log from test";
    SUCCEED();
}

TEST(LogTest, ElogCompiles) {
    ELOG << "error log from test";
    SUCCEED();
}

TEST(LogTest, ConditionalLogCompiles) {
    bool cond = true;
    DLOG_IF(cond) << "conditional debug log";
    LOG_IF(cond) << "conditional info log";
    WLOG_IF(!cond) << "conditional warning log (should not print)";
    SUCCEED();
}

TEST(LogTest, LogDetailFlagAccessible) {
    // co/log.h declares DEC_bool(log_detail) — verify the flag is accessible.
    EXPECT_TRUE(FLG_log_detail);
}
