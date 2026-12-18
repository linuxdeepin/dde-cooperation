// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "sslcertconf.h"
#include "datadirectories.h"
#include "filesystem.h"
#include "fingerprintdatabase.h"
#include "secureutils.h"

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <sys/stat.h>

namespace {

std::string makeSecureTempDir(const char *tmpl)
{
    char buf[256];
    std::snprintf(buf, sizeof(buf), "/tmp/%s_XXXXXX", tmpl);
    char *result = mkdtemp(buf);
    if (!result) {
        throw std::runtime_error(std::string("Failed to create temp dir: ") + tmpl);
    }
    return std::string(result);
}

struct TestCertParams {
    long notBeforeOffsetSec { 0 };
    long notAfterOffsetSec { 365L * 24 * 3600 };
    bool includeKeyUsage { true };
    const char *keyUsage { "critical,digitalSignature,keyEncipherment" };
    bool includeEku { true };
    const char *extKeyUsage { "serverAuth,clientAuth" };
};

void addExtension(X509 *cert, X509V3_CTX *ctx, int nid, const char *value)
{
    X509_EXTENSION *ext = X509V3_EXT_conf_nid(nullptr, ctx, nid, value);
    if (!ext) {
        throw std::runtime_error("failed to create certificate extension");
    }
    const bool ok = X509_add_ext(cert, ext, -1) == 1;
    X509_EXTENSION_free(ext);
    if (!ok) {
        throw std::runtime_error("failed to add certificate extension");
    }
}

X509 *makeTestCertificate(const TestCertParams &params)
{
    EVP_PKEY *key = EVP_PKEY_new();
    if (!key)
        return nullptr;
    RSA *rsa = RSA_generate_key(2048, RSA_F4, nullptr, nullptr);
    if (!rsa) {
        EVP_PKEY_free(key);
        return nullptr;
    }
    EVP_PKEY_assign_RSA(key, rsa);

    X509 *cert = X509_new();
    if (!cert) {
        EVP_PKEY_free(key);
        return nullptr;
    }
    X509_set_version(cert, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
    X509_gmtime_adj(X509_get_notBefore(cert), params.notBeforeOffsetSec);
    X509_gmtime_adj(X509_get_notAfter(cert), params.notAfterOffsetSec);
    X509_set_pubkey(cert, key);

    X509_NAME *name = X509_get_subject_name(cert);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                               reinterpret_cast<const unsigned char *>("test"),
                               -1, -1, 0);
    X509_set_issuer_name(cert, name);

    X509V3_CTX v3ctx;
    X509V3_set_ctx_nodb(&v3ctx);
    X509V3_set_ctx(&v3ctx, cert, cert, nullptr, nullptr, 0);
    try {
        addExtension(cert, &v3ctx, NID_basic_constraints, "critical,CA:FALSE");
        if (params.includeKeyUsage)
            addExtension(cert, &v3ctx, NID_key_usage, params.keyUsage);
        if (params.includeEku)
            addExtension(cert, &v3ctx, NID_ext_key_usage, params.extKeyUsage);
    } catch (...) {
        X509_free(cert);
        EVP_PKEY_free(key);
        return nullptr;
    }

    if (X509_sign(cert, key, EVP_sha256()) <= 0) {
        X509_free(cert);
        EVP_PKEY_free(key);
        return nullptr;
    }
    EVP_PKEY_free(key);
    return cert;
}

class CertTrustHardeningTest : public ::testing::Test {
protected:
    std::string tmpDir;

    void SetUp() override
    {
        tmpDir = makeSecureTempDir("sslconf_trust");
        sslconf::fs::create_directories(sslconf::fs::u8path(tmpDir));
    }

    void TearDown() override
    {
        sslconf::fs::remove_all(sslconf::fs::u8path(tmpDir));
        sslconf::DataDirectories::profile(sslconf::fs::u8path(""));
    }

    sslconf::fs::path profilePath(const char *name) const
    {
        return sslconf::fs::u8path(tmpDir) / name;
    }

    static std::string fakeFingerprint(char digit)
    {
        return "v2:sha256:" + std::string(64, digit);
    }
};

}   // namespace

