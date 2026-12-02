// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CORE_CONFIG_H
#define CORE_CONFIG_H

#include <stdint.h>
#include <string.h>
#include "co/byte_order.h"
#include "co/rand.h"
#include "co/os.h"
#include "co/log.h"
#include "co/path.h"
#include "co/co.h"
#include "utils.h"

#include <QSettings>
#include <QReadWriteLock>
#include <QDateTime>

#define KEY_HOSTUUID "hostuuid"
// 配对确认/凭据回传在途状态有效期（评审 M02：无超时会永久驻留）
#define PAIRING_EXPIRE_MS 60000
#define KEY_NICKNAME "nickname"
#define KEY_MODE "privacymode"
#define KEY_AUTHPIN "authpin"

class DaemonConfig
{
public:
    DaemonConfig() {
        _fileConfig = new QSettings(Util::configPath(), QSettings::IniFormat);
    }
    ~DaemonConfig() {}

    static DaemonConfig *instance()
    {
        static DaemonConfig ins;
        return &ins;
    }

    QSettings* settings()
    {
        return _fileConfig;
    }

    bool needConfirm()
    {
        return false;
    }

    // 所有值都设置为string类型
    void setAppConfig(fastring appname, fastring key, fastring value)
    {
        QWriteLocker lk(&_config_mutex);
        QString groupname(appname.c_str());
        _fileConfig->beginGroup(groupname);
        _fileConfig->setValue(key.c_str(), value.c_str());
        _fileConfig->endGroup();
    }

    // 所有值都返回为string类型，外部再转换
    fastring getAppConfig(fastring appname, fastring key)
    {
        QReadLocker lk(&_config_mutex);
        QString groupname(appname.c_str());
        fastring value = "";
        _fileConfig->beginGroup(groupname);
        value = _fileConfig->value(key.c_str(), "").toString().toStdString();
        _fileConfig->endGroup();
        return value;
    }

    void initPin()
    {
        fastring pin = "";
        {
            QReadLocker lk(&_config_mutex);
            pin = _fileConfig->value(KEY_AUTHPIN).toString().toStdString();
        }
        if (pin.empty()) {
            refreshPin();
        } else {
            _pinCode = pin;
        }
    }

    const fastring getPin()
    {
        QReadLocker lk(&_pin_mutex);
        return _pinCode;
    }

    void setPin(fastring pin)
    {
        QWriteLocker lk(&_pin_mutex);
        _pinCode = pin;
        QWriteLocker ckl(&_config_mutex);
        _fileConfig->setValue(KEY_AUTHPIN, _pinCode.c_str());
    }

    const fastring refreshPin()
    {
        QWriteLocker lk(&_pin_mutex);
        _pinCode = Util::genRandPin();
        QWriteLocker ckl(&_config_mutex);
        _fileConfig->setValue(KEY_AUTHPIN, _pinCode.c_str());

        return _pinCode;
    }

    const fastring getUUID() {
        QReadLocker lk(&_config_mutex);
        QString uuid = _fileConfig->value(KEY_HOSTUUID).toString();
        return uuid.toStdString();
    }

    void setUUID(const char *name) {
        QWriteLocker lk(&_config_mutex);
        _fileConfig->setValue(KEY_HOSTUUID, name);
    }

    const fastring getNickName() {
        QReadLocker lk(&_config_mutex);
        QString nick = _fileConfig->value(KEY_NICKNAME).toString();
        return nick.toStdString();
    }

    void setNickName(const char *name) {
        QWriteLocker lk(&_config_mutex);
        _fileConfig->setValue(KEY_NICKNAME, name);
    }

    int getMode() {
        QReadLocker lk(&_config_mutex);
        return _fileConfig->value(KEY_MODE).toInt();
    }

    void setMode(int mode) {
        QWriteLocker lk(&_config_mutex);
        _fileConfig->setValue(KEY_MODE, mode);
    }

    void saveRemoteSession(fastring session)
    {
        _remote_sessionId = session;
    }

    fastring getRemoteSession()
    {
        return _remote_sessionId;
    }

    void saveAuthed(fastring token)
    {
        QWriteLocker lk(&_token_mutex);
        _authedToken = token;
    }

    const fastring getAuthed()
    {
        QReadLocker lk(&_token_mutex);
        return _authedToken;
    }

    void setTargetName(const char *name)
    {
        _targetName = fastring(name);
    }

    const fastring getStorageDir()
    {
        fastring home = os::homedir();
        if (_targetName.empty()) {
            // 默认使用下载目录
            _storageDir = path::join(home, "Downloads");
        } else {
            _storageDir = path::join(path::join(home, "Downloads"), _targetName);
        }
        return _storageDir;
    }

    const fastring getStorageDir(const fastring &appName)
    {
        fastring home;
        home = getAppConfig(appName, "storagedir");
        if (home.empty())
            home = getStorageDir();

        return home;
    }

