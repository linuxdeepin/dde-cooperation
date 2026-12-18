// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "ipdirect_session.h"
#include "ipdirect_protocol.h"
#include "sessionworker.h"
#include "sessionproto.h"
#include "protoserver.h"
#include "protoclient.h"
#include "asioservice.h"
#include "sslcertconf.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>

namespace {

bool waitFor(const std::function<bool()> &condition, int timeoutMs = 3000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeoutMs)
        QTest::qWait(10);
    return condition();
}

bool fileContains(const QString &path, const std::string &needle)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    return file.readAll().contains(needle.data());
}

std::shared_ptr<NetUtil::Asio::SSLContext> makeContext(const std::string &cert, bool server)
{
    auto ctx = std::make_shared<NetUtil::Asio::SSLContext>(asio::ssl::context::tlsv13);
    ctx->use_certificate_file(cert, asio::ssl::context::pem);
    ctx->use_rsa_private_key_file(cert, asio::ssl::context::pem);
    ctx->set_verify_callback(&SslCertConf::verifyPeerCertificate);
    const auto mode = static_cast<asio::ssl::verify_mode>(
            static_cast<int>(asio::ssl::verify_peer)
            | (server ? static_cast<int>(asio::ssl::verify_fail_if_no_peer_cert) : 0));
    ctx->set_verify_mode(mode);
    return ctx;
}

proto::OriginMessage makeLoginCertMessage()
{
    LoginMessage login;
    login.name = "peer-pc";
    login.auth = "";
    login.method = "cert";
    proto::OriginMessage msg;
    msg.id = FBE::uuid_t("00000000-0000-0000-0000-000000000000");
    msg.mask = REQ_LOGIN;
    msg.json_msg = login.as_json().serialize();
    return msg;
}

std::string responseAuth(const proto::OriginMessage &resp)
{
    picojson::value v;
    if (!picojson::parse(v, resp.json_msg).empty())
        return "";
    LoginMessage msg;
    msg.from_json(v);
    return msg.auth;
}

class IpDirectSessionTest : public ::testing::Test {
protected:
    std::string originalProfile;
    std::unique_ptr<QTemporaryDir> profileDir;

    void SetUp() override
    {
        originalProfile = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation).toStdString();
        profileDir = std::make_unique<QTemporaryDir>();
        ASSERT_TRUE(profileDir->isValid());
        ASSERT_TRUE(SslCertConf::ins()->generateCertificate(profileDir->path().toStdString()));
    }

    void TearDown() override
    {
        SslCertConf::ins()->generateCertificate(originalProfile);
        profileDir.reset();
    }

    QString trustedServersPath() const
    {
        const QDir sslDir(QFileInfo(QString::fromStdString(
                SslCertConf::ins()->getCertificatePath())).absolutePath());
        return sslDir.absoluteFilePath(QStringLiteral("Fingerprints/TrustedServers.txt"));
    }

    QString trustedClientsPath() const
    {
        const QDir sslDir(QFileInfo(QString::fromStdString(
                SslCertConf::ins()->getCertificatePath())).absolutePath());
        return sslDir.absoluteFilePath(QStringLiteral("Fingerprints/TrustedClients.txt"));
    }

    IpDirect::Coordinator::Options coordinatorOptions(quint16 port) const
    {
        IpDirect::Coordinator::Options options;
        options.port = port;
        options.deviceName = QStringLiteral("target-pc");
        options.promptTimeoutMs = 3000;
        options.responseTimeoutMs = 3000;
        options.decisionTimeoutMs = 3000;
        return options;
    }
};

}   // namespace

