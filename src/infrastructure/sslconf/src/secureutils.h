// SPDX-FileCopyrightText: 2025 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef SSLCONF_SECUREUTILS_H
#define SSLCONF_SECUREUTILS_H

#include "fingerprintdata.h"

#include <openssl/ossl_typ.h>
#include <cstdint>
#include <string>
#include <vector>

namespace sslconf {

// Role a peer certificate is being validated for during a TLS handshake.
enum class CertificateRole {
    Server,   // peer acts as TLS server (we are the client)
    Client,   // peer acts as TLS client (we are the server)
};

// Validate the certificate validity period (notBefore/notAfter) against the
// current UTC time. Self-signed pinned certificates do not have a trusted CA
// chain, so validity and purpose must be checked explicitly.
bool check_certificate_validity(X509* cert, std::string* reason = nullptr);

// Validate keyUsage (digitalSignature) and extendedKeyUsage for the given role.
bool check_certificate_key_usage(X509* cert, CertificateRole role,
                                 std::string* reason = nullptr);

// Combined validity + key usage check used by TLS fingerprint pinning.
bool check_certificate_for_role(X509* cert, CertificateRole role,
                                std::string* reason = nullptr);

std::string format_ssl_fingerprint(const std::vector<std::uint8_t>& fingerprint,
                                   bool separator = true);
std::string format_ssl_fingerprint_columns(const std::vector<uint8_t>& fingerprint);

FingerprintData get_ssl_cert_fingerprint(X509* cert, FingerprintType type);

FingerprintData get_pem_file_cert_fingerprint(const std::string& path, FingerprintType type);

void generate_pem_self_signed_cert(const std::string& path);

std::string create_fingerprint_randomart(const std::vector<std::uint8_t>& dgst_raw);

} // namespace sslconf

#endif
