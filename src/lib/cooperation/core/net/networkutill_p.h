// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef NETWORKUTIL_P_H
#define NETWORKUTIL_P_H

#include "global_defines.h"
#include "discover/deviceinfo.h"
#include "manager/ipdirect_session.h"
#include "helper/dialogs/ipdirectdialog.h"

#include <QObject>
#include <QHash>
#include <QPointer>

#include <atomic>
#include <memory>

class SessionManager;
class TunnelManager;
namespace cooperation_core {

class NetworkUtil;
class NetworkUtilPrivate : public QObject
{
    friend class NetworkUtil;
    Q_OBJECT
public:
    explicit NetworkUtilPrivate(NetworkUtil *qq);
    ~NetworkUtilPrivate();

    QString getStorageFolder() const;

    QString getConfirmTargetAddress() const;

    // Select the tunnel peer when no cooperation is active. A different peer
    // already using the tunnel is never replaced, so an active cooperation
    // session keeps working.
    bool ensureTunnelPeer(const QString &ip);

public Q_SLOTS:
    void handleConnectStatus(int result, QString reason);
    void handleTransChanged(int status, const QString &path, quint64 size);
    void handleAsyncRpcResult(int32_t type, const QString response);

private:
    struct ProtocolRequestGrant {
        QString fingerprint;
        IpDirect::RequestIntent intent { IpDirect::RequestIntent::Unknown };
        qint64 expiresAtMs { 0 };
    };

    void connectPeer(const QString &ip, IpDirect::RequestIntent intent);
    void startIpDirectRequest(const QString &ip, IpDirect::RequestIntent intent);
    void showIpDirectPrompt(const IpDirect::Coordinator::PromptInfo &info);
    void closeIpDirectPrompt(const QByteArray &requestId);
    void handleIpDirectChallenge(const QString &address, const QString &serverDeviceName,
                                 const QString &sas);
    void handleIpDirectResult(const IpDirect::Coordinator::RequestResult &result);
    void resetPendingRequest(IpDirect::RequestIntent intent);
    void finishIpDirectSearch();
    void finishPendingSearchIfNeeded();
    void showProtocolHandshakeFailure(IpDirect::RequestIntent intent, const QString &ip,
                                       const QString &deviceName, IpDirect::RejectReason reason);
    bool respondProtocolRequest(const QByteArray &requestId, bool accept);
    bool rejectProtocolRequest(const QByteArray &requestId, IpDirect::RejectReason reason);
    void grantProtocolRequest(const QString &ip, const QByteArray &fingerprint,
                               IpDirect::RequestIntent intent);
    bool consumeProtocolRequestGrant(const QString &fingerprint,
                                      IpDirect::RequestIntent intent);

private:
    NetworkUtil *q { nullptr };
    SessionManager *sessionManager { nullptr };
    TunnelManager *tunnelManager { nullptr };

    QString confirmTargetAddress {""};   // remote ip address
    QString storageRoot = {};   //storage dir config
    QString storageFolder = {};   //sub folder under storage dir config
    int servePort;
    QString pairingPin;
    // Transfer tunnel negotiation result for the current apply/send. The
    // session callbacks run on the ASIO thread, the actions using them on the
    // GUI thread.
    std::atomic<bool> transTunnelOffered { false };   // peer offers the tunnel
    std::atomic<bool> peerTransTunnel { false };      // peer can forward for us

    std::shared_ptr<IpDirect::Coordinator> ipDirect;
    QHash<QByteArray, QPointer<IpDirectDialog>> ipDirectPromptDialogs;
    QPointer<IpDirectDialog> ipDirectRequestDialog;
    QString ipDirectRequestIp;
    IpDirect::RequestIntent ipDirectIntent { IpDirect::RequestIntent::Unknown };
    bool pendingIpSearch { false };
    QHash<QByteArray, IpDirect::Coordinator::PromptInfo> deferredProtocolPrompts;
    QHash<QString, ProtocolRequestGrant> protocolRequestGrants;
};

}

#endif   // NETWORKUTIL_P_H
