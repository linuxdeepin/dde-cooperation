// SPDX-FileCopyrightText: 2025 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef SSLCERTCONF_H
#define SSLCERTCONF_H

#include <string>

#include <filesystem>

struct x509_store_ctx_st;
typedef struct x509_store_ctx_st X509_STORE_CTX;

namespace gfs = std::filesystem;

class SslCertConf
{
public:
    static SslCertConf *ins();

    bool generateCertificate(const std::string &profile);
    std::string getCertificatePath();
    std::string getFingerPrint();
    void writeTrustPrint(bool server, const std::string &print);

    // Return true when a certificate fingerprint (db line) is locally trusted:
    // our own certificate or an entry in Local/TrustedServers/TrustedClients.
    bool isTrustedFingerprint(const std::string &fingerprintLine) const;

    // OpenSSL verify callback used with verify_peer: pins self-signed peer
    // certificates against the fingerprint trust databases.
    static int verifyPeerCertificate(int preverify_ok, X509_STORE_CTX *ctx);

private:
    SslCertConf();

    bool generate_fingerprint(const gfs::path &cert_path);

    bool is_certificate_valid(const gfs::path &path);

    std::string _fingerPrint { "" };
};

#endif
