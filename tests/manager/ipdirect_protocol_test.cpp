// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "ipdirect_channel.h"
#include "ipdirect_protocol.h"

#include "asioservice.h"
#include "sslcertconf.h"

#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTest>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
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

void ensureDefaultCertificate()
{
    SslCertConf::ins()->generateCertificate(
            QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation).toStdString());
}

std::shared_ptr<IpDirect::IpDirectServer> startServer(
        const std::shared_ptr<AsioService> &service,
        IpDirect::IpDirectServer::Options options,
        quint16 *portOut = nullptr)
{
    for (int attempt = 0; attempt < 20; ++attempt) {
        options.port = static_cast<quint16>(25000 + QRandomGenerator::global()->bounded(2000));
        auto server = IpDirect::IpDirectServer::create(service, options);
        if (!server)
            return nullptr;
        if (server->start()) {
            if (portOut)
                *portOut = options.port;
            return server;
        }
    }
    return nullptr;
}

// Raw TLS client used to inject arbitrary bytes into the restricted request
// listener (replay / malformed / business-frame boundary tests).
class RawTlsClient : public NetUtil::Asio::SSLClient
{
public:
    RawTlsClient(const std::shared_ptr<AsioService> &service,
                 const std::shared_ptr<NetUtil::Asio::SSLContext> &context,
                 quint16 port)
        : NetUtil::Asio::SSLClient(service, context, "127.0.0.1", port)
    {
        SetupNoDelay(true);
    }

    void sendBytes(const QByteArray &data)
    {
        if (!data.isEmpty())
            SendAsync(data.constData(), data.size());
    }

    QByteArray received() const
    {
        std::lock_guard<std::mutex> locker(_mutex);
        return _received;
    }

    bool disconnected() const
    {
        std::lock_guard<std::mutex> locker(_mutex);
        return _disconnected;
    }

protected:
    void onReceived(const void *buffer, size_t size) override
    {
        std::lock_guard<std::mutex> locker(_mutex);
        _received.append(static_cast<const char *>(buffer), static_cast<int>(size));
    }

    void onDisconnected() override
    {
        std::lock_guard<std::mutex> locker(_mutex);
        _disconnected = true;
    }

private:
    mutable std::mutex _mutex;
    QByteArray _received;
    bool _disconnected { false };
};

QByteArray encodeMessage(const IpDirect::Message &message)
{
    QByteArray frame;
    QString error;
    EXPECT_TRUE(IpDirect::RequestCodec::encode(message, &frame, &error)) << error.toStdString();
    return frame;
}

}   // namespace