TEST_F(IpDirectSessionTest, IpDirectFingerprintPinned)
{
    const std::string localFp = SslCertConf::ins()->getFingerPrint();
    ASSERT_FALSE(localFp.empty());

    const quint16 port = static_cast<quint16>(26000 + QRandomGenerator::global()->bounded(1500));
    auto coordinator = std::make_shared<IpDirect::Coordinator>(coordinatorOptions(port));
    ASSERT_TRUE(coordinator->startServer());

    std::mutex mutex;
    bool promptCalled = false;
    QString promptSas;
    bool resolvedCalled = false;
    coordinator->setPolicyHandler([] { return true; });
    coordinator->setPromptHandler([&](const IpDirect::Coordinator::PromptInfo &info) {
        {
            std::lock_guard<std::mutex> locker(mutex);
            promptCalled = true;
            promptSas = info.sas;
        }
        coordinator->respond(info.requestId, true);
    });
    coordinator->setPromptResolvedHandler(
            [&](const IpDirect::Coordinator::PromptInfo &, bool, IpDirect::RejectReason) {
                std::lock_guard<std::mutex> locker(mutex);
                resolvedCalled = true;
            });

    std::atomic<bool> challengeCalled { false };
    std::atomic<bool> resultCalled { false };
    std::string challengeSas;
    bool accepted = false;
    IpDirect::RejectReason reason = IpDirect::RejectReason::InternalError;
    QString serverDevice;
    coordinator->requestConnection(
            QStringLiteral("127.0.0.1"), port, QStringLiteral("requester-pc"),
            [&](const QString &, const QString &, const QString &sas) {
                challengeSas = sas.toStdString();
                challengeCalled.store(true);
            },
            [&](const IpDirect::Coordinator::RequestResult &result) {
                accepted = result.accepted;
                reason = result.reason;
                serverDevice = result.serverDeviceName;
                resultCalled.store(true);
            });

    ASSERT_TRUE(waitFor([&] { return resultCalled.load(); }, 4000));
    EXPECT_TRUE(accepted) << static_cast<int>(reason);
    EXPECT_EQ(serverDevice, QStringLiteral("target-pc"));
    ASSERT_TRUE(waitFor([&] { return resolvedCalled; }));

    {
        std::lock_guard<std::mutex> locker(mutex);
        EXPECT_TRUE(promptCalled);
        EXPECT_EQ(promptSas.toStdString(), challengeSas);
    }
    ASSERT_TRUE(challengeCalled.load());
    EXPECT_TRUE(waitFor([&] { return fileContains(trustedServersPath(), localFp); }));
    EXPECT_TRUE(waitFor([&] { return fileContains(trustedClientsPath(), localFp); }));

    coordinator->stopServer();
}

TEST_F(IpDirectSessionTest, FreshConfigIpDirectFlow)
{
    // A fresh profile has no trusted peer fingerprints.
    EXPECT_FALSE(QFile::exists(trustedServersPath()));
    EXPECT_FALSE(QFile::exists(trustedClientsPath()));

    const std::string localFp = SslCertConf::ins()->getFingerPrint();
    const quint16 port = static_cast<quint16>(28000 + QRandomGenerator::global()->bounded(1500));
    auto coordinator = std::make_shared<IpDirect::Coordinator>(coordinatorOptions(port));
    ASSERT_TRUE(coordinator->startServer());

    std::atomic<int> promptCalls { 0 };
    std::atomic<int> resolvedCalls { 0 };
    coordinator->setPolicyHandler([] { return true; });
    coordinator->setPromptHandler([&](const IpDirect::Coordinator::PromptInfo &info) {
        promptCalls.fetch_add(1);
        coordinator->respond(info.requestId, true);
    });
    coordinator->setPromptResolvedHandler(
            [&](const IpDirect::Coordinator::PromptInfo &, bool accepted, IpDirect::RejectReason) {
                if (accepted)
                    resolvedCalls.fetch_add(1);
            });

    std::atomic<bool> resultCalled { false };
    IpDirect::Coordinator::RequestResult result;
    coordinator->requestConnection(
            QStringLiteral("127.0.0.1"), port, QStringLiteral("requester-pc"),
            {},
            [&](const IpDirect::Coordinator::RequestResult &value) {
                result = value;
                resultCalled.store(true);
            });

    ASSERT_TRUE(waitFor([&] { return resultCalled.load(); }, 4000));
    EXPECT_TRUE(result.accepted);
    EXPECT_EQ(promptCalls.load(), 1);
    ASSERT_TRUE(waitFor([&] { return resolvedCalls.load() == 1; }));
    EXPECT_TRUE(QFile::exists(trustedServersPath()));
    EXPECT_TRUE(QFile::exists(trustedClientsPath()));
    EXPECT_TRUE(fileContains(trustedServersPath(), localFp));
    EXPECT_TRUE(fileContains(trustedClientsPath(), localFp));
    EXPECT_EQ(coordinator->pendingPromptCount(), 0);

    coordinator->stopServer();
}

