// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include "sessionworker.h"
#include "sessionproto.h"
#include "tunnelproto.h"
#include "manager/secureconfig.h"
#include "protoserver.h"
#include "protoclient.h"
#include "asioservice.h"
#include "sslcertconf.h"
#include "fbe_protocol.h"
#include "proto_final_protocol.h"

#include <QAbstractSocket>
#include <QByteArray>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTest>
#include <QMessageAuthenticationCode>
#include <QCryptographicHash>

#include <cstring>
#include <functional>
#include <memory>
#include <shared_mutex>
#include <string>
#include <vector>

namespace {
bool waitFor(const std::function<bool()> &condition, int timeoutMs = 3000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeoutMs)
        QTest::qWait(10);
    return condition();
}

void ensureDefaultCertificate()
{
    SslCertConf::ins()->generateCertificate(
            QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation).toStdString());
}

proto::OriginMessage makeMsg(int mask, const std::string &json,
                             const std::string &id = "00000000-0000-0000-0000-000000000000")
{
    proto::OriginMessage msg;
    msg.id = FBE::uuid_t(id);
    msg.mask = mask;
    msg.json_msg = json;
    return msg;
}

std::string loginJson(const QString &pin)
{
    LoginMessage lm;
    lm.name = "peer-test";
    lm.auth = QByteArray(pin.toUtf8()).toBase64().toStdString();
    return lm.as_json().serialize();
}

std::string responseAuth(const proto::OriginMessage &resp)
{
    picojson::value v;
    const std::string err = picojson::parse(v, resp.json_msg);
    if (!err.empty())
        return "";
    LoginMessage msg;
    msg.from_json(v);
    return msg.auth;
}
}   // namespace

class SessionAuthSecurityTest : public ::testing::Test {
protected:
    std::shared_ptr<SessionWorker> worker;

    void SetUp() override
    {
        worker = std::make_shared<SessionWorker>();
    }
    void TearDown() override
    {
        if (worker) {
            worker->stop();
            worker.reset();
        }
    }

    proto::OriginMessage loginOn(const std::string &sid, const QString &pin = QStringLiteral("2468"))
    {
        worker->updatePincode(pin);
        proto::OriginMessage resp;
        auto req = makeMsg(REQ_LOGIN, loginJson(pin));
        worker->onReceivedMessage(sid, "127.0.0.1", req, &resp);
        return resp;
    }
};

TEST_F(SessionAuthSecurityTest, UnauthenticatedRpcRejected)
{
    worker->updatePincode("2468");
    const int masks[] = { REQ_FREE_SPACE, REQ_TRANS_DATAS, REQ_TRANS_CANCLE,
                          INFO_TRANS_COUNT, CAST_INFO, 99999 };
    QSignalSpy transSpy(worker.get(), &SessionWorker::onTransData);
    for (int mask : masks) {
        proto::OriginMessage resp;
        auto req = makeMsg(mask, R"({"id":"1","names":["a"],"token":"x","flag":true,"size":1})");
        worker->onReceivedMessage("unauth-session", "127.0.0.1", req, &resp);
        EXPECT_EQ(resp.mask, DO_FAILED) << "mask=" << mask;
        EXPECT_TRUE(resp.json_msg.empty()) << "mask=" << mask;
    }
    EXPECT_EQ(transSpy.count(), 0);
}

TEST_F(SessionAuthSecurityTest, EmptyPinAndEmptyAuthRejected)
{
    // Empty saved PIN must fail closed.
    proto::OriginMessage resp;
    auto emptyLogin = makeMsg(REQ_LOGIN, loginJson(""));
    worker->onReceivedMessage("s0", "127.0.0.1", emptyLogin, &resp);
    EXPECT_TRUE(responseAuth(resp).empty());

    worker->updatePincode("2468");
    // Empty auth must be rejected even with a configured PIN.
    resp = proto::OriginMessage();
    auto req = makeMsg(REQ_LOGIN, loginJson(""));
    worker->onReceivedMessage("s1", "127.0.0.1", req, &resp);
    EXPECT_TRUE(responseAuth(resp).empty());

    // Wrong PIN must be rejected.
    resp = proto::OriginMessage();
    auto bad = makeMsg(REQ_LOGIN, loginJson("0000"));
    worker->onReceivedMessage("s1", "127.0.0.1", bad, &resp);
    EXPECT_TRUE(responseAuth(resp).empty());
}

