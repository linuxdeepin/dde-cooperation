// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef TRANSFERHELPER_H
#define TRANSFERHELPER_H

#include "global_defines.h"
#include "discover/deviceinfo.h"
#include "common/log.h"

namespace cooperation_core {

class TransferHelperPrivate;
class TransferHelper : public QObject
{
    Q_OBJECT

public:
    enum TransferStatus {
        Idle,
        Confirming,
        Connecting,
        Transfering
    };

    enum TransferType {
        Server,
        Client,
    };

    enum FileLocationMode {
        NoLocation,
        OpenDirectory,
        SelectFile
    };
    static FileLocationMode fileLocationMode(const QString &path);
    static QStringList explorerSelectArguments(const QString &path);

    static TransferHelper *instance();

    void registBtn();
    static void buttonClicked(const QString &id, const DeviceInfoPointer info);
    static bool buttonVisible(const QString &id, const DeviceInfoPointer info);
    static bool buttonClickable(const QString &id, const DeviceInfoPointer info);

signals:
    void deliverMessage(const QString &app, const QStringList &msg);

public Q_SLOTS:
    //common
    void transferResult(bool result, const QString &msg);
    void updateProgress(int value, const QString &remainTime);
    void onTransChanged(int status, const QString &path, quint64 size);

    //sever
    void sendFiles(const QString &ip, const QString &devName, const QStringList &fileList);
    TransferStatus transferStatus();
    void onConnectStatusChanged(int result, const QString &msg, const bool isself);
    void waitForConfirm();
    void cancelTransferApply();
    void accepted();
    void rejected();
    void cancelTransfer(bool click);
    void onVerifyTimeout();

    //client
    void openFileLocation(const QString &path);
    void onActionTriggered(const QString &action);
    void notifyIpDirectRequest(const QString &nick, const QString &ip,
                                const QString &sas, const QByteArray &requestId);
    void setIpDirectVerificationCode(const QString &sas);
    void notifyTransferRequest(const QString &nick, const QString &ip,
                               const QByteArray &peerFingerprint = QByteArray());
    void showProtocolHandshakeFailure(const QString &message);
    void onIpDirectRequestFailed(const QByteArray &requestId);
    void handleCancelTransferApply();
    void cancelPendingRequest();

    // exception: network connection(ping out) or other io
    void onTransferExcepted(int type, const QString &remote);

    // notification management
    void closeAllNotifications();

private:
    explicit TransferHelper(QObject *parent = nullptr);
    ~TransferHelper();

    void updateTransProgress(uint64_t current);

private:
    QSharedPointer<TransferHelperPrivate> d { nullptr };
};

}   // namespace cooperation_core

#endif   // TRANSFERHELPER_H