TEST_F(IpDirectSessionTest, OneWayTcpDirectConnect)
{
    const quint16 port = static_cast<quint16>(30000 + QRandomGenerator::global()->bounded(1500));
    auto coordinator = std::make_shared<IpDirect::Coordinator>(coordinatorOptions(port));
    ASSERT_TRUE(coordinator->startServer());

    std::mutex mutex;
    QString sourceIp;
    std::string promptSas;
    coordinator->setPolicyHandler([] { return true; });
    coordinator->setPromptHandler([&](const IpDirect::Coordinator::PromptInfo &info) {
        {
            std::lock_guard<std::mutex> locker(mutex);
            sourceIp = info.sourceIp;
            promptSas = info.sas.toStdString();
        }
        coordinator->respond(info.requestId, true);
    });

    std::atomic<bool> resultCalled { false };
    bool accepted = false;
    std::string resultSas;
    coordinator->requestConnection(
            QStringLiteral("127.0.0.1"), port, QStringLiteral("requester-pc"),
            {},
            [&](const IpDirect::Coordinator::RequestResult &result) {
                accepted = result.accepted;
                resultSas = result.sas.toStdString();
                resultCalled.store(true);
            });

    ASSERT_TRUE(waitFor([&] { return resultCalled.load(); }, 4000));
    EXPECT_TRUE(accepted);
    {
        std::lock_guard<std::mutex> locker(mutex);
        // The target sees the requester's socket address; only the requester
        // dials out (requester -> target TCP direct connection).
        EXPECT_EQ(sourceIp, QStringLiteral("127.0.0.1"));
        EXPECT_EQ(promptSas, resultSas);
    }
    EXPECT_FALSE(coordinator->isRequesting());
    coordinator->stopServer();
}

TEST_F(IpDirectSessionTest, TrustedCertLogin)
{
    const std::string localFp = SslCertConf::ins()->getFingerPrint();
    ASSERT_FALSE(localFp.empty());

    auto worker = std::make_shared<SessionWorker>();
    worker->updatePincode("2468");

    // 1) Direct call without any TLS peer certificate record must fail closed.
    proto::OriginMessage resp;
    worker->onReceivedMessage("no-cert", "127.0.0.1", makeLoginCertMessage(), &resp);
    EXPECT_TRUE(responseAuth(resp).empty());

    // 2) A recorded but untrusted certificate fingerprint is rejected.
    worker->onPeerCertificate("untrusted", "127.0.0.1",
                              "v2:sha256:" + std::string(64, 'f'));
    resp = proto::OriginMessage();
    worker->onReceivedMessage("untrusted", "127.0.0.1", makeLoginCertMessage(), &resp);
    EXPECT_TRUE(responseAuth(resp).empty());

    // 3) A trusted certificate allows login without any PIN.
    worker->onPeerCertificate("trusted", "127.0.0.1", localFp);
    resp = proto::OriginMessage();
    worker->onReceivedMessage("trusted", "127.0.0.1", makeLoginCertMessage(), &resp);
    EXPECT_FALSE(responseAuth(resp).empty());

    proto::OriginMessage freeResp;
    FreeSpaceMessage fs;
    fs.total = 1;
    fs.free = 1;
    proto::OriginMessage freeReq;
    freeReq.id = FBE::uuid_t("00000000-0000-0000-0000-000000000001");
    freeReq.mask = REQ_FREE_SPACE;
    freeReq.json_msg = fs.as_json().serialize();
    worker->onReceivedMessage("trusted", "127.0.0.1", freeReq, &freeResp);
    EXPECT_EQ(freeResp.mask, DO_SUCCESS);
    EXPECT_FALSE(freeResp.json_msg.empty());

    // 4) Real TLS server handshake records the peer certificate and accepts
    // the certificate login through the same callback path.
    auto service = std::make_shared<AsioService>();
    service->Start();
    const std::string cert = SslCertConf::ins()->getCertificatePath();
    std::shared_ptr<ProtoServer> server;
    quint16 port = 0;
    bool started = false;
    for (int attempt = 0; attempt < 20 && !started; ++attempt) {
        port = static_cast<quint16>(31000 + QRandomGenerator::global()->bounded(1500));
        server = std::make_shared<ProtoServer>(service, makeContext(cert, true), port);
        server->SetupReuseAddress(true);
        server->SetupReusePort(true);
        server->setCallbacks(worker);
        started = server->Start();
    }
    ASSERT_TRUE(started);
    worker->_server = server;

    auto client = std::make_shared<ProtoClient>(service, makeContext(cert, false),
                                                "127.0.0.1", port);
    client->ConnectAsync();
    ASSERT_TRUE(waitFor([&] { return client->IsHandshaked(); }));

    std::string sessionId;
    ASSERT_TRUE(waitFor([&] {
        std::unique_lock<std::shared_mutex> locker(server->_sessionids_lock);
        if (server->_session_ids.empty())
            return false;
        sessionId = server->_session_ids.begin()->second.string();
        return true;
    }));
    ASSERT_TRUE(waitFor([&] { return worker->sessionHasTrustedCertificate(sessionId); }));

    proto::OriginMessage tlsLoginResp;
    worker->onReceivedMessage(sessionId, "127.0.0.1", makeLoginCertMessage(), &tlsLoginResp);
    EXPECT_FALSE(responseAuth(tlsLoginResp).empty());

    // PIN login still works for non-certificate peers.
    proto::OriginMessage pinResp;
    LoginMessage pinLogin;
    pinLogin.name = "pin-peer";
    pinLogin.auth = QByteArray("2468").toBase64().toStdString();
    proto::OriginMessage pinReq;
    pinReq.id = FBE::uuid_t("00000000-0000-0000-0000-000000000002");
    pinReq.mask = REQ_LOGIN;
    pinReq.json_msg = pinLogin.as_json().serialize();
    worker->onReceivedMessage("pin-session", "127.0.0.1", pinReq, &pinResp);
    EXPECT_FALSE(responseAuth(pinResp).empty());

    client->DisconnectAndStop();
    server->Stop();
    worker->_server.reset();
    service->Stop();
    worker->stop();
}

