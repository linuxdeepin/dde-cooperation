// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "tokencache.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <thread>

class TokenCacheTest : public ::testing::Test {
protected:
    void SetUp() override { TokenCache::GetInstance().clearTokens(); }
    void TearDown() override
    {
        TokenCache::GetInstance().clearTokens();
        ::setenv("DDE_COOPERATION_HTTPWEB_TOKEN_DTP", "", 1);
    }
};

TEST_F(TokenCacheTest, GenTokenNonEmpty)
{
    auto token = TokenCache::GetInstance().genToken(R"(["file1","file2"])");
    EXPECT_FALSE(token.empty());
}

TEST_F(TokenCacheTest, GenTokenDifferentEachCall)
{
    auto t1 = TokenCache::GetInstance().genToken(R"(["a"])");
    auto t2 = TokenCache::GetInstance().genToken(R"(["b"])");
    EXPECT_NE(t1, t2);
}

TEST_F(TokenCacheTest, GenAndVerifyValidToken)
{
    auto token = TokenCache::GetInstance().genToken(R"(["file1"])");
    EXPECT_FALSE(token.empty());
    std::string mut = token;
    EXPECT_TRUE(TokenCache::GetInstance().verifyToken(mut));
}

TEST_F(TokenCacheTest, VerifyInvalidTokenReturnsFalse)
{
    std::string bad = "not.a.valid.jwt";
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(bad));
}

TEST_F(TokenCacheTest, VerifyEmptyTokenReturnsFalse)
{
    std::string empty;
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(empty));
}

TEST_F(TokenCacheTest, VerifyGarbageStringReturnsFalse)
{
    std::string garbage = "!!!garbage!!!";
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(garbage));
}

TEST_F(TokenCacheTest, GetWebfromTokenValid)
{
    std::string info = R"(["file1.txt","dir1/"])";
    auto token = TokenCache::GetInstance().genToken(info);
    EXPECT_FALSE(token.empty());

    auto webs = TokenCache::GetInstance().getWebfromToken(token);
    EXPECT_EQ(webs.size(), 2u);
    EXPECT_EQ(webs[0], "file1.txt");
    EXPECT_EQ(webs[1], "dir1/");
}
TEST_F(TokenCacheTest, GetWebfromTokenInvalid)
{
    // "invalid.jwt.token" has 3 parts so jwt::decode succeeds but payload
    // parsing fails; getWebfromToken catches and returns empty or throws.
    try {
        auto webs = TokenCache::GetInstance().getWebfromToken("invalid.jwt.token");
        EXPECT_TRUE(webs.empty());
    } catch (...) {
        SUCCEED();
    }
}

TEST_F(TokenCacheTest, GetWebfromTokenEmpty)
{
    EXPECT_ANY_THROW(TokenCache::GetInstance().getWebfromToken(""));
}

TEST_F(TokenCacheTest, ClearTokensInvalidatesCached)
{
    auto token = TokenCache::GetInstance().genToken(R"(["x"])");
    EXPECT_FALSE(token.empty());

    // genToken caches the key pair; clear removes it -> verify should fail
    TokenCache::GetInstance().clearTokens();
    std::string mut = token;
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(mut));
}

TEST_F(TokenCacheTest, GenTokenAdvertisesDtp2)
{
    auto token = TokenCache::GetInstance().genToken(R"(["a"])");
    ASSERT_FALSE(token.empty());

    const auto capability = TokenCache::GetInstance().getDtpFromToken(token);
    EXPECT_TRUE(capability.present);
    EXPECT_TRUE(capability.supportsStream());
    EXPECT_GE(capability.version, 2);
    EXPECT_NE(std::find(capability.codecs.begin(), capability.codecs.end(), "deflate"),
              capability.codecs.end());
}

TEST_F(TokenCacheTest, LegacyTokenHasNoDtpClaim)
{
    ::setenv("DDE_COOPERATION_HTTPWEB_TOKEN_DTP", "0", 1);
    auto token = TokenCache::GetInstance().genToken(R"(["a"])");
    ::setenv("DDE_COOPERATION_HTTPWEB_TOKEN_DTP", "", 1);
    ASSERT_FALSE(token.empty());

    const auto capability = TokenCache::GetInstance().getDtpFromToken(token);
    EXPECT_FALSE(capability.present);
    EXPECT_FALSE(capability.supportsStream());
}

TEST_F(TokenCacheTest, GenTokenCanOmitDtpClaim)
{
    auto token = TokenCache::GetInstance().genToken(R"(["a"])", false);
    ASSERT_FALSE(token.empty());
    EXPECT_FALSE(TokenCache::GetInstance().getDtpFromToken(token).present);
}

TEST_F(TokenCacheTest, GetDtpFromInvalidTokenIsUnsupported)
{
    EXPECT_FALSE(TokenCache::GetInstance().getDtpFromToken("not.a.token").present);
    EXPECT_FALSE(TokenCache::GetInstance().getDtpFromToken("").present);
}