TEST_F(SessionAuthSecurityTest, ValidLoginBindsOnlyToItsSession)
{
    auto loginResp = loginOn("s1");
    EXPECT_FALSE(responseAuth(loginResp).empty());

    proto::OriginMessage ok;
    auto freeReq = makeMsg(REQ_FREE_SPACE, R"({"total":1,"free":1})");
    worker->onReceivedMessage("s1", "127.0.0.1", freeReq, &ok);
    EXPECT_EQ(ok.mask, DO_SUCCESS);
    EXPECT_FALSE(ok.json_msg.empty());

    proto::OriginMessage other;
    worker->onReceivedMessage("s2", "127.0.0.1", freeReq, &other);
    EXPECT_EQ(other.mask, DO_FAILED);
    EXPECT_TRUE(other.json_msg.empty());

    worker->onSessionClosed("s1");
    proto::OriginMessage afterClose;
    worker->onReceivedMessage("s1", "127.0.0.1", freeReq, &afterClose);
    EXPECT_EQ(afterClose.mask, DO_FAILED);
    EXPECT_TRUE(afterClose.json_msg.empty());
}

TEST_F(SessionAuthSecurityTest, TunnelFrameRequiresAuthentication)
{
    auto msg = makeMsg(TUNNEL_DATA, std::string("\x00\x00\x00\x01payload", 11));
    QSignalSpy tunnelSpy(worker.get(), &SessionWorker::tunnelMessageReceived);
    EXPECT_FALSE(worker->onTunnelMessage("s1", "127.0.0.1", msg));
    EXPECT_EQ(tunnelSpy.count(), 0);

    loginOn("s1");
    EXPECT_TRUE(worker->onTunnelMessage("s1", "127.0.0.1", msg));
    EXPECT_EQ(tunnelSpy.count(), 1);

    EXPECT_FALSE(worker->onTunnelMessage("s2", "127.0.0.1", msg));
    EXPECT_EQ(tunnelSpy.count(), 1);
}

TEST_F(SessionAuthSecurityTest, ExternalHandlerNotCalledBeforeAuth)
{
    bool called = false;
    worker->setExtMessageHandler([&called](int32_t, const picojson::value &, const ::SessionPeerIdentity &, std::string *) {
        called = true;
        return true;
    });
    worker->updatePincode("2468");
    proto::OriginMessage resp;
    auto req = makeMsg(REQ_FREE_SPACE, R"({"total":1,"free":1})");
    worker->onReceivedMessage("unauth", "127.0.0.1", req, &resp);
    EXPECT_FALSE(called);
    EXPECT_EQ(resp.mask, DO_FAILED);
}

TEST_F(SessionAuthSecurityTest, EmptyPinUpdateIgnored)
{
    loginOn("s1", "2468");
    worker->updatePincode("");
    // Existing non-empty pin remains usable on a fresh session.
    auto resp = proto::OriginMessage();
    auto req = makeMsg(REQ_LOGIN, loginJson("2468"));
    worker->onReceivedMessage("s2", "127.0.0.1", req, &resp);
    EXPECT_FALSE(responseAuth(resp).empty());
}

TEST_F(SessionAuthSecurityTest, PairingPinAttemptLimit)
{
    worker->_clockOverrideMs.store(1000000);
    worker->updatePincode("2468");

    for (int i = 0; i < SessionWorker::kMaxPinAttempts; ++i) {
        proto::OriginMessage resp;
        auto bad = makeMsg(REQ_LOGIN, loginJson("0000"));
        worker->onReceivedMessage("attacker-" + std::to_string(i), "10.0.0.5", bad, &resp);
        EXPECT_TRUE(responseAuth(resp).empty());
    }

    // The correct PIN is locked out even on a fresh connection from the peer.
    proto::OriginMessage locked;
    auto good = makeMsg(REQ_LOGIN, loginJson("2468"));
    worker->onReceivedMessage("fresh-session", "10.0.0.5", good, &locked);
    EXPECT_TRUE(responseAuth(locked).empty());

    // Another peer is unaffected by this peer's lockout.
    proto::OriginMessage other;
    worker->onReceivedMessage("other-peer", "10.0.0.6", good, &other);
    EXPECT_FALSE(responseAuth(other).empty());

    // Once the lockout window expires the correct PIN works again.
    worker->_clockOverrideMs.store(1000000 + SessionWorker::kPinLockoutMs + 1);
    proto::OriginMessage unlocked;
    worker->onReceivedMessage("fresh-session-2", "10.0.0.5", good, &unlocked);
    EXPECT_FALSE(responseAuth(unlocked).empty());
}