TEST(IpDirectProtocolTest, IpDirectRequestCodec)
{
    using namespace IpDirect;

    const QByteArray requestId = randomRequestId();
    const QByteArray clientNonce = randomNonce();
    const QByteArray serverNonce = randomNonce();
    const QByteArray clientFp = "v2:sha256:client-fingerprint";
    const QByteArray serverFp = "v2:sha256:server-fingerprint";
    const QString sas = computeSas(clientFp, serverFp, clientNonce, serverNonce, requestId);
    ASSERT_EQ(sas.size(), kSasLength);

    auto roundTrip = [](const Message &input) -> QByteArray {
        QByteArray frame;
        QString error;
        EXPECT_TRUE(RequestCodec::encode(input, &frame, &error)) << error.toStdString();
        EXPECT_LE(frame.size(), kMaxFrameSize);
        Message output;
        EXPECT_TRUE(RequestCodec::decode(frame, &output, &error)) << error.toStdString();
        EXPECT_EQ(output.type, input.type);
        EXPECT_EQ(output.requestId, input.requestId);
        EXPECT_EQ(output.clientNonce, input.clientNonce);
        EXPECT_EQ(output.serverNonce, input.serverNonce);
        EXPECT_EQ(output.clientFingerprint, input.clientFingerprint);
        EXPECT_EQ(output.serverFingerprint, input.serverFingerprint);
        EXPECT_EQ(output.clientDeviceName, input.clientDeviceName);
        EXPECT_EQ(output.serverDeviceName, input.serverDeviceName);
        EXPECT_EQ(output.sas, input.sas);
        EXPECT_EQ(output.reason, input.reason);
        EXPECT_EQ(output.intent, input.intent);
        return frame;
    };

    Message request;
    request.type = MessageType::Request;
    request.requestId = requestId;
    request.clientNonce = clientNonce;
    request.clientFingerprint = clientFp;
    request.clientDeviceName = "requester-pc";
    request.intent = RequestIntent::Cooperation;
    const QByteArray requestFrame = roundTrip(request);

    Message challenge;
    challenge.type = MessageType::Challenge;
    challenge.requestId = requestId;
    challenge.clientNonce = clientNonce;
    challenge.serverNonce = serverNonce;
    challenge.clientFingerprint = clientFp;
    challenge.serverFingerprint = serverFp;
    challenge.clientDeviceName = "requester-pc";
    challenge.serverDeviceName = "target-pc";
    challenge.sas = sas.toLatin1();
    roundTrip(challenge);

    Message accept = challenge;
    accept.type = MessageType::Accept;
    roundTrip(accept);

    Message reject;
    reject.type = MessageType::Reject;
    reject.requestId = requestId;
    reject.reason = RejectReason::PolicyDisabled;
    roundTrip(reject);

    Message cancel;
    cancel.type = MessageType::Cancel;
    cancel.requestId = requestId;
    roundTrip(cancel);

    // Semantic validation in the codec.
    QByteArray frame;
    QString error;
    Message invalid = reject;
    invalid.reason = RejectReason::None;
    EXPECT_FALSE(RequestCodec::encode(invalid, &frame, &error));
    invalid = request;
    invalid.reason = RejectReason::Busy;
    EXPECT_FALSE(RequestCodec::encode(invalid, &frame, &error));
    invalid = request;
    invalid.clientDeviceName = QByteArray(kMaxDeviceNameBytes + 1, 'a');
    EXPECT_FALSE(RequestCodec::encode(invalid, &frame, &error));
    invalid = request;
    invalid.requestId = QByteArray(3, 'x');
    EXPECT_FALSE(RequestCodec::encode(invalid, &frame, &error));
    invalid = request;
    invalid.intent = static_cast<RequestIntent>(99);
    EXPECT_FALSE(RequestCodec::encode(invalid, &frame, &error));
    invalid = challenge;
    invalid.sas = "12345a";
    EXPECT_FALSE(RequestCodec::encode(invalid, &frame, &error));

    // Malformed / out-of-bounds frames are rejected without crashing.
    EXPECT_FALSE(RequestCodec::decode(QByteArray(), nullptr, &error));
    EXPECT_FALSE(RequestCodec::decode(requestFrame.left(kHeaderSize - 1), nullptr, &error));
    QByteArray badMagic = requestFrame;
    badMagic[0] = 'X';
    Message decoded;
    EXPECT_FALSE(RequestCodec::decode(badMagic, &decoded, &error));

    QByteArray badVersion = requestFrame;
    badVersion[2] = static_cast<char>(kProtocolVersion + 1);
    EXPECT_FALSE(RequestCodec::decode(badVersion, &decoded, &error));

    QByteArray badType = requestFrame;
    badType[3] = 99;
    EXPECT_FALSE(RequestCodec::decode(badType, &decoded, &error));

    QByteArray hugeDeclared = requestFrame;
    hugeDeclared[4] = static_cast<char>(0xff);
    hugeDeclared[5] = static_cast<char>(0xff);
    EXPECT_FALSE(RequestCodec::decode(hugeDeclared, &decoded, &error));

    QByteArray trailing = requestFrame;
    trailing.append('x');
    EXPECT_FALSE(RequestCodec::decode(trailing, &decoded, &error));

    // Field length pointing past the payload.
    QByteArray payloadOnly(54, '\0');
    payloadOnly[3] = static_cast<char>(MessageType::Request);
    QByteArray mismatch;
    mismatch.append('I');
    mismatch.append('D');
    mismatch.append(static_cast<char>(kProtocolVersion));
    mismatch.append(static_cast<char>(MessageType::Request));
    mismatch.append(static_cast<char>((payloadOnly.size() >> 8) & 0xff));
    mismatch.append(static_cast<char>(payloadOnly.size() & 0xff));
    mismatch.append(payloadOnly);
    mismatch[kHeaderSize + 49] = 16;   // client fingerprint length beyond payload
    EXPECT_FALSE(RequestCodec::decode(mismatch, &decoded, &error));

    QByteArray oversized(513, 'a');
    EXPECT_FALSE(RequestCodec::decode(oversized, &decoded, &error));
    EXPECT_FALSE(RequestCodec::decodeHeader(oversized, nullptr, &error));
    EXPECT_FALSE(RequestCodec::decodeHeader(requestFrame.left(3), nullptr, &error));
}

