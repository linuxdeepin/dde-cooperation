// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef IPDIRECT_CHANNEL_H
#define IPDIRECT_CHANNEL_H

#include "ipdirect_protocol.h"
#include "common/constant.h"

#include "asio/ssl_client.h"
#include "asio/ssl_server.h"
#include "asio/timer.h"

#include <QHash>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace IpDirect {

struct PromptRequest {
    QByteArray requestId;
    QString sourceIp;
    QString deviceName;
    QString sas;
    QByteArray clientFingerprint;
    QByteArray serverFingerprint;
    RequestIntent intent { RequestIntent::Unknown };
    int timeoutMs { 0 };
};

struct RequestResolution {
    QByteArray requestId;
    QString sourceIp;
    QString deviceName;
    bool accepted { false };
    RejectReason reason { RejectReason::None };
    QByteArray clientFingerprint;
    QByteArray serverFingerprint;
    QString sas;
    RequestIntent intent { RequestIntent::Unknown };
};

// Target-side listener for the restricted IP direct request protocol. It is
// intentionally a separate SSL listener from the normal cooperation session:
// no RPC/tunnel/transfer data is handled here, only small connection
// request/accept/reject frames.
class IpDirectServer : public NetUtil::Asio::SSLServer
{
public:
    struct Options {
        quint16 port { kDefaultPort };
        QString deviceName;
        int handshakeTimeoutMs { 5000 };
        int requestReadTimeoutMs { 5000 };
        int promptTimeoutMs { kConfirmRequestTimeoutMs };
        int rateLimitWindowMs { 10000 };
        int rateLimitMaxRequests { 5 };
        int replayTtlMs { 300000 };
        int maxPendingRequests { 16 };
    };

    // Return true to allow the request (which then requires user
    // confirmation); false makes the server reject with PolicyDisabled.
    using PolicyHandler = std::function<bool()>;
    using PromptHandler = std::function<void(const PromptRequest &)>;
    using ResolutionHandler = std::function<void(const RequestResolution &)>;

    static std::shared_ptr<IpDirectServer> create(
            const std::shared_ptr<NetUtil::Asio::Service> &service,
            const Options &options);

    IpDirectServer(const std::shared_ptr<NetUtil::Asio::Service> &service,
                   const Options &options);
    ~IpDirectServer() override;

    bool start();
    bool Stop() override;

    void setPolicyHandler(PolicyHandler handler);
    void setPromptHandler(PromptHandler handler);
    void setResolutionHandler(ResolutionHandler handler);
    void setDeviceName(const QString &deviceName);

    // Resolve a pending prompt. Returns true when the request was pending.
    bool respond(const QByteArray &requestId, bool accept);
    bool reject(const QByteArray &requestId, RejectReason reason);
    int pendingCount() const;

    const Options &options() const { return _options; }

protected:
    std::shared_ptr<NetUtil::Asio::SSLSession> CreateSession(
            const std::shared_ptr<NetUtil::Asio::SSLServer> &server) override;
    void onDisconnected(std::shared_ptr<NetUtil::Asio::SSLSession> &session) override;
    void onError(int error, const std::string &category,
                 const std::string &message) override;

private:
    friend class IpDirectSession;

    struct PendingRequest {
        QByteArray requestId;
        std::string sessionId;
        QString sourceIp;
        QString deviceName;
        QByteArray clientFingerprint;
        QByteArray serverFingerprint;
        QByteArray clientNonce;
        QByteArray serverNonce;
        QByteArray serverDeviceName;
        RequestIntent intent { RequestIntent::Unknown };
        QString sas;
        std::function<bool(const QByteArray &frame, bool closeAfterSend)> send;
        std::shared_ptr<NetUtil::Asio::Timer> timer;
    };

    void handleRequest(const std::string &sessionId,
                       const QString &sourceIp,
                       const QByteArray &peerFingerprint,
                       const Message &request,
                       std::function<bool(const QByteArray &, bool)> send);
    void handleCancel(const std::string &sessionId, const QByteArray &requestId);
    void handleSessionClosed(const std::string &sessionId);
    bool resolveRequest(const QByteArray &requestId, bool accepted, RejectReason reason);
    bool registerRequestIdLocked(const QByteArray &requestId, qint64 now);
    bool allowRateLocked(const QString &sourceIp, qint64 now);
    qint64 steadyNowMs() const;

    Options _options;
    QString _deviceName;
    QByteArray _serverFingerprint;

    mutable std::mutex _mutex;
    PolicyHandler _policyHandler;
    PromptHandler _promptHandler;
    ResolutionHandler _resolutionHandler;
    QHash<QByteArray, std::shared_ptr<PendingRequest>> _pending;
    QHash<QByteArray, qint64> _seenRequestIds;
    QHash<QString, QVector<qint64>> _rateEvents;
};

// Requester-side client for the restricted IP direct request protocol.
class IpDirectClient : public NetUtil::Asio::SSLClient
{
public:
    struct Options {
        QString deviceName;
        RequestIntent intent { RequestIntent::Unknown };
        int responseTimeoutMs { 5000 };
        int decisionTimeoutMs { kPromptDecisionTimeoutMs };
    };

    struct Challenge {
        QByteArray requestId;
        QString sas;
        QString serverDeviceName;
        QByteArray serverFingerprint;
    };

    struct Result {
        bool accepted { false };
        RejectReason reason { RejectReason::None };
        QByteArray requestId;
        QString sas;
        QString serverDeviceName;
        QByteArray serverFingerprint;
        QString serverAddress;
        RequestIntent intent { RequestIntent::Unknown };
    };

    using ChallengeHandler = std::function<void(const Challenge &)>;
    using ResultHandler = std::function<void(const Result &)>;

    static std::shared_ptr<IpDirectClient> create(
            const std::shared_ptr<NetUtil::Asio::Service> &service,
            const QString &address, quint16 port,
            const Options &options);

    IpDirectClient(const std::shared_ptr<NetUtil::Asio::Service> &service,
                   const std::shared_ptr<NetUtil::Asio::SSLContext> &context,
                   const QString &address, quint16 port,
                   const Options &options);
    ~IpDirectClient() override = default;

    void start();
    void cancel();
    void stop();

    void setChallengeHandler(ChallengeHandler handler);
    void setResultHandler(ResultHandler handler);

    bool isFinished() const;
    QByteArray requestId() const;
    QString sas() const;
    QByteArray peerFingerprint() const;

protected:
    void onHandshaked() override;
    void onReceived(const void *buffer, size_t size) override;
    void onDisconnected() override;
    void onError(int error, const std::string &category,
                 const std::string &message) override;

private:
    enum class State {
        Idle,
        Connecting,
        WaitingChallenge,
        WaitingDecision,
        Finished,
    };

    void handleMessage(const Message &message);
    void rescheduleTimer(int timeoutMs, RejectReason reason);
    void finish(bool accepted, RejectReason reason);
    void handleFrame(const QByteArray &frame);

    Options _options;
    QString _serverAddress;
    QByteArray _localFingerprint;
    QByteArray _peerFingerprint;
    QByteArray _serverFingerprint;
    QByteArray _requestId;
    QByteArray _clientNonce;
    QByteArray _serverNonce;
    QByteArray _sas;
    QByteArray _serverDeviceName;
    QByteArray _buffer;
    std::shared_ptr<NetUtil::Asio::Timer> _timer;

    mutable std::mutex _mutex;
    State _state { State::Idle };
    ChallengeHandler _challengeHandler;
    ResultHandler _resultHandler;
};

}   // namespace IpDirect

#endif   // IPDIRECT_CHANNEL_H