TEST_F(SessionAuthSecurityTest, PairingPinExpiry)
{
    worker->_clockOverrideMs.store(2000000);
    worker->updatePincode("2468");

    // Still valid right before the expiry deadline.
    worker->_clockOverrideMs.store(2000000 + SessionWorker::kPinTtlMs - 1);
    proto::OriginMessage valid;
    auto req = makeMsg(REQ_LOGIN, loginJson("2468"));
    worker->onReceivedMessage("valid-session", "10.0.0.7", req, &valid);
    EXPECT_FALSE(responseAuth(valid).empty());

    // Expired at the TTL boundary.
    worker->_clockOverrideMs.store(2000000 + SessionWorker::kPinTtlMs);
    proto::OriginMessage expired;
    auto req2 = makeMsg(REQ_LOGIN, loginJson("2468"));
    worker->onReceivedMessage("expired-session", "10.0.0.8", req2, &expired);
    EXPECT_TRUE(responseAuth(expired).empty());

    // Rotation installs a new PIN with a fresh expiry window; the old PIN no
    // longer works.
    worker->updatePincode("1357");
    proto::OriginMessage oldPin;
    auto req3 = makeMsg(REQ_LOGIN, loginJson("2468"));
    worker->onReceivedMessage("old-pin-session", "10.0.0.8", req3, &oldPin);
    EXPECT_TRUE(responseAuth(oldPin).empty());

    proto::OriginMessage rotated;
    auto req4 = makeMsg(REQ_LOGIN, loginJson("1357"));
    worker->onReceivedMessage("rotated-session", "10.0.0.8", req4, &rotated);
    EXPECT_FALSE(responseAuth(rotated).empty());
}

TEST_F(SessionAuthSecurityTest, AuthBeforeJsonParse)
{
    worker->updatePincode("2468");
    int extCalls = 0;
    worker->setExtMessageHandler([&extCalls](int32_t, const picojson::value &, const ::SessionPeerIdentity &, std::string *) {
        ++extCalls;
        return false;
    });

    // Unauthenticated malformed JSON is rejected before parsing/dispatch.
    proto::OriginMessage resp;
    auto malformed = makeMsg(REQ_FREE_SPACE, "not-json");
    worker->onReceivedMessage("unauth-parse", "10.0.0.9", malformed, &resp);
    EXPECT_EQ(resp.mask, DO_FAILED);
    EXPECT_TRUE(resp.json_msg.empty());
    EXPECT_EQ(extCalls, 0);

    // Empty JSON on an unauthenticated non-login request is rejected too.
    resp = proto::OriginMessage();
    auto empty = makeMsg(REQ_TRANS_DATAS, "");
    worker->onReceivedMessage("unauth-empty", "10.0.0.9", empty, &resp);
    EXPECT_EQ(resp.mask, DO_FAILED);
    EXPECT_TRUE(resp.json_msg.empty());

    // Authenticated malformed JSON still cannot reach handlers.
    proto::OriginMessage loginResp;
    auto login = makeMsg(REQ_LOGIN, loginJson("2468"));
    worker->onReceivedMessage("auth-parse", "10.0.0.9", login, &loginResp);
    ASSERT_FALSE(responseAuth(loginResp).empty());
    resp = proto::OriginMessage();
    worker->onReceivedMessage("auth-parse", "10.0.0.9", malformed, &resp);
    EXPECT_EQ(resp.mask, DO_FAILED);
    EXPECT_TRUE(resp.json_msg.empty());
    EXPECT_EQ(extCalls, 0);
}

