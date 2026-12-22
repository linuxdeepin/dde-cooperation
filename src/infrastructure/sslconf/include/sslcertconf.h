// SPDX-FileCopyrightText: 2025 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef SSLCERTCONF_H
#define SSLCERTCONF_H

#include <string>

#include <filesystem>

struct x509_store_ctx_st;
typedef struct x509_store_ctx_st X509_STORE_CTX;
struct x509_st;
typedef struct x509_st X509;

namespace gfs = std::filesystem;

class SslCertConf
{
public:
    enum class TrustRole {
        Server,   // peer is trusted/verified in the TLS server role
        Client,   // peer is trusted/verified in the TLS client role
    };

    static SslCertConf *ins();

    bool generateCertificate(const std::string &profile);
    // Force generation of a fresh local certificate/key (e.g. after expiry or
    // a suspected key compromise) and update the local fingerprint.
    bool rotateCertificate(const std::string &profile);
    std::string getCertificatePath();
    std::string getFingerPrint();
    void writeTrustPrint(bool server, const std::string &print);
    // Remove a fingerprint from TrustedServers/TrustedClients. Returns true
    // when an entry was removed and the database rewritten.
    bool revokeTrustPrint(bool server, const std::string &print);

    // Legacy union check across Local/TrustedServers/TrustedClients. Prefer
    // the role-specific variant for authorization decisions.
    bool isTrustedFingerprint(const std::string &fingerprintLine) const;
    // Role-isolated check: token in Local or the role's database only.
    bool isTrustedFingerprintForRole(const std::string &fingerprintLine, TrustRole role) const;

    // Validate certificate validity period and key usage/EKU for a peer role.
    static bool isCertificateValidForRole(X509 *cert, TrustRole role,
                                          std::string *reason = nullptr);
    // Compute the v2:sha256 database fingerprint line of an X509 certificate.
    static std::string fingerprintOfCertificate(X509 *cert);

    // OpenSSL verify callback used with verify_peer: pins self-signed peer
    // certificates against the role-specific fingerprint trust database and
    // checks validity/key usage. The local SSL role determines the peer role.
    static int verifyPeerCertificate(int preverify_ok, X509_STORE_CTX *ctx);
    static int verifyPeerCertificateForRole(int preverify_ok, X509_STORE_CTX *ctx,
                                            TrustRole role);
    // Used only by the data-transfer PIN pairing process: validates certificate
    // validity/key usage but defers trust to the pairing PIN + certificate
    // pinning after a successful PIN login.
    static int verifyPeerCertificateForPinPairing(int preverify_ok, X509_STORE_CTX *ctx);

private:
    SslCertConf();

    bool generate_fingerprint(const gfs::path &cert_path);

    bool is_certificate_valid(const gfs::path &path);

    std::string _fingerPrint { "" };
};

#endif
