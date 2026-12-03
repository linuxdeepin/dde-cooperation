// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "jwtutil.h"

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

// --------------------------------------------------------------------------
// Base64url (RFC 4648 §5, no padding)
// --------------------------------------------------------------------------

std::string base64url_encode(const uint8_t *data, size_t len)
{
    static const char table[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

    std::string result;
    result.reserve((len + 2) / 3 * 4);

    for (size_t i = 0; i < len; i += 3) {
        uint32_t n = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len)
            n |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < len)
            n |= static_cast<uint32_t>(data[i + 2]);

        result.push_back(table[(n >> 18) & 0x3F]);
        result.push_back(table[(n >> 12) & 0x3F]);
        if (i + 1 < len)
            result.push_back(table[(n >> 6) & 0x3F]);
        if (i + 2 < len)
            result.push_back(table[n & 0x3F]);
    }
    return result;
}

std::vector<uint8_t> base64url_decode(const std::string &input)
{
    static const int8_t rev[128] = {
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 62, -1, -1,
        52, 53, 54, 55, 56, 57, 58, 59, 60, 61, -1, -1, -1, -1, -1, -1,
        -1,  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14,
        15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, -1, -1, -1, -1, 63,
        -1, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40,
        41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, -1, -1, -1, -1, -1
    };

    std::vector<uint8_t> result;
    result.reserve(input.size() * 3 / 4);

    uint32_t accum = 0;
    int bits = 0;
    for (char c : input) {
        auto uc = static_cast<unsigned char>(c);
        if (uc >= 128)
            return {};
        int val = rev[uc];
        if (val < 0)
            continue; // skip padding / invalid chars
        accum = (accum << 6) | static_cast<uint32_t>(val);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            result.push_back(static_cast<uint8_t>((accum >> bits) & 0xFF));
        }
    }
    return result;
}

// --------------------------------------------------------------------------
// PEM key loading helpers
// --------------------------------------------------------------------------

std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>
load_pem_public_key(const std::string &pem)
{
    BIO *bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
    if (!bio)
        throw std::runtime_error("BIO_new_mem_buf failed");
    std::unique_ptr<BIO, decltype(&BIO_free)> bioGuard(bio, BIO_free);

    EVP_PKEY *key = PEM_read_bio_PUBKEY(bio, nullptr, nullptr, nullptr);
    if (!key)
        throw std::runtime_error("PEM_read_bio_PUBKEY failed");
    return {key, EVP_PKEY_free};
}

std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>
load_pem_private_key(const std::string &pem)
{
    BIO *bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
    if (!bio)
        throw std::runtime_error("BIO_new_mem_buf failed");
    std::unique_ptr<BIO, decltype(&BIO_free)> bioGuard(bio, BIO_free);

    EVP_PKEY *key = PEM_read_bio_PrivateKey(bio, nullptr, nullptr, nullptr);
    if (!key)
        throw std::runtime_error("PEM_read_bio_PrivateKey failed");
    return {key, EVP_PKEY_free};
}

// Fixed JWT header for ES256K.
const char JWT_HEADER[] = R"({"alg":"ES256K","typ":"JWT"})";

} // namespace

std::string jwt_es256k_sign(const std::string &private_key_pem,
                            const std::string &public_key_pem,
                            const std::string &payload_json)
{
    (void)public_key_pem; // public key not needed for signing

    std::string header_b64 = base64url_encode(
        reinterpret_cast<const uint8_t *>(JWT_HEADER), sizeof(JWT_HEADER) - 1);
    std::string payload_b64 = base64url_encode(
        reinterpret_cast<const uint8_t *>(payload_json.data()),
        payload_json.size());

    std::string signing_input = header_b64 + "." + payload_b64;

    auto pkey = load_pem_private_key(private_key_pem);

    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx)
        throw std::runtime_error("EVP_MD_CTX_new failed");
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctxGuard(ctx,
                                                                     EVP_MD_CTX_free);

    if (EVP_DigestSignInit(ctx, nullptr, EVP_sha256(), nullptr, pkey.get()) <= 0)
        throw std::runtime_error("EVP_DigestSignInit failed");

    if (EVP_DigestSignUpdate(ctx, signing_input.data(),
                             signing_input.size()) <= 0)
        throw std::runtime_error("EVP_DigestSignUpdate failed");

    size_t sig_len = 0;
    if (EVP_DigestSignFinal(ctx, nullptr, &sig_len) <= 0)
        throw std::runtime_error("EVP_DigestSignFinal (length) failed");

    std::vector<uint8_t> signature(sig_len);
    if (EVP_DigestSignFinal(ctx, signature.data(), &sig_len) <= 0)
        throw std::runtime_error("EVP_DigestSignFinal failed");
    signature.resize(sig_len);

    std::string sig_b64 = base64url_encode(signature.data(), signature.size());

    return signing_input + "." + sig_b64;
}

bool jwt_es256k_verify(const std::string &public_key_pem,
                       const std::string &token)
{
    try {
        auto dot1 = token.find('.');
        if (dot1 == std::string::npos)
            return false;
        auto dot2 = token.find('.', dot1 + 1);
        if (dot2 == std::string::npos)
            return false;

        std::string signing_input = token.substr(0, dot2);
        std::string sig_b64 = token.substr(dot2 + 1);

        auto signature = base64url_decode(sig_b64);
        if (signature.empty())
            return false;

        auto pkey = load_pem_public_key(public_key_pem);

        EVP_MD_CTX *ctx = EVP_MD_CTX_new();
        if (!ctx)
            return false;
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctxGuard(ctx,
                                                                         EVP_MD_CTX_free);

        if (EVP_DigestVerifyInit(ctx, nullptr, EVP_sha256(), nullptr,
                                 pkey.get()) <= 0)
            return false;

        if (EVP_DigestVerifyUpdate(ctx, signing_input.data(),
                                   signing_input.size()) <= 0)
            return false;

        return EVP_DigestVerifyFinal(ctx, signature.data(),
                                     signature.size()) == 1;
    } catch (...) {
        return false;
    }
}

std::string jwt_es256k_get_payload(const std::string &token)
{
    auto dot1 = token.find('.');
    if (dot1 == std::string::npos)
        return "";
    auto dot2 = token.find('.', dot1 + 1);
    if (dot2 == std::string::npos)
        return "";

    std::string payload_b64 = token.substr(dot1 + 1, dot2 - dot1 - 1);
    auto payload = base64url_decode(payload_b64);
    if (payload.empty())
        return "";

    return std::string(reinterpret_cast<const char *>(payload.data()),
                       payload.size());
}