TEST_F(TokenCacheTest, GenTokenMultipleWebEntries)
{
    std::string info = R"(["a","b","c","d"])";
    auto token = TokenCache::GetInstance().genToken(info);
    auto webs = TokenCache::GetInstance().getWebfromToken(token);
    EXPECT_EQ(webs.size(), 4u);
}

TEST_F(TokenCacheTest, GenTokenEmptyInfoArray)
{
    auto token = TokenCache::GetInstance().genToken("[]");
    EXPECT_FALSE(token.empty());
    auto webs = TokenCache::GetInstance().getWebfromToken(token);
    EXPECT_TRUE(webs.empty());
}

TEST_F(TokenCacheTest, GetWebfromTokenMalformedPayload)
{
    auto token = TokenCache::GetInstance().genToken(R"(["ok"])");
    std::string broken = token.substr(0, token.size() / 2);
    // truncated JWT -> decode may throw; both outcomes acceptable
    try {
        auto webs = TokenCache::GetInstance().getWebfromToken(broken);
        EXPECT_TRUE(webs.empty());
    } catch (...) {
        SUCCEED();
    }
}

TEST_F(TokenCacheTest, TokenResourceBindingAllowsOnlyGrantedResource)
{
    auto token = TokenCache::GetInstance().genToken(R"(["file1.txt","dir1/"])");
    ASSERT_FALSE(token.empty());
    std::string t = token;
    EXPECT_TRUE(TokenCache::GetInstance().verifyToken(t, "file1.txt"));
    EXPECT_TRUE(TokenCache::GetInstance().verifyToken(t, "dir1/child.txt"));
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(t, "other.txt"));
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(t, "file1.txt.bak"));
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(t, "dir2/child.txt"));
}

TEST_F(TokenCacheTest, RejectTamperedSignatureInGetWebfromToken)
{
    auto token = TokenCache::GetInstance().genToken(R"(["file1"])");
    ASSERT_FALSE(token.empty());
    std::string tampered = token;
    const auto dot = tampered.rfind('.');
    ASSERT_NE(dot, std::string::npos);
    tampered[dot + 1] = (tampered[dot + 1] == 'A') ? 'B' : 'A';
    std::string copy = tampered;
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(copy));
    EXPECT_THROW(TokenCache::GetInstance().getWebfromToken(tampered), std::invalid_argument);
    EXPECT_FALSE(TokenCache::GetInstance().getDtpFromToken(tampered).present);
}

TEST_F(TokenCacheTest, RejectTamperedPayloadForResource)
{
    auto token = TokenCache::GetInstance().genToken(R"(["file1"])");
    ASSERT_FALSE(token.empty());
    std::string tampered = token;
    const auto firstDot = tampered.find('.');
    const auto secondDot = tampered.find('.', firstDot + 1);
    ASSERT_NE(secondDot, std::string::npos);
    tampered[secondDot - 1] = (tampered[secondDot - 1] == 'A') ? 'B' : 'A';
    std::string copy = tampered;
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(copy, "file1"));
}

TEST_F(TokenCacheTest, ClientHintsWorkWithoutSenderKeyCache)
{
    auto token = TokenCache::GetInstance().genToken(R"(["notes.txt","payload.bin"])");
    ASSERT_FALSE(token.empty());
    TokenCache::GetInstance().clearTokens();

    // The receiver process cannot verify the sender's ephemeral signature;
    // the sender still rejects the same token if its own cache is gone.
    std::string copy = token;
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(copy));

    auto webs = TokenCache::GetInstance().getWebfromTokenForClient(token);
    ASSERT_EQ(webs.size(), 2u);
    EXPECT_EQ(webs[0], "notes.txt");
    EXPECT_EQ(webs[1], "payload.bin");

    const auto capability = TokenCache::GetInstance().getDtpFromTokenForClient(token);
    EXPECT_TRUE(capability.present);
    EXPECT_TRUE(capability.supportsStream());
}

TEST_F(TokenCacheTest, ClientHintsRejectUnsafeWebNames)
{
    auto traversal = TokenCache::GetInstance().genToken(R"(["../escape.txt"])");
    ASSERT_FALSE(traversal.empty());
    EXPECT_THROW(TokenCache::GetInstance().getWebfromTokenForClient(traversal),
                 std::invalid_argument);

    auto absolute = TokenCache::GetInstance().genToken(R"(["/etc/passwd"])");
    ASSERT_FALSE(absolute.empty());
    EXPECT_THROW(TokenCache::GetInstance().getWebfromTokenForClient(absolute),
                 std::invalid_argument);

    EXPECT_THROW(TokenCache::GetInstance().getWebfromTokenForClient("invalid.token.here"),
                 std::invalid_argument);
    EXPECT_FALSE(TokenCache::GetInstance().getDtpFromTokenForClient("invalid.token.here").present);
}