    // ---- UT-2026-0142 认证加固：会话与配对凭据 ----
    // 已认证会话：登录成功后按对端地址记录随机会话令牌，敏感消息须来自已认证地址
    void sessionAuth(const QString &peerIp, const QString &token)
    {
        QWriteLocker lk(&_session_mutex);
        _session_tokens.insert(peerIp, token);
    }

    QString sessionToken(const QString &peerIp)
    {
        QReadLocker lk(&_session_mutex);
        return _session_tokens.value(peerIp);
    }

    void sessionDrop(const QString &peerIp)
    {
        QWriteLocker lk(&_session_mutex);
        _session_tokens.remove(peerIp);
    }

    // 配对凭据：按对端地址持久化（QSettings 组 pair/<ip>）
    void setPairCred(const QString &peerIp, const QString &cred)
    {
        QWriteLocker lk(&_config_mutex);
        _fileConfig->beginGroup("pair/" + peerIp);
        _fileConfig->setValue("cred", cred);
        _fileConfig->endGroup();
        _fileConfig->sync();
    }

    QString pairCred(const QString &peerIp)
    {
        QReadLocker lk(&_config_mutex);
        QString v;
        _fileConfig->beginGroup("pair/" + peerIp);
        v = _fileConfig->value("cred").toString();
        _fileConfig->endGroup();
        return v;
    }

    void clearPairCred(const QString &peerIp)
    {
        QWriteLocker lk(&_config_mutex);
        _fileConfig->beginGroup("pair/" + peerIp);
        _fileConfig->remove("");
        _fileConfig->endGroup();
        _fileConfig->sync();
    }

    // 发起方：appName -> 对端地址（登录响应时定位配对凭据）
    void setLastPeer(const QString &appName, const QString &peerIp)
    {
        QWriteLocker lk(&_pair_mutex);
        _last_peers.insert(appName, peerIp);
    }

    QString lastPeer(const QString &appName)
    {
        QReadLocker lk(&_pair_mutex);
        return _last_peers.value(appName);
    }

    // 接收方在途配对：等待本机用户确认（60s 内有效，超时自动失效；只能被 handleReplyPairing 消费）
    void pairingConfirmAdd(const QString &peerIp, const QString &peerName)
    {
        QWriteLocker lk(&_pair_mutex);
        _pair_confirm_pending.insert(peerIp, peerName);
        _pair_confirm_time.insert(peerIp, QDateTime::currentMSecsSinceEpoch());
    }

    QString pairingConfirmTake(const QString &peerIp)
    {
        QWriteLocker lk(&_pair_mutex);
        // 评审 M02：超时的在途确认视为不存在，避免陈旧状态被误消费
        if (_pair_confirm_time.value(peerIp, 0) + PAIRING_EXPIRE_MS < QDateTime::currentMSecsSinceEpoch())
            _pair_confirm_pending.remove(peerIp);
        _pair_confirm_time.remove(peerIp);
        return _pair_confirm_pending.take(peerIp);
    }

    // 发起方在途配对：等待对端回传凭据（60s 内有效；对端拒绝回执/超时均自动失效）
    void pairingCredAwaitAdd(const QString &peerIp)
    {
        QWriteLocker lk(&_pair_mutex);
        if (!_pair_cred_awaited.contains(peerIp))
            _pair_cred_awaited.append(peerIp);
        _pair_cred_await_time.insert(peerIp, QDateTime::currentMSecsSinceEpoch());
    }

    bool pairingCredAwaitTake(const QString &peerIp)
    {
        QWriteLocker lk(&_pair_mutex);
        // 评审 M02：超时的在途等待视为不存在
        if (_pair_cred_await_time.value(peerIp, 0) + PAIRING_EXPIRE_MS < QDateTime::currentMSecsSinceEpoch())
            _pair_cred_awaited.removeAll(peerIp);
        _pair_cred_await_time.remove(peerIp);
        int i = _pair_cred_awaited.indexOf(peerIp);
        if (i < 0)
            return false;
        _pair_cred_awaited.removeAt(i);
        return true;
    }

private:
    fastring _pinCode;
    fastring _remote_sessionId;
    fastring _authedToken;
    fastring _storageDir;
    fastring _targetName;

    QSettings *_fileConfig;
    QReadWriteLock _config_mutex;

    QMap<QString, QString> _session_tokens;
    QMap<QString, QString> _last_peers;
    QMap<QString, QString> _pair_confirm_pending;
    QMap<QString, qint64> _pair_confirm_time;
    QList<QString> _pair_cred_awaited;
    QMap<QString, qint64> _pair_cred_await_time;
    QReadWriteLock _session_mutex;
    QReadWriteLock _pair_mutex;
    QReadWriteLock _pin_mutex;
    QReadWriteLock _token_mutex;
};

enum status {
    ready = 0,
    connected = 1,
    transferring = 2,
    result = 3,
};

#endif
