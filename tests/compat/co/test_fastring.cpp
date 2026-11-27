// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include "co/fastring.h"

TEST(FastringTest, Construct) {
    fastring s1;
    EXPECT_TRUE(s1.empty());

    fastring s2("hello");
    EXPECT_STREQ("hello", s2.c_str());
    EXPECT_EQ(5u, s2.size());

    fastring s3(s2);
    EXPECT_STREQ("hello", s3.c_str());

    fastring s4 = "world";
    EXPECT_STREQ("world", s4.c_str());
}

TEST(FastringTest, Append) {
    fastring s("hello");
    s.append(" world");
    EXPECT_STREQ("hello world", s.c_str());

    s += "!";
    EXPECT_STREQ("hello world!", s.c_str());

    s << " " << 42;
    EXPECT_STREQ("hello world! 42", s.c_str());
}

TEST(FastringTest, Compare) {
    fastring a("abc");
    fastring b("abc");
    fastring c("abd");

    EXPECT_TRUE(a == b);
    EXPECT_TRUE(a != c);
    EXPECT_TRUE(a < c);
    EXPECT_TRUE(c > a);
    EXPECT_TRUE(a == "abc");
    EXPECT_TRUE("abc" == a);
}

TEST(FastringTest, Find) {
    fastring s("hello world");
    EXPECT_NE(fastring::npos, s.find("world"));
    EXPECT_NE(fastring::npos, s.find('o'));
    EXPECT_EQ(fastring::npos, s.find("xyz"));
    EXPECT_NE(fastring::npos, s.rfind('l'));
}

TEST(FastringTest, Substr) {
    fastring s("hello world");
    EXPECT_STREQ("hello", s.substr(0, 5).c_str());
    EXPECT_STREQ("world", s.substr(6).c_str());
}

TEST(FastringTest, StartsWithEndsWith) {
    fastring s("hello world");
    EXPECT_TRUE(s.starts_with("hello"));
    EXPECT_TRUE(s.starts_with('h'));
    EXPECT_FALSE(s.starts_with("world"));
    EXPECT_TRUE(s.ends_with("world"));
    EXPECT_TRUE(s.ends_with('d'));
    EXPECT_FALSE(s.ends_with("hello"));
}

TEST(FastringTest, Replace) {
    fastring s("aabbcc");
    s.replace("bb", "XX");
    EXPECT_STREQ("aaXXcc", s.c_str());
}

TEST(FastringTest, Conversion) {
    fastring s("test");
    EXPECT_STREQ("test", s.c_str());
    std::string std_s = s.str();
    EXPECT_EQ("test", std_s);
    EXPECT_EQ("test", s.str());
}

TEST(FastringTest, OperatorPlus) {
    fastring a("hello");
    fastring b(" world");
    fastring c = a + b;
    EXPECT_STREQ("hello world", c.c_str());

    fastring d = a + "!";
    EXPECT_STREQ("hello!", d.c_str());

    fastring e = "say " + a;
    EXPECT_STREQ("say hello", e.c_str());
}