TEST_F(CertTrustHardeningTest, CertValidityCheck)
{
    X509 *valid = makeTestCertificate(TestCertParams {});
    ASSERT_NE(valid, nullptr);
    std::string reason;
    EXPECT_TRUE(SslCertConf::isCertificateValidForRole(
            valid, SslCertConf::TrustRole::Server, &reason));
    EXPECT_TRUE(SslCertConf::isCertificateValidForRole(
            valid, SslCertConf::TrustRole::Client, &reason));
    X509_free(valid);

    TestCertParams expiredParams;
    expiredParams.notBeforeOffsetSec = -7200;
    expiredParams.notAfterOffsetSec = -3600;
    X509 *expired = makeTestCertificate(expiredParams);
    ASSERT_NE(expired, nullptr);
    reason.clear();
    EXPECT_FALSE(SslCertConf::isCertificateValidForRole(
            expired, SslCertConf::TrustRole::Server, &reason));
    EXPECT_NE(reason.find("expired"), std::string::npos);
    X509_free(expired);

    TestCertParams futureParams;
    futureParams.notBeforeOffsetSec = 3600;
    futureParams.notAfterOffsetSec = 7200;
    X509 *future = makeTestCertificate(futureParams);
    ASSERT_NE(future, nullptr);
    reason.clear();
    EXPECT_FALSE(SslCertConf::isCertificateValidForRole(
            future, SslCertConf::TrustRole::Client, &reason));
    EXPECT_NE(reason.find("not yet valid"), std::string::npos);
    X509_free(future);
}

TEST_F(CertTrustHardeningTest, CertKeyUsageCheck)
{
    TestCertParams serverOnly;
    serverOnly.extKeyUsage = "serverAuth";
    X509 *serverCert = makeTestCertificate(serverOnly);
    ASSERT_NE(serverCert, nullptr);
    std::string reason;
    EXPECT_TRUE(SslCertConf::isCertificateValidForRole(
            serverCert, SslCertConf::TrustRole::Server, &reason));
    reason.clear();
    EXPECT_FALSE(SslCertConf::isCertificateValidForRole(
            serverCert, SslCertConf::TrustRole::Client, &reason));
    EXPECT_NE(reason.find("clientAuth"), std::string::npos);
    X509_free(serverCert);

    TestCertParams clientOnly;
    clientOnly.extKeyUsage = "clientAuth";
    X509 *clientCert = makeTestCertificate(clientOnly);
    ASSERT_NE(clientCert, nullptr);
    reason.clear();
    EXPECT_FALSE(SslCertConf::isCertificateValidForRole(
            clientCert, SslCertConf::TrustRole::Server, &reason));
    EXPECT_NE(reason.find("serverAuth"), std::string::npos);
    reason.clear();
    EXPECT_TRUE(SslCertConf::isCertificateValidForRole(
            clientCert, SslCertConf::TrustRole::Client, &reason));
    X509_free(clientCert);

    TestCertParams noDigitalSignature;
    noDigitalSignature.keyUsage = "critical,keyEncipherment";
    X509 *noSigCert = makeTestCertificate(noDigitalSignature);
    ASSERT_NE(noSigCert, nullptr);
    reason.clear();
    EXPECT_FALSE(SslCertConf::isCertificateValidForRole(
            noSigCert, SslCertConf::TrustRole::Server, &reason));
    EXPECT_NE(reason.find("digitalSignature"), std::string::npos);
    X509_free(noSigCert);

    TestCertParams noKeyUsage;
    noKeyUsage.includeKeyUsage = false;
    X509 *noKuCert = makeTestCertificate(noKeyUsage);
    ASSERT_NE(noKuCert, nullptr);
    reason.clear();
    EXPECT_FALSE(SslCertConf::isCertificateValidForRole(
            noKuCert, SslCertConf::TrustRole::Client, &reason));
    EXPECT_NE(reason.find("key usage"), std::string::npos);
    X509_free(noKuCert);

    TestCertParams noEku;
    noEku.includeEku = false;
    X509 *noEkuCert = makeTestCertificate(noEku);
    ASSERT_NE(noEkuCert, nullptr);
    reason.clear();
    EXPECT_FALSE(SslCertConf::isCertificateValidForRole(
            noEkuCert, SslCertConf::TrustRole::Server, &reason));
    EXPECT_NE(reason.find("extended key usage"), std::string::npos);
    X509_free(noEkuCert);
}

TEST_F(CertTrustHardeningTest, TrustRoleSeparation)
{
    const auto profile = profilePath("profile_separation");
    SslCertConf *conf = SslCertConf::ins();
    ASSERT_TRUE(conf->generateCertificate(profile.u8string()));

    const std::string peerFp = fakeFingerprint('a');
    conf->writeTrustPrint(true, peerFp);
    EXPECT_TRUE(conf->isTrustedFingerprintForRole(peerFp, SslCertConf::TrustRole::Server));
    EXPECT_FALSE(conf->isTrustedFingerprintForRole(peerFp, SslCertConf::TrustRole::Client));
    // Legacy check remains a union for callers that only need a summary.
    EXPECT_TRUE(conf->isTrustedFingerprint(peerFp));

    const std::string clientFp = fakeFingerprint('b');
    conf->writeTrustPrint(false, clientFp);
    EXPECT_TRUE(conf->isTrustedFingerprintForRole(clientFp, SslCertConf::TrustRole::Client));
    EXPECT_FALSE(conf->isTrustedFingerprintForRole(clientFp, SslCertConf::TrustRole::Server));

    // Our own certificate is acceptable in both roles.
    const std::string local = conf->getFingerPrint();
    ASSERT_FALSE(local.empty());
    EXPECT_TRUE(conf->isTrustedFingerprintForRole(local, SslCertConf::TrustRole::Server));
    EXPECT_TRUE(conf->isTrustedFingerprintForRole(local, SslCertConf::TrustRole::Client));
}

