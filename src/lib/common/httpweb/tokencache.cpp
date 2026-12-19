// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tokencache.h"
#include "filesystem/path.h"
#include "jwtutil.h"

#ifndef PICOJSON_USE_INT64
#define PICOJSON_USE_INT64
#endif
#include <picojson/picojson.h>

#include <openssl/bio.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <chrono>
#include <memory>
#include <random>
#include <algorithm>
#include <cstdlib>

namespace {

// Token generation can be forced back to the pre-DTP2 shape for compatibility
// tests and for rolling back a deployment without downgrading the binary.
bool advertiseDtp()
{
    const char *value = std::getenv("DDE_COOPERATION_HTTPWEB_TOKEN_DTP");
    return !(value && std::string(value) == "0");
}

std::string dtpClaimJson()
{
#ifdef HTTPWEB_HAVE_ZSTD
    return R"({"v":2,"codecs":["zstd","deflate"]})";
#else
    return R"({"v":2,"codecs":["deflate"]})";
#endif
}

} // namespace

TokenCache::Es256kKeyPair TokenCache::generateEs256kKeyPair()
{
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, nullptr);
    if (!ctx) {
        throw std::runtime_error("EVP_PKEY_CTX_new_id failed");
    }
    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> ctxGuard(ctx, EVP_PKEY_CTX_free);

    if (EVP_PKEY_keygen_init(ctx) <= 0) {
        throw std::runtime_error("EVP_PKEY_keygen_init failed");
    }
    if (EVP_PKEY_CTX_set_ec_paramgen_curve_nid(ctx, NID_secp256k1) <= 0) {
        throw std::runtime_error("EVP_PKEY_CTX_set_ec_paramgen_curve_nid failed");
    }

    EVP_PKEY *pkey = nullptr;
    if (EVP_PKEY_keygen(ctx, &pkey) <= 0 || !pkey) {
        throw std::runtime_error("EVP_PKEY_keygen failed");
    }
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> pkeyGuard(pkey, EVP_PKEY_free);

    BIO *bioPriv = BIO_new(BIO_s_mem());
    if (!bioPriv) {
        throw std::runtime_error("BIO_new for private key failed");
    }
    std::unique_ptr<BIO, decltype(&BIO_free)> bioPrivGuard(bioPriv, BIO_free);
    if (PEM_write_bio_PrivateKey(bioPriv, pkey, nullptr, nullptr, 0, nullptr, nullptr) <= 0) {
        throw std::runtime_error("PEM_write_bio_PrivateKey failed");
    }
    char *privData = nullptr;
    long privLen = BIO_get_mem_data(bioPriv, &privData);

    BIO *bioPub = BIO_new(BIO_s_mem());
    if (!bioPub) {
        throw std::runtime_error("BIO_new for public key failed");
    }
    std::unique_ptr<BIO, decltype(&BIO_free)> bioPubGuard(bioPub, BIO_free);
    if (PEM_write_bio_PUBKEY(bioPub, pkey) <= 0) {
        throw std::runtime_error("PEM_write_bio_PUBKEY failed");
    }
    char *pubData = nullptr;
    long pubLen = BIO_get_mem_data(bioPub, &pubData);

    return {std::string(privData, privLen), std::string(pubData, pubLen)};
}

std::string TokenCache::genToken(std::string info, bool includeDtp)
{
    Es256kKeyPair keyPair;
    try {
        keyPair = generateEs256kKeyPair();
    } catch (const std::exception &ex) {
        std::cout << "Failed to generate ES256k key pair: " << ex.what() << std::endl;
        return "";
    } catch (...) {
        std::cout << "Unknown exception during ES256k key generation" << std::endl;
        return "";
    }

    static thread_local std::mt19937_64 rng(std::random_device{}());
    auto now = std::chrono::system_clock::now();
    auto jti = std::to_string(now.time_since_epoch().count()) + "-" + std::to_string(rng());

    constexpr auto expiry = std::chrono::seconds{36000};

    auto iat = std::chrono::duration_cast<std::chrono::seconds>(
                   now.time_since_epoch()).count();
    auto exp = iat + expiry.count();

    picojson::object payload_obj;
    payload_obj["iss"] = picojson::value("deepin");
    payload_obj["typ"] = picojson::value("JWT");
    payload_obj["jti"] = picojson::value(jti);
    payload_obj["iat"] = picojson::value(static_cast<int64_t>(iat));
    payload_obj["exp"] = picojson::value(static_cast<int64_t>(exp));
    payload_obj["web"] = picojson::value(info);
    if (includeDtp && advertiseDtp())
        payload_obj["dtp"] = picojson::value(dtpClaimJson());

    std::string payload_json = picojson::value(payload_obj).serialize();

    auto token = jwt_es256k_sign(keyPair.privateKey, keyPair.publicKey, payload_json);

    keyPair.expireTime = now + expiry;

    std::lock_guard<std::mutex> lock(_cache_lock);
    cleanupExpiredTokens();

    constexpr size_t MAX_CACHE_SIZE = 600;
    if (_cache.size() >= MAX_CACHE_SIZE) {
        auto oldest = std::min_element(_cache.begin(), _cache.end(),
            [](const auto &a, const auto &b) {
                return a.second.expireTime < b.second.expireTime;
            });
        if (oldest != _cache.end()) {
            _cache.erase(oldest);
        }
    }

    _cache[jti] = std::move(keyPair);

    return token;
}

