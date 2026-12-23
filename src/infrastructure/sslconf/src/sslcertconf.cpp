// SPDX-FileCopyrightText: 2025 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "include/sslcertconf.h"
#include "datadirectories.h"
#include "finally.h"
#include "filesystem.h"
#include "fingerprintdatabase.h"
#include "secureutils.h"

#include <iostream>
#include <stdexcept>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>


namespace {

bool migrate_legacy_certificate(const sslconf::fs::path &legacy_path,
                                const sslconf::fs::path &cert_path)
{
    std::error_code ec;
    if (!sslconf::fs::exists(legacy_path))
        return false;
    try {
        auto cert_dir = cert_path.parent_path();
        if (!sslconf::fs::exists(cert_dir)) {
            sslconf::fs::create_directories(cert_dir);
        }
        sslconf::enforce_private_directory_permissions(cert_dir);

        // Remove an invalid modern file first so the rename/copy can replace it.
        if (sslconf::fs::exists(cert_path))
            sslconf::fs::remove(cert_path, ec);
        ec.clear();
        sslconf::fs::rename(legacy_path, cert_path, ec);
        if (ec) {
            ec.clear();
            sslconf::fs::copy_file(legacy_path, cert_path,
                                   sslconf::fs::copy_options::overwrite_existing, ec);
            if (ec)
                throw std::runtime_error("copy failed: " + ec.message());
            std::error_code removeEc;
            sslconf::fs::remove(legacy_path, removeEc);
        }
        sslconf::enforce_private_file_permissions(cert_path);
        return true;
    } catch (const std::exception &e) {
        std::cout << "Could not migrate legacy certificate " << legacy_path.u8string()
                  << " to " << cert_path.u8string() << ": " << e.what() << std::endl;
        return false;
    }
}

}   // namespace

SslCertConf *SslCertConf::ins()
{
    static SslCertConf ins;
    return &ins;
}

bool SslCertConf::generateCertificate(const std::string &profile)
{
    // first set the default profile
    auto profile_path = sslconf::fs::u8path(profile.c_str());
    sslconf::DataDirectories::profile(profile_path);

    // check and create a self sign cert
    auto cert_path = sslconf::DataDirectories::ssl_certificate_path();
    const auto legacy_path = sslconf::DataDirectories::legacy_ssl_certificate_path();
    if (!sslconf::fs::exists(cert_path) || !is_certificate_valid(cert_path)) {
        // One-time migration from the legacy Barrier-named certificate file:
        // keep the exact same key material so existing fingerprint trust stays
        // valid after the rename.
        if (sslconf::fs::exists(legacy_path) && is_certificate_valid(legacy_path)) {
            if (!migrate_legacy_certificate(legacy_path, cert_path))
                return false;
        } else {
            try {
                auto cert_dir = cert_path.parent_path();
                if (!sslconf::fs::exists(cert_dir)) {
                    sslconf::fs::create_directories(cert_dir);
                }
                sslconf::enforce_private_directory_permissions(cert_dir);

                sslconf::generate_pem_self_signed_cert(cert_path.u8string());
            }  catch (const std::exception &e) {
                std::cout << "SSL tool failed: " << e.what() << std::endl;
                return false;
            }

            //std::cout << "SSL certificate generated." << std::endl;
        }
    }
    try {
        // Tighten existing installations as well as newly generated keys.
        sslconf::enforce_private_file_permissions(cert_path);
        sslconf::enforce_private_directory_permissions(cert_path.parent_path());
    } catch (const std::exception &e) {
        std::cout << "Could not secure certificate permissions: " << e.what() << std::endl;
        return false;
    }

    // gen the fingerprint by cert.
    return generate_fingerprint(cert_path);
}

bool SslCertConf::rotateCertificate(const std::string &profile)
{
    auto profile_path = sslconf::fs::u8path(profile.c_str());
    sslconf::DataDirectories::profile(profile_path);
    auto cert_path = sslconf::DataDirectories::ssl_certificate_path();
    const auto legacy_path = sslconf::DataDirectories::legacy_ssl_certificate_path();
    std::error_code ec;
    sslconf::fs::remove(cert_path, ec);
    // Also remove the legacy Barrier-named file; otherwise generateCertificate
    // would migrate it back and rotation would reuse the old key.
    sslconf::fs::remove(legacy_path, ec);
    if (sslconf::fs::exists(cert_path) || sslconf::fs::exists(legacy_path)) {
        std::cout << "Could not remove old certificate for rotation: " << cert_path.u8string()
                  << std::endl;
        return false;
    }
    return generateCertificate(profile);
}