TEST_F(SessionAuthSecurityTest, SessionFrameLimit)
{
    worker->updatePincode("2468");

    // Oversized JSON payloads are rejected before parsing.
    proto::OriginMessage resp;
    auto bigLogin = makeMsg(REQ_LOGIN, std::string(SESSION_MAX_JSON_FRAME_SIZE + 1, 'x'));
    worker->onReceivedMessage("big-login", "10.0.0.11", bigLogin, &resp);
    EXPECT_EQ(resp.mask, DO_FAILED);
    EXPECT_TRUE(resp.json_msg.empty());

    proto::OriginMessage loginResp;
    auto login = makeMsg(REQ_LOGIN, loginJson("2468"));
    worker->onReceivedMessage("big-auth", "10.0.0.12", login, &loginResp);
    ASSERT_FALSE(responseAuth(loginResp).empty());
    proto::OriginMessage bigRpcResp;
    auto bigRpc = makeMsg(REQ_FREE_SPACE, std::string(SESSION_MAX_JSON_FRAME_SIZE + 1, ' '));
    worker->onReceivedMessage("big-auth", "10.0.0.12", bigRpc, &bigRpcResp);
    EXPECT_EQ(bigRpcResp.mask, DO_FAILED);
    EXPECT_TRUE(bigRpcResp.json_msg.empty());

    // Tunnel frames are bounded as well.
    QSignalSpy tunnelSpy(worker.get(), &SessionWorker::tunnelMessageReceived);
    proto::OriginMessage tunnelLogin;
    auto loginT = makeMsg(REQ_LOGIN, loginJson("2468"));
    worker->onReceivedMessage("tunnel-session", "10.0.0.13", loginT, &tunnelLogin);
    ASSERT_FALSE(responseAuth(tunnelLogin).empty());
    auto bigTunnel = makeMsg(TUNNEL_DATA, std::string(TUNNEL_MAX_FRAME_SIZE + 1, 't'));
    EXPECT_TRUE(worker->onTunnelMessage("tunnel-session", "10.0.0.13", bigTunnel));
    EXPECT_EQ(tunnelSpy.count(), 0);

    // FBE framing rejects a declared message size over the limit without
    // buffering the declared body.
    struct RecordingReceiver : public FBE::Receiver {
        int errors = 0;
        size_t frames = 0;
        RecordingReceiver() { set_max_message_size(64 * 1024); }
        bool onReceive(size_t, const void *, size_t) override
        {
            ++frames;
            return true;
        }
        void onReceiveError(const char *) override { ++errors; }
    };
    RecordingReceiver receiver;
    std::vector<uint8_t> header(sizeof(uint32_t), 0);
    const uint32_t declared = 0x7fffffffU;
    std::memcpy(header.data(), &declared, sizeof(declared));
    receiver.receive(header.data(), header.size());
    EXPECT_EQ(receiver.errors, 1);
    EXPECT_EQ(receiver.frames, 0u);
    EXPECT_LT(receiver.buffer().size(), 1024u);
}