TEST(IpDirectProtocolTest, LegacyV1FramesAreRejected)
{
    using namespace IpDirect;

    Message request;
    request.type = MessageType::Request;
    request.requestId = randomRequestId();
    request.clientNonce = randomNonce();
    request.clientFingerprint = QByteArray("v2:sha256:client-fingerprint");
    request.clientDeviceName = "legacy-pc";
    request.intent = RequestIntent::Cooperation;

    QByteArray frame = encodeMessage(request);
    ASSERT_GE(frame.size(), kHeaderSize);
    EXPECT_EQ(static_cast<quint8>(frame.at(2)), kProtocolVersion);
    frame[2] = 1;   // legacy v1 frames are no longer supported
    Message decoded;
    QString error;
    EXPECT_FALSE(RequestCodec::decode(frame, &decoded, &error));
    EXPECT_TRUE(RequestCodec::decodeHeader(frame, nullptr, &error) == false);
}

TEST(IpDirectProtocolTest, DefaultPortDoesNotCollideWithDataTransfer)
{
    // DATA_SESSION_PORT in src/lib/data-transfer/core/net/protoconstants.h.
    EXPECT_NE(IpDirect::kDefaultPort, 51596);
    EXPECT_EQ(IpDirect::kDefaultPort, 51597);
}

TEST(IpDirectProtocolTest, IpDirectSas)
{
    using namespace IpDirect;

    const QByteArray clientFp = "v2:sha256:aaaa";
    const QByteArray serverFp = "v2:sha256:bbbb";
    const QByteArray clientNonce = randomNonce();
    const QByteArray serverNonce = randomNonce();
    const QByteArray requestId = randomRequestId();

    const QString baseline = computeSas(clientFp, serverFp, clientNonce, serverNonce, requestId);
    ASSERT_EQ(baseline.size(), kSasLength);
    for (QChar ch : baseline)
        EXPECT_TRUE(ch.isDigit());
    EXPECT_EQ(computeSas(clientFp, serverFp, clientNonce, serverNonce, requestId), baseline);

    EXPECT_NE(computeSas("v2:sha256:cccc", serverFp, clientNonce, serverNonce, requestId), baseline);
    EXPECT_NE(computeSas(clientFp, "v2:sha256:dddd", clientNonce, serverNonce, requestId), baseline);
    EXPECT_NE(computeSas(clientFp, serverFp, randomNonce(), serverNonce, requestId), baseline);
    EXPECT_NE(computeSas(clientFp, serverFp, clientNonce, randomNonce(), requestId), baseline);
    EXPECT_NE(computeSas(clientFp, serverFp, clientNonce, serverNonce, randomRequestId()), baseline);

    EXPECT_TRUE(computeSas(QByteArray(), serverFp, clientNonce, serverNonce, requestId).isEmpty());
    EXPECT_TRUE(computeSas(clientFp, serverFp, QByteArray("short"), serverNonce, requestId).isEmpty());
}