std::string SslCertConf::getCertificatePath()
{
    return sslconf::DataDirectories::ssl_certificate_path().u8string();
}

std::string SslCertConf::getFingerPrint()
{
    return _fingerPrint;
}

void SslCertConf::writeTrustPrint(bool server, const std::string &print)
{
    auto trust_path = sslconf::DataDirectories::local_ssl_fingerprints_path(); //default: Local
    if (server) {
        trust_path = sslconf::DataDirectories::trusted_servers_ssl_fingerprints_path();
    } else {
        trust_path = sslconf::DataDirectories::trusted_clients_ssl_fingerprints_path();
    }
    auto trust_dir = trust_path.parent_path();
    if (!sslconf::fs::exists(trust_dir)) {
        sslconf::fs::create_directories(trust_dir);
    }
    try {
        sslconf::enforce_private_directory_permissions(trust_dir);
    } catch (const std::exception &e) {
        std::cout << "Could not secure trust directory permissions: " << e.what() << std::endl;
    }

    sslconf::FingerprintDatabase db;
    auto sha256 = db.parse_db_line(print);
    if (!sha256.valid())
        return;
    db.add_trusted(sha256);
    db.write(trust_path);
}

bool SslCertConf::revokeTrustPrint(bool server, const std::string &print)
{
    auto trust_path = server ? sslconf::DataDirectories::trusted_servers_ssl_fingerprints_path()
                             : sslconf::DataDirectories::trusted_clients_ssl_fingerprints_path();
    if (!sslconf::fs::exists(trust_path))
        return false;

    sslconf::FingerprintDatabase db;
    db.read(trust_path);
    const auto fingerprint = db.parse_db_line(print);
    if (!fingerprint.valid() || !db.remove_trusted(fingerprint))
        return false;
    db.write(trust_path);
    return true;
}

SslCertConf::SslCertConf()
{
}

bool SslCertConf::isTrustedFingerprint(const std::string &fingerprintLine) const
{
    return isTrustedFingerprintForRole(fingerprintLine, TrustRole::Server)
            || isTrustedFingerprintForRole(fingerprintLine, TrustRole::Client);
}

bool SslCertConf::isTrustedFingerprintForRole(const std::string &fingerprintLine,
                                              TrustRole role) const
{
    if (fingerprintLine.empty())
        return false;
    if (!_fingerPrint.empty() && fingerprintLine == _fingerPrint)
        return true;
    const auto fp = sslconf::FingerprintDatabase::parse_db_line(fingerprintLine);
    if (!fp.valid())
        return false;
    const auto contains = [&fp](const gfs::path &path) {
        if (!sslconf::fs::exists(path))
            return false;
        sslconf::FingerprintDatabase db;
        db.read(path);
        return db.is_trusted(fp);
    };
    if (contains(sslconf::DataDirectories::local_ssl_fingerprints_path()))
        return true;
    const auto &rolePath = (role == TrustRole::Server)
            ? sslconf::DataDirectories::trusted_servers_ssl_fingerprints_path()
            : sslconf::DataDirectories::trusted_clients_ssl_fingerprints_path();
    return contains(rolePath);
}

bool SslCertConf::isCertificateValidForRole(X509 *cert, TrustRole role, std::string *reason)
{
    return sslconf::check_certificate_for_role(
            cert,
            role == TrustRole::Server ? sslconf::CertificateRole::Server
                                      : sslconf::CertificateRole::Client,
            reason);
}

std::string SslCertConf::fingerprintOfCertificate(X509 *cert)
{
    if (!cert)
        return {};
    try {
        const auto fp = sslconf::get_ssl_cert_fingerprint(cert, sslconf::FingerprintType::SHA256);
        return sslconf::FingerprintDatabase::to_db_line(fp);
    } catch (...) {
        return {};
    }
}

