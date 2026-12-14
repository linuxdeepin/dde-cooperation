// SPDX-FileCopyrightText: 2023-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "comshare.h"

#include <QDateTime>
#include <QTime>

namespace {
// 用户从点击“连接”到对端接受并回 SHARE_START 的宽限期，超时后待确认状态作废
constexpr qint64 kSharePendingTimeoutMs = 5 * 60 * 1000;
}

Comshare::Comshare()
{

}

Comshare::~Comshare()
{

}

Comshare *Comshare::instance()
{
    static Comshare s;
    return &s;
}

void Comshare::updateStatus(const CurrentStatus st)
{
    QWriteLocker lk(&_lock);
    _cur_status = st;
}

void Comshare::updateComdata(const QString &appName, const QString &tarappName, const QString &ip)
{
    QWriteLocker lk(&_lock);
    _target_app.remove(appName);
    _target_app.insert(appName, tarappName);
    _target_ip.remove(appName);
    _target_ip.insert(appName, ip);
}

QString Comshare::targetAppName(const QString &appName)
{
    QReadLocker lk(&_lock);
    return _target_app.value(appName);
}

QString Comshare::targetIP(const QString &appName)
{
    QReadLocker lk(&_lock);
    return _target_ip.value(appName);
}

CurrentStatus Comshare::currentStatus()
{
    QReadLocker lk(&_lock);
    return static_cast<CurrentStatus>(_cur_status.load());
}

bool Comshare::checkTransCanConnect()
{
    QReadLocker lk(&_lock);
    return _cur_status <= CurrentStatus::CURRENT_STATUS_DISCONNECT ||
            _cur_status > CURRENT_STATUS_TRAN_FILE_RCV;
}

void Comshare::searchIp(const QString &token, const int64 time)
{
    QMutexLocker lk(&_search_lock);
    _search_ips.insert(token, time);
}

bool Comshare::checkSearchRes(const QString &token, const int64 time)
{
    QMutexLocker lk(&_search_lock);
    if (!_search_ips.contains(token)) {
        return false;
    }
    for (auto it = _search_ips.begin(); it != _search_ips.end();) {
        if (it.value() <= time) {
            it = _search_ips.erase(it);
        } else {
            it++;
        }
    }

    return true;
}

void Comshare::addPendingShareConnect(const QString &ip)
{
    if (ip.isEmpty())
        return;
    QMutexLocker lk(&_share_pending_lock);
    _pending_share_connects.insert(ip, QDateTime::currentMSecsSinceEpoch());
}

bool Comshare::checkPendingShareConnect(const QString &ip)
{
    QMutexLocker lk(&_share_pending_lock);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // 顺手清理过期的同意记录，避免陈旧状态长期放行
    for (auto it = _pending_share_connects.begin(); it != _pending_share_connects.end();) {
        if (now - it.value() > kSharePendingTimeoutMs)
            it = _pending_share_connects.erase(it);
        else
            ++it;
    }
    auto it = _pending_share_connects.find(ip);
    if (it == _pending_share_connects.end())
        return false;
    // 会话内可能有多次重连/重新共享，刷新时间但保留同意
    it.value() = now;
    return true;
}

void Comshare::removePendingShareConnect(const QString &ip)
{
    QMutexLocker lk(&_share_pending_lock);
    _pending_share_connects.remove(ip);
}