TEST_F(IpDirectSessionTest, PairedReconnectNoPrompt)
{
    const std::string localFp = SslCertConf::ins()->getFingerPrint();
    const quint16 directPort = static_cast<quint16>(32000 + QRandomGenerator::global()->bounded(1500));
    auto coordinator = std::make_shared<IpDirect::Coordinator>(coordinatorOptions(directPort));
    ASSERT_TRUE(coordinator->startServer());

    std::atomic<int> promptCalls { 0 };
    coordinator->setPolicyHandler([] { return true; });
    coordinator->setPromptHandler([&](const IpDirect::Coordinator::PromptInfo &info) {
        promptCalls.fetch_add(1);
        coordinator->respond(info.requestId, true);
    });

    std::atomic<bool> paired { false };
    bool accepted = false;
    coordinator->requestConnection(
            QStringLiteral("127.0.0.1"), directPort, QStringLiteral("requester-pc"),
            {},
            [&](const IpDirect::Coordinator::RequestResult &result) {
                accepted = result.accepted;
                paired.store(true);
            });
    ASSERT_TRUE(waitFor([&] { return paired.load(); }, 4000));
    ASSERT_TRUE(accepted);
    EXPECT_EQ(promptCalls.load(), 1);
    ASSERT_TRUE(waitFor([&] { return fileContains(trustedServersPath(), localFp); }));
    ASSERT_TRUE(waitFor([&] { return fileContains(trustedClientsPath(), localFp); }));

    // After pairing, normal strict-TLS sessions authenticate via the pinned
    // certificate; reconnecting again must not trigger another IP direct prompt.
    auto worker = std::make_shared<SessionWorker>();
    auto service = std::make_shared<AsioService>();
    service->Start();
    const std::string cert = SslCertConf::ins()->getCertificatePath();
    std::shared_ptr<ProtoServer> server;
    quint16 sessionPort = 0;
    bool started = false;
    for (int attempt = 0; attempt < 20 && !started; ++attempt) {
        sessionPort = static_cast<quint16>(33000 + QRandomGenerator::global()->bounded(1500));
        server = std::make_shared<ProtoServer>(service, makeContext(cert, true), sessionPort);
        server->SetupReuseAddress(true);
        server->SetupReusePort(true);
        server->setCallbacks(worker);
        started = server->Start();
    }
    ASSERT_TRUE(started);
    worker->_server = server;

    auto loginOnce = [&](const std::string &connectId, std::string *sessionOut) -> bool {
        auto client = std::make_shared<ProtoClient>(service, makeContext(cert, false),
                                                    "127.0.0.1", sessionPort);
        client->ConnectAsync();
        if (!waitFor([&] { return client->IsHandshaked(); }))
            return false;
        std::string sessionId;
        if (!waitFor([&] {
                std::unique_lock<std::shared_mutex> locker(server->_sessionids_lock);
                if (server->_session_ids.empty())
                    return false;
                sessionId = server->_session_ids.begin()->second.string();
                return true;
            })) {
            return false;
        }
        if (!waitFor([&] { return worker->sessionHasTrustedCertificate(sessionId); }))
            return false;
        proto::OriginMessage resp;
        worker->onReceivedMessage(sessionId, "127.0.0.1", makeLoginCertMessage(), &resp);
        const bool ok = !responseAuth(resp).empty();
        client->DisconnectAndStop();
        if (sessionOut)
            *sessionOut = sessionId;
        EXPECT_TRUE(waitFor([&] {
            std::unique_lock<std::shared_mutex> locker(server->_sessionids_lock);
            return server->_session_ids.empty();
        }));
        Q_UNUSED(connectId);
        return ok;
    };

    std::string firstSession;
    ASSERT_TRUE(loginOnce("first", &firstSession));
    std::string secondSession;
    ASSERT_TRUE(loginOnce("reconnect", &secondSession));
    EXPECT_NE(firstSession, secondSession);
    // No additional IP direct prompt happened for the trusted reconnects.
    EXPECT_EQ(promptCalls.load(), 1);

    server->Stop();
    worker->_server.reset();
    service->Stop();
    worker->stop();
    coordinator->stopServer();
}
