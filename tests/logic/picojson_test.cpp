// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#define PICOJSON_USE_INT64
#include <picojson/picojson.h>

#include <gtest/gtest.h>

#include <sstream>
#include <string>

// ---------------------------------------------------------------------------
// Parse + type detection
// ---------------------------------------------------------------------------

TEST(PicoJsonTest, ParseNull)
{
    picojson::value v;
    std::string err = picojson::parse(v, "null");
    EXPECT_TRUE(err.empty());
    EXPECT_TRUE(v.is<picojson::null>());
    EXPECT_FALSE(v.is<bool>());
}

TEST(PicoJsonTest, ParseBool)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, "true").empty());
    EXPECT_TRUE(v.is<bool>());
    EXPECT_TRUE(v.get<bool>());

    EXPECT_TRUE(picojson::parse(v, "false").empty());
    EXPECT_FALSE(v.get<bool>());
}

TEST(PicoJsonTest, ParseInt64)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, "42").empty());
    EXPECT_TRUE(v.is<int64_t>());
    EXPECT_EQ(v.get<int64_t>(), 42);
}

TEST(PicoJsonTest, ParseNegativeInt64)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, "-1234567890123").empty());
    EXPECT_TRUE(v.is<int64_t>());
    EXPECT_EQ(v.get<int64_t>(), -1234567890123LL);
}

TEST(PicoJsonTest, ParseDouble)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, "3.14").empty());
    EXPECT_TRUE(v.is<double>());
    EXPECT_DOUBLE_EQ(v.get<double>(), 3.14);
}

TEST(PicoJsonTest, ParseString)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, "\"hello\"").empty());
    EXPECT_TRUE(v.is<std::string>());
    EXPECT_EQ(v.get<std::string>(), "hello");
}

TEST(PicoJsonTest, ParseArray)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, "[1, 2, 3]").empty());
    EXPECT_TRUE(v.is<picojson::array>());
    auto &arr = v.get<picojson::array>();
    EXPECT_EQ(arr.size(), 3u);
    EXPECT_EQ(arr[0].get<int64_t>(), 1);
    EXPECT_EQ(arr[1].get<int64_t>(), 2);
    EXPECT_EQ(arr[2].get<int64_t>(), 3);
}

TEST(PicoJsonTest, ParseObject)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, R"({"a":1,"b":"two"})").empty());
    EXPECT_TRUE(v.is<picojson::object>());
    auto &obj = v.get<picojson::object>();
    EXPECT_EQ(obj["a"].get<int64_t>(), 1);
    EXPECT_EQ(obj["b"].get<std::string>(), "two");
}

TEST(PicoJsonTest, ParseNested)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, R"({"outer":{"inner":[1,2,{"deep":true}]}})").empty());
    auto &inner = v.get("outer").get<picojson::object>();
    auto &arr = inner["inner"].get<picojson::array>();
    EXPECT_EQ(arr[0].get<int64_t>(), 1);
    EXPECT_EQ(arr[1].get<int64_t>(), 2);
    EXPECT_TRUE(arr[2].get("deep").get<bool>());
}

// ---------------------------------------------------------------------------
// Serialize round-trip
// ---------------------------------------------------------------------------

TEST(PicoJsonTest, SerializeRoundTrip)
{
    picojson::object obj;
    obj["name"] = picojson::value(std::string("test"));
    obj["count"] = picojson::value(static_cast<int64_t>(99));
    obj["ratio"] = picojson::value(1.5);
    obj["flag"] = picojson::value(true);
    obj["nil"] = picojson::value();

    picojson::value original(obj);
    std::string serialized = original.serialize();

    picojson::value v2;
    EXPECT_TRUE(picojson::parse(v2, serialized).empty()) << serialized;
    EXPECT_EQ(v2.get("name").get<std::string>(), "test");
    EXPECT_EQ(v2.get("count").get<int64_t>(), 99);
    EXPECT_DOUBLE_EQ(v2.get("ratio").get<double>(), 1.5);
    EXPECT_TRUE(v2.get("flag").get<bool>());
    EXPECT_TRUE(v2.get("nil").is<picojson::null>());
}

