// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef JWTUTIL_H
#define JWTUTIL_H

#include <string>

// Self-implemented JWT ES256K (ECDSA with secp256k1 + SHA-256) utilities.
// Replaces the jwt-cpp third-party library for the subset of functionality
// used by TokenCache: sign, verify, and extract-payload.

// Creates a signed JWT token.
//   private_key_pem: PEM-encoded EC private key (secp256k1)
//   public_key_pem:  PEM-encoded EC public key (secp256k1)
//   payload_json:    JSON string for the JWT payload (claims)
// Returns the compact JWT: base64url(header).base64url(payload).base64url(signature)
std::string jwt_es256k_sign(const std::string& private_key_pem,
                            const std::string& public_key_pem,
                            const std::string& payload_json);

// Verifies a JWT token's ES256K signature.
//   public_key_pem: PEM-encoded EC public key (secp256k1)
//   token:          compact JWT string
// Returns true if the signature is valid.
bool jwt_es256k_verify(const std::string& public_key_pem,
                       const std::string& token);

// Extracts the payload JSON from a JWT token without signature verification.
//   token: compact JWT string
// Returns the decoded payload JSON string, or empty string on error.
std::string jwt_es256k_get_payload(const std::string& token);

#endif // JWTUTIL_H