TEST(IpDirectProtocolTest, IpDirectRequestAcceptFlow)
{
    using namespace IpDirect;
    ensureDefaultCertificate();

    auto service = std::make_shared<AsioService>();
    service->Start();

    IpDirectServer::Options serverOptions;
    serverOptions.deviceName = QStringLiteral("target-pc");
    serverOptions.promptTimeoutMs = 3000;
    quint16 port = 0;
    auto server = startServer(service, serverOptions, &port);
    ASSERT_NE(server, nullptr);

    std::mutex mutex;
    PromptRequest prompt;
    bool promptCalled = false;
    RequestResolution resolution;
    bool resolutionCalled = false;
    server->setPolicyHandler([] { return true; });
    server->setPromptHandler([&](const PromptRequest &request) {
        {
            std::lock_guard<std::mutex> locker(mutex);
            prompt = request;
            promptCalled = true;
        }
        server->respond(request.requestId, true);
    });
    server->setResolutionHandler([&](const RequestResolution &result) {
        std::lock_guard<std::mutex> locker(mutex);
        resolution = result;
        resolutionCalled = true;
    });

    IpDirectClient::Options clientOptions;
    clientOptions.deviceName = QStringLiteral("requester-pc");
    clientOptions.intent = RequestIntent::Cooperation;
    clientOptions.responseTimeoutMs = 3000;
    clientOptions.decisionTimeoutMs = 3000;
    auto client = IpDirectClient::create(service, QStringLiteral("127.0.0.1"), port, clientOptions);
    ASSERT_NE(client, nullptr);
    std::atomic<bool> challengeCalled { false };
    std::atomic<bool> resultCalled { false };
    IpDirectClient::Challenge challenge;
    IpDirectClient::Result result;
    std::mutex clientMutex;
    client->setChallengeHandler([&](const IpDirectClient::Challenge &value) {
        {
            std::lock_guard<std::mutex> locker(clientMutex);
            challenge = value;
            challengeCalled.store(true);
        }
    });
    client->setResultHandler([&](const IpDirectClient::Result &value) {
        {
            std::lock_guard<std::mutex> locker(clientMutex);
            result = value;
            resultCalled.store(true);
        }
    });
    client->start();

    ASSERT_TRUE(waitFor([&] { return resultCalled.load(); }));
    ASSERT_TRUE(waitFor([&] { return promptCalled && resolutionCalled; }));

    std::lock_guard<std::mutex> locker(mutex);
    EXPECT_TRUE(promptCalled);
    EXPECT_EQ(prompt.sourceIp, QStringLiteral("127.0.0.1"));
    EXPECT_EQ(prompt.deviceName, QStringLiteral("requester-pc"));
    EXPECT_EQ(prompt.sas.size(), kSasLength);
    EXPECT_EQ(prompt.intent, RequestIntent::Cooperation);
    EXPECT_EQ(prompt.timeoutMs, serverOptions.promptTimeoutMs);
    EXPECT_EQ(prompt.clientFingerprint,
              QByteArray::fromStdString(SslCertConf::ins()->getFingerPrint()));

    EXPECT_TRUE(resolutionCalled);
    EXPECT_TRUE(resolution.accepted);
    EXPECT_EQ(resolution.requestId, prompt.requestId);
    EXPECT_EQ(resolution.intent, RequestIntent::Cooperation);

    EXPECT_TRUE(challengeCalled.load());
    EXPECT_EQ(challenge.sas, prompt.sas);
    EXPECT_EQ(challenge.serverDeviceName, QStringLiteral("target-pc"));
    EXPECT_EQ(challenge.requestId, prompt.requestId);

    EXPECT_TRUE(resultCalled.load());
    EXPECT_TRUE(result.accepted);
    EXPECT_EQ(result.reason, RejectReason::None);
    EXPECT_EQ(result.requestId, prompt.requestId);
    EXPECT_EQ(result.sas, prompt.sas);
    EXPECT_EQ(result.intent, RequestIntent::Cooperation);
    EXPECT_EQ(result.serverDeviceName, QStringLiteral("target-pc"));
    EXPECT_EQ(result.serverFingerprint,
              QByteArray::fromStdString(SslCertConf::ins()->getFingerPrint()));
    EXPECT_EQ(client->peerFingerprint(),
              QByteArray::fromStdString(SslCertConf::ins()->getFingerPrint()));

    client->stop();
    server->Stop();
    service->Stop();
}

