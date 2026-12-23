// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef NETWORKUTIL_H
#define NETWORKUTIL_H

#include "manager/ipdirect_protocol.h"

#include <QString>
#include <QObject>
#include <QSharedPointer>

namespace cooperation_core {

class NetworkUtilPrivate;
class NetworkUtil : public QObject
{
    Q_OBJECT
public:
    static NetworkUtil *instance();

    // setting
    void setStorageFolder(const QString &folder);
    QString getStorageFolder() const;
    QString getConfirmTargetAddress() const;
    QString pairingPin() const;

    void pingTarget(const QString &ip);
    void reqTargetInfo(const QString &ip);
    void disconnectRemote(const QString &ip);

    // login & combi request
    void doNextCombiRequest(const QString &ip);

    //transfer
    void tryTransApply(const QString &ip);
    void sendTransApply(const QString &ip);
    void replyTransRequest(bool agree, const QString &targetIp);
    void cancelTrans(const QString &targetIp);
    void doSendFiles(const QStringList &fileList, const QString &targetIp);

    //Keymouse sharing
    void tryShareApply(const QString &ip, const QString &selfprint);
    void sendShareApply(const QString &ip);
    void sendDisconnectShareEvents(const QString &ip);
    void replyShareRequest(bool agree, const QString &selfprint, const QString &targetIp,
                           bool tunnelSupported = false);
    void replyShareRequestBusy(const QString &targetIp);
    void cancelApply(const QString &type, const QString &targetIp);

    // reverse tunnel
    void sendMeshReady(const QString &ip);
    void setTunnelPeer(const QString &ip);
    quint16 startTunnelForward(const QString &serviceId);
    void stopTunnels();
    bool isTunnelForwarding() const;

    QString deviceInfoStr();

    bool isCurrentlyCooperating();
    // Accepts/rejects a deferred first-connection handshake prompt (the
    // cooperation/file-transfer notification) and authorizes the matching
    // first business request on accept.
    bool respondProtocolRequest(const QByteArray &requestId, bool accept);
    bool rejectProtocolRequest(const QByteArray &requestId,
                               IpDirect::RejectReason reason);
    bool consumeProtocolRequestGrant(const QString &fingerprint,
                                      IpDirect::RequestIntent intent);

    void stop();

public slots:
    void trySearchDevice(const QString &ip);
    void updateStorageConfig(const QString &value);

private:
    friend class NetworkUtilPrivate;
    explicit NetworkUtil(QObject *parent = nullptr);
    ~NetworkUtil();

private:
    QSharedPointer<NetworkUtilPrivate> d { nullptr };
    QString _selfFingerPrint;
    QPair<int, QString> _nextCombi;
};

}   // namespace cooperation_core

#endif   // NETWORKUTIL_H
