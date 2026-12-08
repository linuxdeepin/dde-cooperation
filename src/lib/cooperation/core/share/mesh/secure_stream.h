// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <asio/asio.h>

#include <openssl/ssl.h>

#include <filesystem>
#include <memory>
#include <string>

namespace coop {
namespace share {
namespace mesh {

// Paths and local identity of the TLS profile. They intentionally
// match sslconf so existing certificates and trust databases keep
// working without migration.
struct TlsProfile {
    std::string profileDir;
    std::filesystem::path certificate;
    std::filesystem::path trustedServers;
    std::filesystem::path trustedClients;
    std::string localFingerprint; // v2:<algo>:<hex> database line
};

using TlsStream = asio::ssl::stream<asio::ip::tcp::socket>;

// Only encrypted sessions are supported. A false crypto flag is a hard
// failure (fail closed), never a plaintext fallback.
bool requireEncryption(bool cryptoEnabled, std::string *error);

// Generate/reuse <profile>/SSL/Barrier.pem and resolve the trust database
// paths. Not thread-safe because SslCertConf stores the active profile
// globally; call once while starting a session.
bool prepareTlsProfile(const std::string &profileDir, TlsProfile &profile,
                       std::string *error);

// Create a TLS context for one endpoint. Both sides request the peer
// certificate; CA-chain verification is delegated to the fingerprint check
// below (the legacy protocol uses self-signed certificates).
std::shared_ptr<asio::ssl::context> createTlsContext(bool server, const TlsProfile &profile,
                                                     std::string *error);

// "peer fingerprint (SHA1): ... (SHA256): ..." or an empty string when the
// peer did not present a certificate.
std::string peerFingerprintLog(SSL *ssl);

// Compare the peer certificate's SHA-256 fingerprint with `trustedDb`.
// On success `fingerprintLog` receives the same text the legacy implementation logs.
bool verifyPeerFingerprint(SSL *ssl, const std::filesystem::path &trustedDb,
                           std::string *fingerprintLog, std::string *error);

} // namespace mesh
} // namespace share
} // namespace coop