bool TokenCache::verifyToken(std::string &token)
{
    try {
        std::string payload_json = jwt_es256k_get_payload(token);
        if (payload_json.empty())
            return false;

        picojson::value payload;
        std::string err = picojson::parse(payload, payload_json);
        if (!err.empty())
            return false;

        if (!payload.is<picojson::object>())
            return false;
        const auto &obj = payload.get<picojson::object>();

        auto it_jti = obj.find("jti");
        if (it_jti == obj.end() || !it_jti->second.is<std::string>())
            return false;
        auto jti = it_jti->second.get<std::string>();

        auto it_iss = obj.find("iss");
        if (it_iss == obj.end() || !it_iss->second.is<std::string>())
            return false;
        if (it_iss->second.get<std::string>() != "deepin")
            return false;

        auto it_exp = obj.find("exp");
        if (it_exp == obj.end() || !it_exp->second.is<double>())
            return false;
        const auto nowSeconds = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
        if (static_cast<int64_t>(it_exp->second.get<double>()) <= nowSeconds)
            return false;

        std::lock_guard<std::mutex> lock(_cache_lock);
        cleanupExpiredTokens();
        auto it = _cache.find(jti);
        if (it == _cache.end()) {
            return false;
        }

        return jwt_es256k_verify(it->second.publicKey, token);
    } catch (const std::exception& ex) {
        std::cout << "Error: " << ex.what() << std::endl;
        return false;
    } catch (...) {
        return false;
    }

    return true;
}

bool TokenCache::verifyToken(std::string &token, const std::string &resource)
{
    if (!verifyToken(token))
        return false;
    if (resource.empty())
        return true;
    try {
        const auto webs = getWebfromToken(token);
        for (const auto &web : webs) {
            if (web.empty())
                continue;
            if (resource == web)
                return true;
            if (resource.size() > web.size() && resource.compare(0, web.size(), web) == 0
                && (resource[web.size()] == '/' || web.back() == '/'))
                return true;
        }
    } catch (...) {
    }
    return false;
}

void TokenCache::cleanupExpiredTokens()
{
    auto now = std::chrono::system_clock::now();
    for (auto it = _cache.begin(); it != _cache.end(); ) {
        if (it->second.expireTime <= now) {
            it = _cache.erase(it);
        } else {
            ++it;
        }
    }
}

void TokenCache::clearTokens()
{
    std::lock_guard<std::mutex> lock(_cache_lock);
    _cache.clear();
}

namespace {

// Shared structural validation for client-side hints. The token arrives from
// an authenticated peer session; signature verification remains on the
// sender's FileServer, which owns the ephemeral signing key cache.
bool parseClientTokenPayload(const std::string &token, picojson::object *claims)
{
    const std::size_t firstDot = token.find('.');
    if (firstDot == std::string::npos || firstDot == 0)
        return false;
    const std::size_t secondDot = token.find('.', firstDot + 1);
    if (secondDot == std::string::npos || secondDot == firstDot + 1
        || secondDot + 1 >= token.size())
        return false;
    if (token.find('.', secondDot + 1) != std::string::npos)
        return false;

    const std::string payload_json = jwt_es256k_get_payload(token);
    if (payload_json.empty())
        return false;

    picojson::value payload;
    if (!picojson::parse(payload, payload_json).empty() || !payload.is<picojson::object>())
        return false;
    const auto &obj = payload.get<picojson::object>();

    auto iss = obj.find("iss");
    if (iss == obj.end() || !iss->second.is<std::string>()
        || iss->second.get<std::string>() != "deepin")
        return false;
    auto typ = obj.find("typ");
    if (typ == obj.end() || !typ->second.is<std::string>()
        || typ->second.get<std::string>() != "JWT")
        return false;
    auto jti = obj.find("jti");
    if (jti == obj.end() || !jti->second.is<std::string>()
        || jti->second.get<std::string>().empty())
        return false;
    auto exp = obj.find("exp");
    if (exp == obj.end() || !exp->second.is<double>())
        return false;
    const auto nowSeconds = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    if (static_cast<int64_t>(exp->second.get<double>()) <= nowSeconds)
        return false;

    *claims = obj;
    return true;
}

bool isSafeClientWebName(const std::string &name)
{
    if (name.empty() || name.size() > 4096)
        return false;
    if (name.front() == '/' || name.front() == '\\')
        return false;
    for (const unsigned char c : name) {
        if (c < 0x20 || c == 0x7f || c == '\\' || c == ':')
            return false;
    }
    std::size_t pos = 0;
    while (pos <= name.size()) {
        const std::size_t slash = name.find('/', pos);
        const std::string segment = slash == std::string::npos
                ? name.substr(pos)
                : name.substr(pos, slash - pos);
        if (segment == "..")
            return false;
        if (slash == std::string::npos)
            break;
        pos = slash + 1;
    }
    return true;
}

} // namespace