TEST(IpDirectProtocolTest, IpDirectRejectedByPolicy)
{
    using namespace IpDirect;
    ensureDefaultCertificate();

    auto service = std::make_shared<AsioService>();
    service->Start();

    IpDirectServer::Options serverOptions;
    serverOptions.deviceName = QStringLiteral("target-pc");
    quint16 port = 0;
    auto server = startServer(service, serverOptions, &port);
    ASSERT_NE(server, nullptr);

    std::atomic<int> promptCalls { 0 };
    server->setPolicyHandler([] { return false; });
    server->setPromptHandler([&](const PromptRequest &) { promptCalls.fetch_add(1); });

    IpDirectClient::Options clientOptions;
    clientOptions.deviceName = QStringLiteral("requester-pc");
    clientOptions.responseTimeoutMs = 3000;
    auto client = IpDirectClient::create(service, QStringLiteral("127.0.0.1"), port, clientOptions);
    ASSERT_NE(client, nullptr);
    std::atomic<bool> resultCalled { false };
    IpDirectClient::Result result;
    std::mutex mutex;
    client->setResultHandler([&](const IpDirectClient::Result &value) {
        std::lock_guard<std::mutex> locker(mutex);
        result = value;
        resultCalled.store(true);
    });
    client->start();

    ASSERT_TRUE(waitFor([&] { return resultCalled.load(); }));
    {
        std::lock_guard<std::mutex> locker(mutex);
        EXPECT_FALSE(result.accepted);
        EXPECT_EQ(result.reason, RejectReason::PolicyDisabled);
        EXPECT_FALSE(result.requestId.isEmpty());
    }
    EXPECT_EQ(promptCalls.load(), 0);
    EXPECT_EQ(server->pendingCount(), 0);

    client->stop();
    server->Stop();
    service->Stop();
}

TEST(IpDirectProtocolTest, IpDirectTimeout)
{
    using namespace IpDirect;
    ensureDefaultCertificate();

    auto service = std::make_shared<AsioService>();
    service->Start();

    IpDirectServer::Options serverOptions;
    serverOptions.deviceName = QStringLiteral("target-pc");
    serverOptions.promptTimeoutMs = 150;
    quint16 port = 0;
    auto server = startServer(service, serverOptions, &port);
    ASSERT_NE(server, nullptr);

    std::mutex mutex;
    PromptRequest prompt;
    bool promptCalled = false;
    std::atomic<int> resolutionReasons { 0 };
    server->setPolicyHandler([] { return true; });
    server->setPromptHandler([&](const PromptRequest &request) {
        std::lock_guard<std::mutex> locker(mutex);
        prompt = request;
        promptCalled = true;
    });
    server->setResolutionHandler([&](const RequestResolution &result) {
        if (!result.accepted && result.reason == RejectReason::Timeout)
            resolutionReasons.fetch_add(1);
    });

    IpDirectClient::Options clientOptions;
    clientOptions.deviceName = QStringLiteral("requester-pc");
    clientOptions.responseTimeoutMs = 3000;
    clientOptions.decisionTimeoutMs = 3000;
    auto client = IpDirectClient::create(service, QStringLiteral("127.0.0.1"), port, clientOptions);
    ASSERT_NE(client, nullptr);

    QElapsedTimer elapsed;
    elapsed.start();
    std::atomic<bool> challengeCalled { false };
    std::string challengeSas;
    std::atomic<bool> resultCalled { false };
    IpDirectClient::Result result;
    client->setChallengeHandler([&](const IpDirectClient::Challenge &value) {
        challengeSas = value.sas.toStdString();
        challengeCalled.store(true);
    });
    client->setResultHandler([&](const IpDirectClient::Result &value) {
        std::lock_guard<std::mutex> locker(mutex);
        result = value;
        resultCalled.store(true);
    });
    client->start();

    ASSERT_TRUE(waitFor([&] { return resultCalled.load(); }, 3000));
    EXPECT_GE(elapsed.elapsed(), 100);
    EXPECT_LT(elapsed.elapsed(), 2500);
    {
        std::lock_guard<std::mutex> locker(mutex);
        EXPECT_FALSE(result.accepted);
        EXPECT_EQ(result.reason, RejectReason::Timeout);
        ASSERT_TRUE(promptCalled);
        EXPECT_EQ(prompt.sas.toStdString(), challengeSas);
        EXPECT_EQ(prompt.timeoutMs, 150);
    }
    ASSERT_TRUE(waitFor([&] { return resolutionReasons.load() == 1; }));
    EXPECT_TRUE(challengeCalled.load());

    client->stop();
    server->Stop();
    service->Stop();
}