int SslCertConf::verifyPeerCertificateForRole(int preverify_ok, X509_STORE_CTX *ctx,
                                              TrustRole role)
{
    (void)preverify_ok;
    if (!ctx)
        return 0;
    X509 *cert = X509_STORE_CTX_get_current_cert(ctx);
    if (!cert)
        return 0;
    try {
        if (!isCertificateValidForRole(cert, role))
            return 0;
        const auto fp = sslconf::get_ssl_cert_fingerprint(cert, sslconf::FingerprintType::SHA256);
        const std::string line = sslconf::FingerprintDatabase::to_db_line(fp);
        return SslCertConf::ins()->isTrustedFingerprintForRole(line, role) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

int SslCertConf::verifyPeerCertificate(int preverify_ok, X509_STORE_CTX *ctx)
{
    // Determine the peer's role from the local TLS side: a local server is
    // verifying a client certificate and vice versa.
    TrustRole role = TrustRole::Server;
    if (ctx) {
        const int exIndex = SSL_get_ex_data_X509_STORE_CTX_idx();
        if (exIndex >= 0) {
            SSL *ssl = static_cast<SSL *>(X509_STORE_CTX_get_ex_data(ctx, exIndex));
            if (ssl && SSL_is_server(ssl))
                role = TrustRole::Client;
        }
    }
    return verifyPeerCertificateForRole(preverify_ok, ctx, role);
}

int SslCertConf::verifyPeerCertificateForPinPairing(int preverify_ok, X509_STORE_CTX *ctx)
{
    (void)preverify_ok;
    if (!ctx)
        return 0;
    X509 *cert = X509_STORE_CTX_get_current_cert(ctx);
    if (!cert)
        return 0;
    TrustRole role = TrustRole::Server;
    const int exIndex = SSL_get_ex_data_X509_STORE_CTX_idx();
    if (exIndex >= 0) {
        SSL *ssl = static_cast<SSL *>(X509_STORE_CTX_get_ex_data(ctx, exIndex));
        if (ssl && SSL_is_server(ssl))
            role = TrustRole::Client;
    }
    try {
        return isCertificateValidForRole(cert, role) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

bool SslCertConf::generate_fingerprint(const gfs::path &cert_path)
{
    try {
        sslconf::FingerprintDatabase db;
        auto sha256 = sslconf::get_pem_file_cert_fingerprint(cert_path.u8string(),
                                                             sslconf::FingerprintType::SHA256);

        _fingerPrint = db.to_db_line(sha256);

        //std::cout << "SSL fingerprint generated: " << _fingerPrint << std::endl;

    } catch (const std::exception &e) {
        std::cout << "Failed to find SSL fingerprint. " << e.what() << std::endl;
        return false;
    }

    return true;
}

bool SslCertConf::is_certificate_valid(const gfs::path &path)
{
    OpenSSL_add_all_algorithms();
    ERR_load_crypto_strings();

    std::string pem;
    try {
        pem = sslconf::read_file(path);
    } catch (const std::exception &e) {
        std::cout << "Could not read default certificate file: " << e.what() << std::endl;
        return false;
    }

    BIO *bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
    if (!bio) {
        std::cout << "Could not allocate certificate buffer." << std::endl;
        return false;
    }
    auto bio_free = sslconf::finally([bio]() { BIO_free(bio); });

    auto *cert = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr);
    if (!cert) {
        std::cout << "Error loading default certificate file to memory." << std::endl;
        return false;
    }
    auto cert_free = sslconf::finally([cert]() { X509_free(cert); });

    auto *pubkey = X509_get_pubkey(cert);
    if (!pubkey) {
        std::cout << "Default certificate key file does not contain valid public key" << std::endl;
        return false;
    }
    auto pubkey_free = sslconf::finally([pubkey]() { EVP_PKEY_free(pubkey); });

    auto type = EVP_PKEY_type(EVP_PKEY_id(pubkey));
    if (type != EVP_PKEY_RSA && type != EVP_PKEY_DSA) {
        std::cout << "Public key in default certificate key file is not RSA or DSA" << std::endl;
        return false;
    }

    auto bits = EVP_PKEY_bits(pubkey);
    if (bits < 2048) {
        // We could have small keys in old installations
        std::cout << "Public key in default certificate key file is too small." << std::endl;
        return false;
    }

    std::string reason;
    if (!sslconf::check_certificate_for_role(cert, sslconf::CertificateRole::Server, &reason)
        || !sslconf::check_certificate_for_role(cert, sslconf::CertificateRole::Client, &reason)) {
        std::cout << "Default certificate is no longer valid: " << reason << std::endl;
        return false;
    }

    return true;
}
