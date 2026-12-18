// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "manager/secureconfig.h"
#include "protoserver.h"
#include "protoclient.h"
#include "asioservice.h"
#include "sslcertconf.h"

#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <sys/stat.h>

namespace {
class ServerCallbacks : public SessionCallInterface
{
public:
    void onReceivedMessage(const proto::OriginMessage &request, proto::OriginMessage *response) override
    {
        response->id = request.id;
        response->mask = request.mask;
        response->json_msg = R"({"ok":true})";
    }
    bool onStateChanged(int, std::string &) override { return false; }
};
}

TEST(SecureConfigSecurityTest, UntrustedPeerCertificateRejected)
{
    const std::string originalProfile =
            QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation).toStdString();
    struct RestoreProfile {
        std::string profile;
        ~RestoreProfile() { SslCertConf::ins()->generateCertificate(profile); }
    } restore { originalProfile };

    QTemporaryDir profileA;
    QTemporaryDir profileB;
    ASSERT_TRUE(profileA.isValid());
    ASSERT_TRUE(profileB.isValid());

    ASSERT_TRUE(SslCertConf::ins()->generateCertificate(profileA.path().toStdString()));
    const std::string certA = SslCertConf::ins()->getCertificatePath();
    const std::string fpA = SslCertConf::ins()->getFingerPrint();

    ASSERT_TRUE(SslCertConf::ins()->generateCertificate(profileB.path().toStdString()));
    const std::string certB = SslCertConf::ins()->getCertificatePath();
    const std::string fpB = SslCertConf::ins()->getFingerPrint();
    ASSERT_FALSE(fpA.empty());
    ASSERT_FALSE(fpB.empty());
    EXPECT_NE(fpA, fpB);

    auto makeContext = [](const std::string &cert, bool server) {
        auto ctx = std::make_shared<NetUtil::Asio::SSLContext>(asio::ssl::context::tlsv13);
        ctx->use_certificate_file(cert, asio::ssl::context::pem);
        ctx->use_rsa_private_key_file(cert, asio::ssl::context::pem);
        ctx->set_verify_callback(&SslCertConf::verifyPeerCertificate);
        auto mode = static_cast<asio::ssl::verify_mode>(static_cast<int>(asio::ssl::verify_peer)
                | (server ? static_cast<int>(asio::ssl::verify_fail_if_no_peer_cert) : 0));
        ctx->set_verify_mode(mode);
        return ctx;
    };

    // Current trust profile is B; server presents certificate A, which is not
    // in B's local/trusted fingerprint databases.
    auto serverContext = makeContext(certA, true);
    auto clientContext = makeContext(certB, false);

    auto service = std::make_shared<AsioService>();
    service->Start();
    int port = 21000 + QRandomGenerator::global()->bounded(1000);
    auto server = std::make_shared<ProtoServer>(service, serverContext, port);
    server->SetupReuseAddress(true);
    server->SetupReusePort(true);
    server->setCallbacks(std::make_shared<ServerCallbacks>());
    ASSERT_TRUE(server->Start());

    auto client = std::make_shared<ProtoClient>(service, clientContext, "127.0.0.1", port);
    client->ConnectAsync();
    QTest::qWait(500);
    EXPECT_FALSE(client->IsHandshaked());

    client->DisconnectAndStop();
    server->Stop();
    service->Stop();
}

TEST(SecureConfigSecurityTest, LocalCertificateIsTrusted)
{
    ASSERT_TRUE(SslCertConf::ins()->generateCertificate(
            QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation).toStdString()));
    const std::string local = SslCertConf::ins()->getFingerPrint();
    ASSERT_FALSE(local.empty());
    EXPECT_TRUE(SslCertConf::ins()->isTrustedFingerprint(local));
    EXPECT_FALSE(SslCertConf::ins()->isTrustedFingerprint("v2:sha256:deadbeef"));
    EXPECT_FALSE(SslCertConf::ins()->isTrustedFingerprint(""));
#ifndef _WIN32
    const std::string certPath = SslCertConf::ins()->getCertificatePath();
    struct stat st {};
    ASSERT_EQ(::stat(certPath.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0600);
#endif
}
