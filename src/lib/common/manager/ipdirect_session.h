// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef IPDIRECT_SESSION_H
#define IPDIRECT_SESSION_H

#include "ipdirect_protocol.h"
#include "common/constant.h"

#include <QByteArray>
#include <QHash>
#include <QString>

#include <functional>
#include <memory>
#include <mutex>

class AsioService;

namespace IpDirect {

class IpDirectServer;
class IpDirectClient;

// Coordinates the restricted IP direct request flow with trust pinning:
// - target side: owns the independent IP direct listener, enforces the local
//   IP direct policy, forwards prompts, and writes TrustedClients before
//   accepting a peer.
// - requester side: runs IpDirectClient and writes TrustedServers after an
//   accepted, SAS-verified request. Reconnect attempts should try the normal
//   trusted-certificate session first and only call requestConnection on
//   failure, so already paired peers never prompt again.
class Coordinator : public std::enable_shared_from_this<Coordinator>
{
public:
    struct Options {
        quint16 port { kDefaultPort };
        QString deviceName;
        int promptTimeoutMs { kConfirmRequestTimeoutMs };
        int handshakeTimeoutMs { 5000 };
        int requestReadTimeoutMs { 5000 };
        int responseTimeoutMs { 5000 };
        int decisionTimeoutMs { kPromptDecisionTimeoutMs };
        int rateLimitWindowMs { 10000 };
        int rateLimitMaxRequests { 5 };
        int replayTtlMs { 300000 };
        int maxPendingRequests { 16 };
    };

    struct PromptInfo {
        QByteArray requestId;
        QString sourceIp;
        QString deviceName;
        QString sas;
        QByteArray clientFingerprint;
        RequestIntent intent { RequestIntent::Unknown };
        int timeoutMs { 0 };
    };

    struct RequestResult {
        bool accepted { false };
        RejectReason reason { RejectReason::None };
        QString targetAddress;
        QString serverDeviceName;
        QString sas;
        QByteArray serverFingerprint;
        QByteArray requestId;
        RequestIntent intent { RequestIntent::Unknown };
    };

    using PolicyHandler = std::function<bool()>;
    using PromptHandler = std::function<void(const PromptInfo &)>;
    using PromptResolvedHandler = std::function<void(const PromptInfo &, bool accepted,
                                                      RejectReason reason)>;
    using ChallengeHandler = std::function<void(const QString &address,
                                                const QString &serverDeviceName,
                                                const QString &sas)>;
    using ResultHandler = std::function<void(const RequestResult &)>;

    Coordinator();
    explicit Coordinator(const Options &options);
    ~Coordinator();

    bool startServer();
    void stopServer();
    void setPolicyHandler(PolicyHandler handler);
    void setPromptHandler(PromptHandler handler);
    void setPromptResolvedHandler(PromptResolvedHandler handler);
    void setDeviceName(const QString &deviceName);

    bool respond(const QByteArray &requestId, bool accept);
    bool rejectRequest(const QByteArray &requestId, RejectReason reason);
    int pendingPromptCount() const;

    void requestConnection(const QString &address, quint16 port, const QString &deviceName,
                           ChallengeHandler challengeHandler = {},
                           ResultHandler resultHandler = {},
                           RequestIntent intent = RequestIntent::Unknown);
    void cancelRequest(const QString &address = QString());
    bool isRequesting() const;

private:
    bool pinPeerFingerprint(const QByteArray &fingerprint, bool peerIsServer);

    Options _options;
    std::shared_ptr<AsioService> _service;
    std::shared_ptr<IpDirectServer> _server;

    mutable std::mutex _mutex;
    PolicyHandler _policyHandler;
    PromptHandler _promptHandler;
    PromptResolvedHandler _promptResolvedHandler;
    QHash<QByteArray, PromptInfo> _prompts;

    std::shared_ptr<IpDirectClient> _client;
    QString _requestAddress;
    ChallengeHandler _challengeHandler;
    ResultHandler _resultHandler;
};

}   // namespace IpDirect

#endif   // IPDIRECT_SESSION_H