TEST(IpDirectProtocolTest, IpDirectRateLimit)
{
    using namespace IpDirect;
    ensureDefaultCertificate();

    auto service = std::make_shared<AsioService>();
    service->Start();

    IpDirectServer::Options serverOptions;
    serverOptions.deviceName = QStringLiteral("target-pc");
    serverOptions.promptTimeoutMs = 5000;
    serverOptions.rateLimitMaxRequests = 2;
    serverOptions.rateLimitWindowMs = 10000;
    quint16 port = 0;
    auto server = startServer(service, serverOptions, &port);
    ASSERT_NE(server, nullptr);

    std::atomic<int> promptCalls { 0 };
    server->setPolicyHandler([] { return true; });
    server->setPromptHandler([&](const PromptRequest &) { promptCalls.fetch_add(1); });

    auto runAttempt = [&](bool expectChallenge, RejectReason expectedReason, bool *accepted) {
        IpDirectClient::Options options;
        options.deviceName = QStringLiteral("requester-pc");
        options.responseTimeoutMs = 3000;
        options.decisionTimeoutMs = 3000;
        auto client = IpDirectClient::create(service, QStringLiteral("127.0.0.1"), port, options);
        if (!client)
            return false;
        std::atomic<bool> challengeCalled { false };
        std::atomic<bool> resultCalled { false };
        IpDirectClient::Result result;
        std::mutex mutex;
        client->setChallengeHandler([&](const IpDirectClient::Challenge &) { challengeCalled.store(true); });
        client->setResultHandler([&](const IpDirectClient::Result &value) {
            std::lock_guard<std::mutex> locker(mutex);
            result = value;
            resultCalled.store(true);
        });
        client->start();
        if (expectChallenge) {
            const bool ok = waitFor([&] { return challengeCalled.load(); }, 3000);
            client->stop();
            return ok;
        }
        const bool called = waitFor([&] { return resultCalled.load(); }, 3000);
        if (!called)
            return false;
        std::lock_guard<std::mutex> locker(mutex);
        if (accepted)
            *accepted = result.accepted;
        return result.reason == expectedReason;
    };

    ASSERT_TRUE(runAttempt(true, RejectReason::None, nullptr));
    ASSERT_TRUE(waitFor([&] { return server->pendingCount() == 0; }));
    ASSERT_TRUE(runAttempt(true, RejectReason::None, nullptr));
    ASSERT_TRUE(waitFor([&] { return server->pendingCount() == 0; }));
    bool accepted = true;
    EXPECT_TRUE(runAttempt(false, RejectReason::RateLimited, &accepted));
    EXPECT_FALSE(accepted);
    EXPECT_EQ(promptCalls.load(), 2);

    server->Stop();
    service->Stop();
}

TEST(IpDirectProtocolTest, IpDirectReplayRejected)
{
    using namespace IpDirect;
    ensureDefaultCertificate();

    auto service = std::make_shared<AsioService>();
    service->Start();

    IpDirectServer::Options serverOptions;
    serverOptions.deviceName = QStringLiteral("target-pc");
    serverOptions.promptTimeoutMs = 5000;
    quint16 port = 0;
    auto server = startServer(service, serverOptions, &port);
    ASSERT_NE(server, nullptr);

    std::atomic<int> promptCalls { 0 };
    server->setPolicyHandler([] { return true; });
    server->setPromptHandler([&](const PromptRequest &) { promptCalls.fetch_add(1); });

    const QByteArray requestId = randomRequestId();
    Message request;
    request.type = MessageType::Request;
    request.requestId = requestId;
    request.clientNonce = randomNonce();
    request.clientFingerprint = QByteArray::fromStdString(SslCertConf::ins()->getFingerPrint());
    request.clientDeviceName = "raw-client";
    request.intent = RequestIntent::Search;
    const QByteArray frame = encodeMessage(request);
    ASSERT_FALSE(frame.isEmpty());

    auto context1 = createTlsContext(false);
    ASSERT_NE(context1, nullptr);
    auto first = std::make_shared<RawTlsClient>(service, context1, port);
    first->ConnectAsync();
    ASSERT_TRUE(waitFor([&] { return first->IsHandshaked(); }));
    first->sendBytes(frame);
    ASSERT_TRUE(waitFor([&] { return promptCalls.load() == 1; }));
    ASSERT_TRUE(waitFor([&] { return server->pendingCount() == 1; }));
    EXPECT_TRUE(waitFor([&] { return first->received().size() >= kHeaderSize; }));
    Message challenge;
    EXPECT_TRUE(RequestCodec::decode(first->received(), &challenge));
    EXPECT_EQ(challenge.type, MessageType::Challenge);

    auto context2 = createTlsContext(false);
    ASSERT_NE(context2, nullptr);
    auto second = std::make_shared<RawTlsClient>(service, context2, port);
    second->ConnectAsync();
    ASSERT_TRUE(waitFor([&] { return second->IsHandshaked(); }));
    second->sendBytes(frame);
    ASSERT_TRUE(waitFor([&] { return second->received().size() >= kHeaderSize; }));
    Message replayReply;
    ASSERT_TRUE(waitFor([&] {
        return !second->received().isEmpty()
                && RequestCodec::decode(second->received(), &replayReply);
    }));
    EXPECT_EQ(replayReply.type, MessageType::Reject);
    EXPECT_EQ(replayReply.reason, RejectReason::Replay);
    EXPECT_EQ(promptCalls.load(), 1);
    EXPECT_EQ(server->pendingCount(), 1);

    first->DisconnectAsync();
    second->DisconnectAsync();
    server->Stop();
    service->Stop();
}