TEST_F(SessionAuthSecurityTest, OnlyOffendingSessionClosed)
{
    ensureDefaultCertificate();
    auto service = std::make_shared<AsioService>();
    service->Start();
    worker->updatePincode("2468");

    std::shared_ptr<ProtoServer> server;
    int port = 0;
    bool started = false;
    for (int attempt = 0; attempt < 20 && !started; ++attempt) {
        port = 22000 + QRandomGenerator::global()->bounded(2000);
        server = std::make_shared<ProtoServer>(service, SecureConfig::serverContext(), port);
        server->SetupReuseAddress(true);
        server->SetupReusePort(true);
        server->setCallbacks(worker);
        server->setHandshakeTimeoutMs(5000);
        started = server->Start();
    }
    ASSERT_TRUE(started);
    worker->_server = server;

    auto client1 = std::make_shared<ProtoClient>(service, SecureConfig::clientContext(), "127.0.0.1", port);
    auto client2 = std::make_shared<ProtoClient>(service, SecureConfig::clientContext(), "127.0.0.1", port);
    client1->ConnectAsync();
    client2->ConnectAsync();
    ASSERT_TRUE(waitFor([&] { return client1->IsHandshaked() && client2->IsHandshaked(); }));

    std::string sessionId;
    ASSERT_TRUE(waitFor([&] {
        std::unique_lock<std::shared_mutex> locker(server->_sessionids_lock);
        if (server->_session_ids.size() < 2)
            return false;
        sessionId = server->_session_ids.begin()->second.string();
        return true;
    }));

    // A failed login must close only the offending session, not multicast a
    // disconnect to every connected peer.
    proto::OriginMessage resp;
    auto bad = makeMsg(REQ_LOGIN, loginJson("0000"));
    worker->onReceivedMessage(sessionId, "127.0.0.1", bad, &resp);
    EXPECT_TRUE(responseAuth(resp).empty());

    ASSERT_TRUE(waitFor([&] {
        return !(client1->IsConnected() && client1->IsHandshaked())
                || !(client2->IsConnected() && client2->IsHandshaked());
    }));
    QTest::qWait(300);
    const bool c1Alive = client1->IsConnected() && client1->IsHandshaked();
    const bool c2Alive = client2->IsConnected() && client2->IsHandshaked();
    EXPECT_NE(c1Alive, c2Alive);

    if (c1Alive)
        client1->DisconnectAndStop();
    if (c2Alive)
        client2->DisconnectAndStop();
    client1->DisconnectAndStop();
    client2->DisconnectAndStop();
    server->Stop();
    worker->_server.reset();
    service->Stop();
}

TEST_F(SessionAuthSecurityTest, ClientAuthBoundToConnection)
{
    auto service = std::make_shared<AsioService>();
    service->Start();

    auto client1 = std::make_shared<ProtoClient>(service, SecureConfig::clientContext(), "127.0.0.1", 1);
    auto client2 = std::make_shared<ProtoClient>(service, SecureConfig::clientContext(), "127.0.0.1", 1);
    ASSERT_NE(client1->sessionId(), client2->sessionId());
    ASSERT_NE(client1->sessionId(), "__client__");

    // Simulate a connected/handshaked client to exercise the login checks.
    client1->_connected = true;
    client1->_handshaked = true;
    client1->setConnectedHost("10.0.0.5");
    client2->_connected = true;
    client2->_handshaked = true;
    client2->setConnectedHost("10.0.0.5");

    worker->_client = client1;
    worker->setClientSessionAuthenticated(true);
    QString ip = QStringLiteral("10.0.0.5");
    EXPECT_TRUE(worker->isClientLogin(ip));
    EXPECT_TRUE(worker->_sessionTokens.contains(QString::fromStdString(client1->sessionId())));
    EXPECT_FALSE(worker->_sessionTokens.contains(QStringLiteral("__client__")));

    // A different connection to the same peer must not inherit the login.
    worker->_client = client2;
    EXPECT_FALSE(worker->isClientLogin(ip));

    // Disconnecting the original connection clears its authentication.
    worker->_client = client1;
    worker->onSessionClosed(client1->sessionId());
    EXPECT_FALSE(worker->isClientLogin(ip));

    // Incoming messages are delivered with the real connection id.
    struct RecordingCallback : public SessionCallInterface {
        std::string sessionId;
        std::string remote;
        void onReceivedMessage(const proto::OriginMessage &, proto::OriginMessage *) override {}
        void onReceivedMessage(const std::string &sid, const std::string &rem,
                               const proto::OriginMessage &, proto::OriginMessage *) override
        {
            sessionId = sid;
            remote = rem;
        }
        bool onStateChanged(int, std::string &) override { return false; }
    };
    auto cb = std::make_shared<RecordingCallback>();
    client1->setCallbacks(cb);
    proto::OriginMessage incoming;
    incoming.id = FBE::uuid_t("00000000-0000-0000-0000-000000000000");
    incoming.mask = REQ_FREE_SPACE;
    incoming.json_msg = "{}";
    client1->onReceive(incoming);
    EXPECT_EQ(cb->sessionId, client1->sessionId());
    EXPECT_EQ(cb->remote, "10.0.0.5");

    worker->_client.reset();
    client1->_connected = false;
    client1->_handshaked = false;
    client2->_connected = false;
    client2->_handshaked = false;
    service->Stop();
}

