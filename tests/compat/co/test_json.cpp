// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include "co/json.h"

TEST(JsonTest, ParseAndStr) {
    co::Json j;
    ASSERT_TRUE(j.parse_from("{\"name\":\"test\",\"value\":42}"));
    EXPECT_TRUE(j.is_object());
    EXPECT_STREQ("test", j.get("name").as_c_str());
    EXPECT_EQ(42, j.get("value").as_int());
}

TEST(JsonTest, RoundTrip) {
    co::Json j;
    j.add_member("key", "value");
    j.add_member("num", 123);
    j.add_member("flag", true);
    fastring s = j.str();
    EXPECT_NE(fastring::npos, s.find("\"key\":\"value\""));
    EXPECT_NE(fastring::npos, s.find("\"num\":123"));
    EXPECT_NE(fastring::npos, s.find("\"flag\":true"));
}

TEST(JsonTest, GetVariadic) {
    co::Json j;
    j.parse_from("{\"a\":{\"b\":{\"c\":\"deep\"}}}");
    EXPECT_STREQ("deep", j.get("a", "b", "c").as_c_str());
}

TEST(JsonTest, AddMember) {
    co::Json j;
    j.add_member("str", fastring("hello"));
    j.add_member("int", 42);
    j.add_member("bool", true);
    j.add_member("dbl", 3.14);
    EXPECT_STREQ("hello", j.get("str").as_c_str());
    EXPECT_EQ(42, j.get("int").as_int());
    EXPECT_TRUE(j.get("bool").as_bool());
    EXPECT_DOUBLE_EQ(3.14, j.get("dbl").as_double());
}

TEST(JsonTest, PushBack) {
    co::Json j = co::json::array();
    j.push_back(co::Json(1));
    j.push_back(co::Json(2));
    j.push_back(co::Json(3));
    EXPECT_TRUE(j.is_array());
    EXPECT_EQ(3u, j.array_size());
    EXPECT_EQ(1, j[0].as_int());
    EXPECT_EQ(3, j[2].as_int());
}

TEST(JsonTest, HasMember) {
    co::Json j;
    j.add_member("exists", "yes");
    EXPECT_TRUE(j.has_member("exists"));
    EXPECT_FALSE(j.has_member("missing"));
}

TEST(JsonTest, IsMethods) {
    co::Json j;
    EXPECT_TRUE(j.is_null());

    j = co::json::object();
    EXPECT_TRUE(j.is_object());

    j = co::json::array();
    EXPECT_TRUE(j.is_array());

    j = co::Json("text");
    EXPECT_TRUE(j.is_string());

    j = co::Json(42);
    EXPECT_TRUE(j.is_int());

    j = co::Json(3.14);
    EXPECT_TRUE(j.is_double());

    j = co::Json(true);
    EXPECT_TRUE(j.is_bool());
}

TEST(JsonTest, InitializerList) {
    co::Json j{{"name", co::Json("test")}, {"age", co::Json(30)}};
    EXPECT_TRUE(j.is_object());
    EXPECT_STREQ("test", j.get("name").as_c_str());
    EXPECT_EQ(30, j.get("age").as_int());
}

TEST(JsonTest, Remove) {
    co::Json j;
    j.add_member("keep", "yes");
    j.add_member("remove", "no");
    j.remove("remove");
    EXPECT_TRUE(j.has_member("keep"));
    EXPECT_FALSE(j.has_member("remove"));
}

TEST(JsonTest, JsonParse) {
    co::Json j = co::json::parse("{\"x\":10}");
    EXPECT_EQ(10, j.get("x").as_int());
}