TEST(IpDirectProtocolTest, IpDirectNoBusinessRpc)
{
    using namespace IpDirect;
    ensureDefaultCertificate();

    auto service = std::make_shared<AsioService>();
    service->Start();

    IpDirectServer::Options serverOptions;
    serverOptions.deviceName = QStringLiteral("target-pc");
    serverOptions.promptTimeoutMs = 3000;
    quint16 port = 0;
    auto server = startServer(service, serverOptions, &port);
    ASSERT_NE(server, nullptr);

    std::atomic<int> promptCalls { 0 };
    server->setPolicyHandler([] { return true; });
    server->setPromptHandler([&](const PromptRequest &) { promptCalls.fetch_add(1); });

    auto expectRejected = [&](const QByteArray &payload, RejectReason expected) {
        auto context = createTlsContext(false);
        if (!context)
            return false;
        auto client = std::make_shared<RawTlsClient>(service, context, port);
        client->ConnectAsync();
        if (!waitFor([&] { return client->IsHandshaked(); }))
            return false;
        client->sendBytes(payload);
        Message reply;
        const bool ok = waitFor([&] {
            return !client->received().isEmpty()
                    && RequestCodec::decode(client->received(), &reply);
        }, 3000);
        client->DisconnectAsync();
        return ok && reply.type == MessageType::Reject && reply.reason == expected;
    };

    // A normal cooperation RPC-looking payload is not a valid direct request.
    const QByteArray businessJson =
            R"({"id":"00000000-0000-0000-0000-000000000000","mask":1002,"json_msg":"{}"})";
    EXPECT_TRUE(expectRejected(businessJson, RejectReason::Malformed));

    // A frame that is structurally valid but not a Request in the first
    // phase is rejected as an invalid state.
    Message wrongType;
    wrongType.type = MessageType::Challenge;
    wrongType.requestId = randomRequestId();
    wrongType.clientNonce = randomNonce();
    wrongType.serverNonce = randomNonce();
    wrongType.clientFingerprint = QByteArray::fromStdString(SslCertConf::ins()->getFingerPrint());
    wrongType.serverFingerprint = QByteArray::fromStdString(SslCertConf::ins()->getFingerPrint());
    wrongType.sas = computeSas(wrongType.clientFingerprint, wrongType.serverFingerprint,
                               wrongType.clientNonce, wrongType.serverNonce,
                               wrongType.requestId).toLatin1();
    EXPECT_TRUE(expectRejected(encodeMessage(wrongType), RejectReason::InvalidState));

    // Declared payload length beyond the frame limit is rejected before parse.
    QByteArray hugeHeader;
    hugeHeader.append('I');
    hugeHeader.append('D');
    hugeHeader.append(static_cast<char>(kProtocolVersion));
    hugeHeader.append(static_cast<char>(MessageType::Request));
    hugeHeader.append(static_cast<char>(0xff));
    hugeHeader.append(static_cast<char>(0xff));
    hugeHeader.append(QByteArray(64, 'x'));
    EXPECT_TRUE(expectRejected(hugeHeader, RejectReason::Malformed));

    EXPECT_EQ(promptCalls.load(), 0);

    server->Stop();
    service->Stop();
}