TEST_F(SessionAuthSecurityTest, ServerHandshakeTimeoutAndConnectionLimit)
{
    ensureDefaultCertificate();
    auto service = std::make_shared<AsioService>();
    service->Start();
    worker->updatePincode("2468");

    std::shared_ptr<ProtoServer> server;
    int port = 0;
    bool started = false;
    for (int attempt = 0; attempt < 20 && !started; ++attempt) {
        port = 24000 + QRandomGenerator::global()->bounded(2000);
        server = std::make_shared<ProtoServer>(service, SecureConfig::serverContext(), port);
        server->SetupReuseAddress(true);
        server->SetupReusePort(true);
        server->setCallbacks(worker);
        server->setHandshakeTimeoutMs(200);
        server->setMaxConnections(2);
        started = server->Start();
    }
    ASSERT_TRUE(started);

    auto sessionCount = [&]() -> size_t {
        std::shared_lock<std::shared_mutex> locker(server->_sessions_lock);
        return server->_sessions.size();
    };

    // A peer that connects TCP but never completes TLS handshake is dropped.
    QTcpSocket slow;
    slow.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(port));
    ASSERT_TRUE(slow.waitForConnected(1000));
    ASSERT_TRUE(waitFor([&] { return sessionCount() >= 1; }, 1000));
    ASSERT_TRUE(waitFor([&] { return slow.state() == QAbstractSocket::UnconnectedState; }, 3000));
    ASSERT_TRUE(waitFor([&] { return sessionCount() == 0; }, 2000));

    // Connection limit: first two unhandshaked connections stay, the third is
    // rejected.
    server->setHandshakeTimeoutMs(5000);
    QTcpSocket s1;
    QTcpSocket s2;
    QTcpSocket s3;
    s1.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(port));
    ASSERT_TRUE(s1.waitForConnected(1000));
    ASSERT_TRUE(waitFor([&] { return sessionCount() >= 1; }, 1000));
    s2.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(port));
    ASSERT_TRUE(s2.waitForConnected(1000));
    ASSERT_TRUE(waitFor([&] { return sessionCount() >= 2; }, 1000));
    s3.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(port));
    ASSERT_TRUE(s3.waitForConnected(1000));
    ASSERT_TRUE(waitFor([&] { return s3.state() == QAbstractSocket::UnconnectedState; }, 2000));
    EXPECT_EQ(sessionCount(), 2u);
    s1.abort();
    s2.abort();
    ASSERT_TRUE(waitFor([&] { return sessionCount() == 0; }, 2000));
    server->Stop();
    worker->_server.reset();
    service->Stop();
}

TEST_F(SessionAuthSecurityTest, PinPairingPinsClientCertificateAfterPinLogin)
{
    struct Cleanup {
        std::string fp;
        ~Cleanup() {
            SslCertConf::ins()->revokeTrustPrint(false, fp);
            SslCertConf::ins()->revokeTrustPrint(true, fp);
        }
    } cleanup { std::string("v2:sha256:") + std::string(64, 'b') };

    ensureDefaultCertificate();
    const QString serverFp = QString::fromStdString(SslCertConf::ins()->getFingerPrint());
    ASSERT_FALSE(serverFp.isEmpty());
    const QString nonce = QStringLiteral("pin-pair-nonce");
    const QByteArray data = QByteArray("client|") + QByteArray::fromStdString(cleanup.fp)
            + "|" + serverFp.toUtf8() + "|" + nonce.toUtf8();
    const QString proof = QString::fromLatin1(QMessageAuthenticationCode::hash(
            data, QByteArray("2468"), QCryptographicHash::Sha256).toHex());

    worker->setPinPairingEnabled(true);
    worker->updatePincode("2468");
    worker->onPeerCertificate("pin-pair-session", "127.0.0.1", cleanup.fp);

    // Legacy raw-PIN login is refused in pairing mode.
    proto::OriginMessage legacyResp;
    auto legacyReq = makeMsg(REQ_LOGIN, loginJson("2468"));
    worker->onReceivedMessage("pin-pair-legacy", "127.0.0.1", legacyReq, &legacyResp);
    EXPECT_TRUE(responseAuth(legacyResp).empty());
    EXPECT_FALSE(SslCertConf::ins()->isTrustedFingerprintForRole(
            cleanup.fp, SslCertConf::TrustRole::Client));

    LoginMessage bound;
    bound.name = "peer";
    bound.method = "pin-bound";
    bound.nonce = nonce.toStdString();
    bound.auth = proof.toStdString();
    proto::OriginMessage resp;
    auto req = makeMsg(REQ_LOGIN, bound.as_json().serialize());
    worker->onReceivedMessage("pin-pair-session", "127.0.0.1", req, &resp);
    ASSERT_FALSE(responseAuth(resp).empty());
    EXPECT_TRUE(SslCertConf::ins()->isTrustedFingerprintForRole(
            cleanup.fp, SslCertConf::TrustRole::Client));
    EXPECT_TRUE(SslCertConf::ins()->isTrustedFingerprintForRole(
            cleanup.fp, SslCertConf::TrustRole::Server));
}

