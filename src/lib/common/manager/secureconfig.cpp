// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "secureconfig.h"

#include "sslcertconf.h"

#include <QStandardPaths>

static std::string getCertFilePath()
{
    auto configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation).toStdString();
    SslCertConf::ins()->generateCertificate(configDir);
    return SslCertConf::ins()->getCertificatePath();
}


namespace {
std::shared_ptr<NetUtil::Asio::SSLContext> makeServerContext(bool pairing)
{
    auto certfile = getCertFilePath();

    auto context = std::make_shared<NetUtil::Asio::SSLContext>(asio::ssl::context::tlsv13);
    context->use_certificate_file(certfile, asio::ssl::context::pem);
    context->use_rsa_private_key_file(certfile, asio::ssl::context::pem);
    context->set_verify_callback(pairing
                                          ? &SslCertConf::verifyPeerCertificateForPinPairing
                                          : &SslCertConf::verifyPeerCertificate);
    const auto verifyMode = static_cast<asio::ssl::verify_mode>(
            static_cast<int>(asio::ssl::verify_peer)
            | static_cast<int>(asio::ssl::verify_fail_if_no_peer_cert));
    context->set_verify_mode(verifyMode);

    return context;
}

std::shared_ptr<NetUtil::Asio::SSLContext> makeClientContext(bool pairing)
{
    auto certfile = getCertFilePath();

    auto context = std::make_shared<NetUtil::Asio::SSLContext>(asio::ssl::context::tlsv13);
    context->use_certificate_file(certfile, asio::ssl::context::pem);
    context->use_rsa_private_key_file(certfile, asio::ssl::context::pem);
    context->set_verify_callback(pairing
                                          ? &SslCertConf::verifyPeerCertificateForPinPairing
                                          : &SslCertConf::verifyPeerCertificate);
    context->set_verify_mode(asio::ssl::verify_peer);

    return context;
}
}   // namespace

std::shared_ptr<NetUtil::Asio::SSLContext> SecureConfig::serverContext()
{
    return makeServerContext(false);
}

std::shared_ptr<NetUtil::Asio::SSLContext> SecureConfig::clientContext()
{
    return makeClientContext(false);
}

std::shared_ptr<NetUtil::Asio::SSLContext> SecureConfig::pairingServerContext()
{
    return makeServerContext(true);
}

std::shared_ptr<NetUtil::Asio::SSLContext> SecureConfig::pairingClientContext()
{
    return makeClientContext(true);
}