TEST_F(CertTrustHardeningTest, TrustRevocation)
{
    const auto profile = profilePath("profile_revocation");
    SslCertConf *conf = SslCertConf::ins();
    ASSERT_TRUE(conf->generateCertificate(profile.u8string()));
    const std::string oldFp = conf->getFingerPrint();
    ASSERT_FALSE(oldFp.empty());

    const std::string peerFp = fakeFingerprint('c');
    conf->writeTrustPrint(true, peerFp);
    ASSERT_TRUE(conf->isTrustedFingerprintForRole(peerFp, SslCertConf::TrustRole::Server));
    EXPECT_TRUE(conf->revokeTrustPrint(true, peerFp));
    EXPECT_FALSE(conf->isTrustedFingerprintForRole(peerFp, SslCertConf::TrustRole::Server));
    // Revoking an unknown/already-removed fingerprint reports no change.
    EXPECT_FALSE(conf->revokeTrustPrint(true, peerFp));

    // Rotation installs a fresh certificate and fingerprint; the old local
    // fingerprint is no longer trusted.
    ASSERT_TRUE(conf->rotateCertificate(profile.u8string()));
    const std::string newFp = conf->getFingerPrint();
    ASSERT_FALSE(newFp.empty());
    EXPECT_NE(newFp, oldFp);
    EXPECT_FALSE(conf->isTrustedFingerprintForRole(oldFp, SslCertConf::TrustRole::Server));
    EXPECT_FALSE(conf->isTrustedFingerprintForRole(oldFp, SslCertConf::TrustRole::Client));
    EXPECT_TRUE(conf->isTrustedFingerprintForRole(newFp, SslCertConf::TrustRole::Server));
    EXPECT_TRUE(conf->isTrustedFingerprintForRole(newFp, SslCertConf::TrustRole::Client));

    // The rotated certificate is still valid for both TLS roles.
    const std::string newFpLine = sslconf::FingerprintDatabase::to_db_line(
            sslconf::get_pem_file_cert_fingerprint(conf->getCertificatePath(),
                                                   sslconf::FingerprintType::SHA256));
    EXPECT_EQ(newFpLine, newFp);
}

TEST_F(CertTrustHardeningTest, PrivateKeyPermissions)
{
    const auto profile = profilePath("profile_permissions");
    SslCertConf *conf = SslCertConf::ins();
    ASSERT_TRUE(conf->generateCertificate(profile.u8string()));
    const sslconf::fs::path certPath = sslconf::DataDirectories::ssl_certificate_path();
    ASSERT_TRUE(sslconf::fs::exists(certPath));
    EXPECT_TRUE(sslconf::has_owner_only_permissions(certPath));

    const std::string peerFp = fakeFingerprint('d');
    conf->writeTrustPrint(true, peerFp);
    EXPECT_TRUE(sslconf::has_owner_only_permissions(
            sslconf::DataDirectories::trusted_servers_ssl_fingerprints_path()));

#ifndef _WIN32
    struct stat st {};
    ASSERT_EQ(::stat(certPath.native().c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0600);
    struct stat dirSt {};
    ASSERT_EQ(::stat(certPath.parent_path().native().c_str(), &dirSt), 0);
    EXPECT_EQ(dirSt.st_mode & 0777, 0700);

    // Loosen permissions manually; loading the certificate again tightens them.
    ASSERT_EQ(::chmod(certPath.native().c_str(), 0644), 0);
    ASSERT_TRUE(conf->generateCertificate(profile.u8string()));
    ASSERT_EQ(::stat(certPath.native().c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0600);
#endif
}

TEST_F(CertTrustHardeningTest, WindowsPrivateKeyAcl)
{
    const auto path = sslconf::fs::u8path(tmpDir) / "acl_private.pem";
    sslconf::write_file(path, "private-key", 11);
    EXPECT_TRUE(sslconf::has_owner_only_permissions(path));

#ifdef _WIN32
    // The owner-only protected DACL is idempotent when re-applied.
    EXPECT_NO_THROW(sslconf::enforce_private_file_permissions(path));
    EXPECT_TRUE(sslconf::has_owner_only_permissions(path));
#else
    // POSIX equivalent of the Windows ACL check: tighten 0644 back to 0600.
    ASSERT_EQ(::chmod(path.native().c_str(), 0644), 0);
    EXPECT_FALSE(sslconf::has_owner_only_permissions(path));
    EXPECT_NO_THROW(sslconf::enforce_private_file_permissions(path));
    EXPECT_TRUE(sslconf::has_owner_only_permissions(path));
#endif
}
