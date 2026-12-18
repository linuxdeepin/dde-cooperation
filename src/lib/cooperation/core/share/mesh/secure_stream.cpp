// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "secure_stream.h"

#include "datadirectories.h"
#include "fingerprintdatabase.h"
#include "secureutils.h"
#include "sslcertconf.h"

#include <openssl/x509.h>

#include <utility>

namespace coop {
namespace share {
namespace mesh {

namespace {

bool errorOut(std::string *error, std::string message)
{
    if (error)
        *error = std::move(message);
    return false;
}

int ignoreCertificateChain(int, X509_STORE_CTX *)
{
    // The legacy protocol uses self-signed certificates and verifies the peer by its
    // SHA-256 fingerprint instead of a CA chain.
    return 1;
}

X509 *peerCertificate(SSL *ssl)
{
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
    return SSL_get1_peer_certificate(ssl);
#else
    return SSL_get_peer_certificate(ssl);
#endif
}

std::string fingerprintLogFor(X509 *certificate)
{
    try {
        const auto sha1 = sslconf::get_ssl_cert_fingerprint(certificate, sslconf::FingerprintType::SHA1);
        const auto sha256 = sslconf::get_ssl_cert_fingerprint(certificate,
                                                             sslconf::FingerprintType::SHA256);
        return "peer fingerprint (SHA1): " + sslconf::format_ssl_fingerprint(sha1.data)
               + " (SHA256): " + sslconf::format_ssl_fingerprint(sha256.data);
    } catch (const std::exception &) {
        return std::string();
    }
}

} // namespace

bool requireEncryption(bool cryptoEnabled, std::string *error)
{
    if (!cryptoEnabled)
        return errorOut(error, "plaintext connections are not supported; TLS is required");
    if (error)
        error->clear();
    return true;
}

bool prepareTlsProfile(const std::string &profileDir, TlsProfile &profile, std::string *error)
{
    if (profileDir.empty())
        return errorOut(error, "empty TLS profile directory");

    SslCertConf *certConf = SslCertConf::ins();
    if (!certConf->generateCertificate(profileDir))
        return errorOut(error, "failed to generate or load the local TLS certificate");

    TlsProfile result;
    result.profileDir = profileDir;
    result.certificate = sslconf::DataDirectories::ssl_certificate_path();
    result.trustedServers = sslconf::DataDirectories::trusted_servers_ssl_fingerprints_path();
    result.trustedClients = sslconf::DataDirectories::trusted_clients_ssl_fingerprints_path();
    result.localFingerprint = certConf->getFingerPrint();

    if (result.certificate.empty() || !std::filesystem::exists(result.certificate))
        return errorOut(error, "TLS certificate does not exist: " + result.certificate.string());
    if (result.localFingerprint.empty())
        return errorOut(error, "failed to compute the local TLS fingerprint");

    profile = std::move(result);
    return true;
}

std::shared_ptr<asio::ssl::context> createTlsContext(bool server, const TlsProfile &profile,
                                                     std::string *error)
{
    auto context = std::make_shared<asio::ssl::context>(
            server ? asio::ssl::method::tls_server : asio::ssl::method::tls_client);

    asio::error_code ec;
    context->use_certificate_file(profile.certificate.string(), asio::ssl::file_format::pem, ec);
    if (ec)
        return errorOut(error, "failed to load TLS certificate: " + ec.message()), nullptr;

    context->use_private_key_file(profile.certificate.string(), asio::ssl::file_format::pem, ec);
    if (ec)
        return errorOut(error, "failed to load TLS private key: " + ec.message()), nullptr;

    // Request the peer certificate on both sides; trust is decided below by
    // comparing its SHA-256 fingerprint with the trust database.
    const auto mode = static_cast<asio::ssl::verify_mode>(
            static_cast<int>(asio::ssl::verify_mode::peer)
            | static_cast<int>(asio::ssl::verify_mode::fail_if_no_peer_cert));
    context->set_verify_mode(mode, ec);
    if (ec)
        return errorOut(error, "failed to set TLS verification mode: " + ec.message()), nullptr;
    context->set_verify_callback(&ignoreCertificateChain);

    return context;
}

std::string peerFingerprintLog(SSL *ssl)
{
    if (!ssl)
        return std::string();
    X509 *certificate = peerCertificate(ssl);
    if (!certificate)
        return std::string();
    const std::string log = fingerprintLogFor(certificate);
    X509_free(certificate);
    return log;
}

bool verifyPeerFingerprint(SSL *ssl, const std::filesystem::path &trustedDb,
                           std::string *fingerprintLog, std::string *error)
{
    if (!ssl)
        return errorOut(error, "TLS stream is not initialized");

    X509 *certificate = peerCertificate(ssl);
    if (!certificate)
        return errorOut(error, "peer did not present a TLS certificate");

    // The chain is intentionally ignored for these self-signed certificates;
    // still enforce validity period and key usage for the peer's TLS role.
    const sslconf::CertificateRole peerRole = SSL_is_server(ssl)
            ? sslconf::CertificateRole::Client
            : sslconf::CertificateRole::Server;
    std::string certificateError;
    if (!sslconf::check_certificate_for_role(certificate, peerRole, &certificateError)) {
        X509_free(certificate);
        return errorOut(error, "peer certificate rejected: " + certificateError);
    }

    sslconf::FingerprintData sha256;
    try {
        sha256 = sslconf::get_ssl_cert_fingerprint(certificate, sslconf::FingerprintType::SHA256);
        if (fingerprintLog)
            *fingerprintLog = fingerprintLogFor(certificate);
    } catch (const std::exception &e) {
        X509_free(certificate);
        return errorOut(error, std::string("failed to read peer certificate: ") + e.what());
    }
    X509_free(certificate);

    if (!sha256.valid())
        return errorOut(error, "peer certificate has no SHA-256 fingerprint");

    sslconf::FingerprintDatabase database;
    database.read(trustedDb);
    if (database.fingerprints().empty())
        return errorOut(error, "no trusted fingerprints in " + trustedDb.string());

    if (!database.is_trusted(sha256)) {
        return errorOut(error, "peer fingerprint is not trusted: "
                                       + sslconf::format_ssl_fingerprint(sha256.data));
    }
    return true;
}

} // namespace mesh
} // namespace share
} // namespace coop