TEST_F(SessionAuthSecurityTest, PinBoundLoginRequiresCertificateBoundProof)
{
    ensureDefaultCertificate();
    const std::string clientFp = std::string("v2:sha256:") + std::string(64, 'c');
    const QString serverFp = QString::fromStdString(SslCertConf::ins()->getFingerPrint());
    ASSERT_FALSE(serverFp.isEmpty());
    const QString nonce = QStringLiteral("0123456789abcdef");
    const QByteArray data = QByteArray("client|")
            + QByteArray::fromStdString(clientFp) + "|" + serverFp.toUtf8()
            + "|" + nonce.toUtf8();
    const QString proof = QString::fromLatin1(QMessageAuthenticationCode::hash(
            data, QByteArray("2468"), QCryptographicHash::Sha256).toHex());

    worker->setPinPairingEnabled(true);
    worker->updatePincode("2468");
    worker->onPeerCertificate("bound-session", "127.0.0.1", clientFp);

    LoginMessage good;
    good.name = "peer";
    good.method = "pin-bound";
    good.nonce = nonce.toStdString();
    good.auth = proof.toStdString();
    proto::OriginMessage resp;
    auto req = makeMsg(REQ_LOGIN, good.as_json().serialize());
    worker->onReceivedMessage("bound-session", "127.0.0.1", req, &resp);
    EXPECT_FALSE(responseAuth(resp).empty());

    // A proof bound to another certificate/nonce is rejected and never exposes
    // the raw PIN.
    LoginMessage bad = good;
    bad.nonce = "another-nonce";
    proto::OriginMessage rejected;
    auto badReq = makeMsg(REQ_LOGIN, bad.as_json().serialize());
    worker->onReceivedMessage("bound-session-2", "127.0.0.1", badReq, &rejected);
    EXPECT_TRUE(responseAuth(rejected).empty());

    struct Cleanup {
        std::string fp;
        ~Cleanup() {
            SslCertConf::ins()->revokeTrustPrint(false, fp);
            SslCertConf::ins()->revokeTrustPrint(true, fp);
        }
    } cleanup { clientFp };
}

TEST_F(SessionAuthSecurityTest, ClientPinsServerCertificateForBothRolesAfterPinLogin)
{
    ensureDefaultCertificate();
    struct Cleanup {
        std::string fp;
        ~Cleanup() {
            SslCertConf::ins()->revokeTrustPrint(false, fp);
            SslCertConf::ins()->revokeTrustPrint(true, fp);
        }
    } cleanup { std::string("v2:sha256:") + std::string(64, 'd') };

    auto service = std::make_shared<AsioService>();
    service->Start();
    auto client = std::make_shared<ProtoClient>(service, SecureConfig::clientContext(),
                                                "127.0.0.1", 1);
    worker->_client = client;
    worker->setPinPairingEnabled(true);
    worker->onPeerCertificate(client->sessionId(), "127.0.0.1", cleanup.fp);
    worker->setClientSessionAuthenticated(true);
    EXPECT_TRUE(SslCertConf::ins()->isTrustedFingerprintForRole(
            cleanup.fp, SslCertConf::TrustRole::Server));
    EXPECT_TRUE(SslCertConf::ins()->isTrustedFingerprintForRole(
            cleanup.fp, SslCertConf::TrustRole::Client));

    worker->_client.reset();
    service->Stop();
}
