// SPDX-FileCopyrightText: 2023 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef NETWORKUTIL_P_H
#define NETWORKUTIL_P_H

#include <QObject>
#include <QTimer>

class SessionManager;
class NetworkUtil;
class NetworkUtilPrivate : public QObject
{
    struct TransferInfo
    {
        int64_t totalSize = 0;   // 总量
        int64_t transferSize = 0;   // 当前传输量
        int64_t maxTimeS = 0;   // 耗时

        void clear()
        {
            totalSize = 0;
            transferSize = 0;
            maxTimeS = 0;
        }
    };

    friend class NetworkUtil;
    Q_OBJECT
public:
    explicit NetworkUtilPrivate(NetworkUtil *qq);
    ~NetworkUtilPrivate();

    void updateTransProgress(uint64_t current, const QString &path);
    // 新协议登录挂起超时后回退 compat：V20 对端 51596 接受 TCP 但不应答新协议
    void armCompatFallback(const QString &ip);
    void cancelCompatFallback();
public Q_SLOTS:
    void handleConnectStatus(int result, QString reason);
    void handleTransChanged(int status, const QString &path, quint64 size);
    void handleAsyncRpcResult(int32_t type, const QString response);

private:
    NetworkUtil *q { nullptr };
    SessionManager *sessionManager { nullptr };
    QTimer compatFallbackTimer;   // 新协议登录挂起超时
    QString compatFallbackIp;
    TransferInfo transferInfo;
    QString transferingFile;
    QString finishfile;
    QString confirmTargetAddress {};   // remote ip address
    QString storageFolder = {};   //sub folder under storage dir config
};

#endif   // NETWORKUTIL_P_H
