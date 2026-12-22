// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef COOPERATIONMANAGER_P_H
#define COOPERATIONMANAGER_P_H

#include "discover/deviceinfo.h"
#include "dialogs/cooperationtaskdialog.h"

#include "net/cooconstrants.h"

#ifdef linux
#    include <QDBusInterface>
#    include <net/linux/noticeutil.h>
#else
#    include <net/win/noticeutil.h>
#endif
#include <QTimer>

namespace cooperation_core {

class ShareHelper;
class ShareHelperPrivate : public QObject
{
    Q_OBJECT
public:
    explicit ShareHelperPrivate(ShareHelper *qq);

    CooperationTaskDialog *taskDialog();
    void initConnect();
    void notifyMessage(const QString &body, const QStringList &actions, int expireTimeout);
    void reportConnectionData();

    // cooperation client startup: direct first, tunnel fallback
    void startMeshClient();
    void probeMeshServer(const QString &ip, int attemptsLeft);
    void startMeshTunnel(const QString &ip);

public Q_SLOTS:
    void onActionTriggered(const QString &action);
    void stopCooperation();
    void cancelShareApply();
    void onSessionDisconnected();
    void onAppAttributeChanged(const QString &group, const QString &key, const QVariant &value);

public:
    ShareHelper *q;

    CooperationTaskDialog *ctDialog { nullptr };

    bool isRecvMode { true };
    bool isReplied { false };
    bool isTimeout { false };

    QTimer confirmTimer;
    QTimer meshReadyTimer;

    // 对端是否支持反向隧道（来自 APPLY_SHARE 的第四个字段）
    bool peerSupportsTunnel { false };
    // 当前协同隧道使用的本地端口，0 表示直连
    quint16 tunnelPort { 0 };
    bool useTunnel { false };

    // 作为接收方时，发送方的ip
    QString senderDeviceIp;
    // 作为发送方时，为接收方设备信息；作为接收方时，为发送方设备信息
    DeviceInfoPointer targetDeviceInfo { nullptr };
    QString targetDevName;
    QString recvServerPrint { "" };
    QByteArray ipDirectRequestId;
    QString selfFingerPrint { "" };

    NoticeUtil *notice { nullptr };
};

}   // namespace cooperation_core

#endif   // COOPERATIONMANAGER_P_H
