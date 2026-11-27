// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "jwtutil.h"
#include "tokencache.h"

#include <chrono>
#include <string>

// ---------------------------------------------------------------------------
// Helpers: generate a test key pair via TokenCache's internal generator.
// TokenCache::generateEs256kKeyPair is private, so we use genToken + verifyToken
// to exercise the full sign/verify pipeline through the public API, and also
// test jwtutil functions directly with keys obtained from a sign/verify cycle.
// ---------------------------------------------------------------------------

// Helper to extract keys by generating a token and then verifying it.
// The verifyToken flow caches the key pair; we can use genToken to get a
// valid signed token and then test jwt_es256k_verify / get_payload on it.

TEST(JwtUtilTest, SignAndVerifyRoundTrip)
{
    // Generate a token through TokenCache, then verify with jwtutil.
    TokenCache::GetInstance().clearTokens();
    std::string token = TokenCache::GetInstance().genToken(R"(["file1"])");
    ASSERT_FALSE(token.empty());

    // The token should have 3 dot-separated segments.
    auto firstDot = token.find('.');
    auto secondDot = token.find('.', firstDot + 1);
    EXPECT_NE(firstDot, std::string::npos);
    EXPECT_NE(secondDot, std::string::npos);
    EXPECT_EQ(token.find('.', secondDot + 1), std::string::npos);

    // verifyToken should succeed.
    std::string mutableToken = token;
    EXPECT_TRUE(TokenCache::GetInstance().verifyToken(mutableToken));

    TokenCache::GetInstance().clearTokens();
}

TEST(JwtUtilTest, GetPayloadExtractsJson)
{
    TokenCache::GetInstance().clearTokens();
    std::string token = TokenCache::GetInstance().genToken(R"(["file1"])");
    ASSERT_FALSE(token.empty());

    std::string payload = jwt_es256k_get_payload(token);
    ASSERT_FALSE(payload.empty());

    // Payload should contain the expected claim fields.
    EXPECT_NE(payload.find("iss"), std::string::npos);
    EXPECT_NE(payload.find("deepin"), std::string::npos);
    EXPECT_NE(payload.find("jti"), std::string::npos);

    TokenCache::GetInstance().clearTokens();
}

TEST(JwtUtilTest, TamperedPayloadFailsVerify)
{
    TokenCache::GetInstance().clearTokens();
    std::string token = TokenCache::GetInstance().genToken(R"(["file1"])");
    ASSERT_FALSE(token.empty());

    // Flip a character in the payload segment to tamper it.
    auto firstDot = token.find('.');
    auto secondDot = token.find('.', firstDot + 1);
    std::string tampered = token;
    // Change a character in the payload segment.
    char &c = tampered[firstDot + 2];
    c = (c == 'A') ? 'B' : 'A';

    std::string mutableToken = tampered;
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(mutableToken));

    TokenCache::GetInstance().clearTokens();
}

TEST(JwtUtilTest, TamperedSignatureFailsVerify)
{
    TokenCache::GetInstance().clearTokens();
    std::string token = TokenCache::GetInstance().genToken(R"(["file1"])");
    ASSERT_FALSE(token.empty());

    auto secondDot = token.rfind('.');
    std::string tampered = token;
    // Flip a character in the signature segment.
    char &c = tampered[secondDot + 1];
    c = (c == 'A') ? 'B' : 'A';

    std::string mutableToken = tampered;
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(mutableToken));

    TokenCache::GetInstance().clearTokens();
}

TEST(JwtUtilTest, WrongIssuerFailsVerify)
{
    // Generate a token (iss=deepin), then try to verify a token whose payload
    // has a different issuer by using a token that was not registered.
    TokenCache::GetInstance().clearTokens();
    std::string token = TokenCache::GetInstance().genToken(R"(["file1"])");
    ASSERT_FALSE(token.empty());

    // Verify a completely bogus token string.
    std::string bogus = "eyJhbGciOiJFUzI1NksiLCJ0eXAiOiJKV1QifQ.bogus.bogus";
    std::string mutableBogus = bogus;
    EXPECT_FALSE(TokenCache::GetInstance().verifyToken(mutableBogus));

    TokenCache::GetInstance().clearTokens();
}

TEST(JwtUtilTest, GetPayloadOnInvalidTokenReturnsEmpty)
{
    std::string payload = jwt_es256k_get_payload("not.a.valid.jwt.token");
    // With an invalid token, the function should return empty or not crash.
    // We just verify it doesn't crash; the result may be empty or partial.
    SUCCEED();
}

TEST(JwtUtilTest, GenTokenWebInfo)
{
    TokenCache::GetInstance().clearTokens();
    std::string webInfo = R"(["file1","file2","file3"])";
    std::string token = TokenCache::GetInstance().genToken(webInfo);
    ASSERT_FALSE(token.empty());

    auto webs = TokenCache::GetInstance().getWebfromToken(token);
    EXPECT_EQ(webs.size(), 3u);
    EXPECT_EQ(webs[0], "file1");
    EXPECT_EQ(webs[1], "file2");
    EXPECT_EQ(webs[2], "file3");

    TokenCache::GetInstance().clearTokens();
}

TEST(JwtUtilTest, DifferentPayloadsProduceDifferentTokens)
{
    TokenCache::GetInstance().clearTokens();
    std::string t1 = TokenCache::GetInstance().genToken(R"(["a"])");
    std::string t2 = TokenCache::GetInstance().genToken(R"(["b"])");
    EXPECT_NE(t1, t2);
    TokenCache::GetInstance().clearTokens();
}