TEST(PicoJsonTest, SerializeArray)
{
    picojson::array arr;
    arr.push_back(picojson::value(static_cast<int64_t>(1)));
    arr.push_back(picojson::value(static_cast<int64_t>(2)));
    arr.push_back(picojson::value(std::string("three")));

    picojson::value v(arr);
    std::string s = v.serialize();
    picojson::value v2;
    EXPECT_TRUE(picojson::parse(v2, s).empty());
    auto &a2 = v2.get<picojson::array>();
    EXPECT_EQ(a2.size(), 3u);
    EXPECT_EQ(a2[0].get<int64_t>(), 1);
    EXPECT_EQ(a2[2].get<std::string>(), "three");
}

// ---------------------------------------------------------------------------
// String escaping
// ---------------------------------------------------------------------------

TEST(PicoJsonTest, StringEscaping)
{
    picojson::value v(std::string("a\\b\"c\nd\te"));
    std::string s = v.serialize();
    picojson::value v2;
    EXPECT_TRUE(picojson::parse(v2, s).empty());
    EXPECT_EQ(v2.get<std::string>(), "a\\b\"c\nd\te");
}

TEST(PicoJsonTest, UnicodeEscape)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, "\"\\u0041\\u0042\"").empty());
    EXPECT_EQ(v.get<std::string>(), "AB");
}

// ---------------------------------------------------------------------------
// contains()
// ---------------------------------------------------------------------------

TEST(PicoJsonTest, ContainsObjectKey)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, R"({"x":1})").empty());
    EXPECT_TRUE(v.contains("x"));
    EXPECT_FALSE(v.contains("y"));
}

TEST(PicoJsonTest, ContainsArrayIndex)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, "[10, 20]").empty());
    EXPECT_TRUE(v.contains(0));
    EXPECT_TRUE(v.contains(1));
    EXPECT_FALSE(v.contains(2));
}

// ---------------------------------------------------------------------------
// to_str()
// ---------------------------------------------------------------------------

TEST(PicoJsonTest, ToStr)
{
    picojson::value v;
    EXPECT_TRUE(picojson::parse(v, "true").empty());
    EXPECT_EQ(v.to_str(), "true");

    EXPECT_TRUE(picojson::parse(v, "null").empty());
    EXPECT_EQ(v.to_str(), "null");
}

// ---------------------------------------------------------------------------
// Equality
// ---------------------------------------------------------------------------

TEST(PicoJsonTest, Equality)
{
    picojson::value a, b;
    picojson::parse(a, R"({"k":1})");
    picojson::parse(b, R"({"k":1})");
    EXPECT_TRUE(a == b);

    picojson::value c;
    picojson::parse(c, R"({"k":2})");
    EXPECT_TRUE(a != c);
}

// ---------------------------------------------------------------------------
// Stream operators
// ---------------------------------------------------------------------------

TEST(PicoJsonTest, IstreamOperator)
{
    std::stringstream ss(R"({"stream":42})");
    picojson::value v;
    ss >> v;
    EXPECT_EQ(v.get("stream").get<int64_t>(), 42);
}

TEST(PicoJsonTest, OstreamOperator)
{
    picojson::value v(static_cast<int64_t>(7));
    std::ostringstream os;
    os << v;
    EXPECT_EQ(os.str(), "7");
}

// ---------------------------------------------------------------------------
// Error handling
// ---------------------------------------------------------------------------

TEST(PicoJsonTest, ParseError)
{
    picojson::value v;
    std::string err = picojson::parse(v, "{invalid}");
    EXPECT_FALSE(err.empty());
}

TEST(PicoJsonTest, MalformedJsonWrongTypeThrows)
{
    picojson::value v;
    ASSERT_TRUE(picojson::parse(v, R"({"n":123})").empty());
    EXPECT_THROW(v.get<std::string>(), std::runtime_error);
    EXPECT_THROW(v.get("n").get<std::string>(), std::runtime_error);
    EXPECT_THROW(v.get("n").get<picojson::array>(), std::runtime_error);
    // Malformed JSON text still returns an error string instead of throwing.
    picojson::value bad;
    EXPECT_FALSE(picojson::parse(bad, "{not-json").empty());
}