std::vector<std::string> TokenCache::getWebfromTokenForClient(const std::string &token)
{
    std::vector<std::string> web_vector;
    if (token.empty())
        throw std::invalid_argument("invalid JWT token");

    picojson::object obj;
    if (!parseClientTokenPayload(token, &obj))
        throw std::invalid_argument("invalid JWT token");

    auto it_web = obj.find("web");
    if (it_web == obj.end() || !it_web->second.is<std::string>())
        return web_vector;

    picojson::value v;
    std::string err = picojson::parse(v, it_web->second.get<std::string>());
    if (!err.empty() || !v.is<picojson::array>())
        throw std::invalid_argument("invalid JWT web claim");

    for (const auto &entry : v.get<picojson::array>()) {
        if (!entry.is<std::string>())
            throw std::invalid_argument("invalid JWT web entry");
        const std::string name = entry.get<std::string>();
        if (!isSafeClientWebName(name))
            throw std::invalid_argument("unsafe JWT web entry");
        web_vector.push_back(name);
    }
    return web_vector;
}

TokenCache::DtpCapability TokenCache::getDtpFromTokenForClient(const std::string &token) const
{
    DtpCapability capability;
    try {
        picojson::object payload_obj;
        if (!parseClientTokenPayload(token, &payload_obj))
            return capability;
        auto dtp = payload_obj.find("dtp");
        if (dtp == payload_obj.end() || !dtp->second.is<std::string>())
            return capability;

        picojson::value value;
        const std::string error = picojson::parse(value, dtp->second.get<std::string>());
        if (!error.empty() || !value.is<picojson::object>())
            return capability;

        const auto &object = value.get<picojson::object>();
        auto version = object.find("v");
        if (version != object.end() && version->second.is<double>())
            capability.version = static_cast<int>(version->second.get<double>());
        auto codecs = object.find("codecs");
        if (codecs != object.end() && codecs->second.is<picojson::array>()) {
            for (const auto &codec : codecs->second.get<picojson::array>()) {
                if (codec.is<std::string>())
                    capability.codecs.push_back(codec.get<std::string>());
            }
        }
        capability.present = true;
    } catch (...) {
        capability = DtpCapability {};
    }
    return capability;
}

std::vector<std::string> TokenCache::getWebfromToken(const std::string &token)
{
    std::vector<std::string> web_vector;

    // Never trust unverified claims: verify signature, issuer and expiry first.
    std::string verified = token;
    if (!verifyToken(verified))
        throw std::invalid_argument("invalid JWT token");

    std::string payload_json = jwt_es256k_get_payload(token);
    if (payload_json.empty())
        throw std::invalid_argument("invalid JWT token");

    picojson::value payload;
    std::string err = picojson::parse(payload, payload_json);
    if (!err.empty())
        throw std::runtime_error("invalid JWT payload: " + err);

    try {
        if (!payload.is<picojson::object>())
            return web_vector;
        const auto &obj = payload.get<picojson::object>();

        auto it_web = obj.find("web");
        if (it_web == obj.end() || !it_web->second.is<std::string>())
            return web_vector;

        const auto web_array = it_web->second.get<std::string>();

        picojson::value v;
        err = picojson::parse(v, web_array);
        if (!err.empty()) {
            std::cout << "json parse error:" << v << std::endl;
            return web_vector;
        }

        for(const auto& name : v.get<picojson::array>()) {
            web_vector.push_back(name.get<std::string>());
        }
    } catch (const std::exception& ex) {
        std::cout << "Error: " << ex.what() << std::endl;
    }
    
    return web_vector;
}

TokenCache::DtpCapability TokenCache::getDtpFromToken(const std::string &token) const
{
    DtpCapability capability;
    try {
        std::string verified = token;
        if (!const_cast<TokenCache *>(this)->verifyToken(verified))
            return capability;
        const std::string payload_json = jwt_es256k_get_payload(token);
        if (payload_json.empty())
            return capability;

        picojson::value payload;
        if (!picojson::parse(payload, payload_json).empty() || !payload.is<picojson::object>())
            return capability;

        const auto &payload_obj = payload.get<picojson::object>();
        auto dtp = payload_obj.find("dtp");
        if (dtp == payload_obj.end() || !dtp->second.is<std::string>())
            return capability;

        const std::string claim = dtp->second.get<std::string>();

        picojson::value value;
        const std::string error = picojson::parse(value, claim);
        if (!error.empty() || !value.is<picojson::object>())
            return capability;

        const auto &object = value.get<picojson::object>();
        auto version = object.find("v");
        if (version != object.end() && version->second.is<double>())
            capability.version = static_cast<int>(version->second.get<double>());

        auto codecs = object.find("codecs");
        if (codecs != object.end() && codecs->second.is<picojson::array>()) {
            for (const auto &codec : codecs->second.get<picojson::array>()) {
                if (codec.is<std::string>())
                    capability.codecs.push_back(codec.get<std::string>());
            }
        }
        capability.present = true;
    } catch (...) {
        capability = DtpCapability {};
    }
    return capability;
}
