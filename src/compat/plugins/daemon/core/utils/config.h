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

#include <QMap>
#include <QList>
#include <QSettings>
#include <QReadWriteLock>
#include <QDateTime>

// 配对确认/凭据回传在途状态有效期（评审 M02：无超时会永久驻留）
#define PAIRING_EXPIRE_MS 60000

#define KEY_HOSTUUID "hostuuid"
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
        return _pinCode;
    }

    void setPin(fastring pin)
    {
        _pinCode = pin;
        QWriteLocker lk(&_config_mutex);
        _fileConfig->setValue(KEY_AUTHPIN, _pinCode.c_str());
    }

    const fastring refreshPin()
    {
        _pinCode = Util::genRandPin();
        QWriteLocker lk(&_config_mutex);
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
        _authedToken = token;
    }

    const fastring getAuthed()
    {
        return _authedToken;
    }

    // UT-2026-0142 加固：按对端地址记录随机会话令牌，敏感消息须携带并匹配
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
            _storageDir = path::join(home, _targetName);
        }
        return _storageDir;
    }

    const fastring getStorageDir(const fastring &appName)
    {
        fastring home;
        home = getAppConfig(appName, "storagedir");
        if (home.empty())
            // 默认使用下载目录
            home = path::join(os::homedir(), "Downloads");

        return home;
    }


    // ---- UT-2026-0142 配对支持：按对端地址持久化配对凭据与在途确认 ----
    QString pairCred(const QString &peerIp)
    {
        QWriteLocker lk(&_pair_mutex);
        if (_pair_cred.contains(peerIp))
            return _pair_cred.value(peerIp);
        // 进程重启后从持久化配置按需加载，否则已配对凭据会“丢失”并重新弹配对
        if (_fileConfig) {
            _fileConfig->beginGroup("pair");
            const QString cred = _fileConfig->value(peerIp).toString();
            _fileConfig->endGroup();
            if (!cred.isEmpty())
                _pair_cred.insert(peerIp, cred);
            return cred;
        }
        return {};
    }

    void setPairCred(const QString &peerIp, const QString &cred)
    {
        QWriteLocker lk(&_pair_mutex);
        _pair_cred.insert(peerIp, cred);
        if (_fileConfig) {
            _fileConfig->beginGroup("pair");
            _fileConfig->setValue(peerIp, cred);
            _fileConfig->endGroup();
            _fileConfig->sync();
        }
    }

    void clearPairCred(const QString &peerIp)
    {
        QWriteLocker lk(&_pair_mutex);
        _pair_cred.remove(peerIp);
        if (_fileConfig) {
            _fileConfig->beginGroup("pair");
            _fileConfig->remove(peerIp);
            _fileConfig->endGroup();
            _fileConfig->sync();
        }
    }

    // 首连配对请求：等待本机用户确认（60s 内有效，超时自动失效）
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

    // 发起方在途配对：等待对端回传凭据（对端拒绝回执/超时均自动失效）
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
    QMap<QString, QString> _session_tokens;
    QReadWriteLock _session_mutex;
    fastring _storageDir;
    fastring _targetName;

    QSettings *_fileConfig;
    QReadWriteLock _config_mutex;

    QMap<QString, QString> _pair_cred;
    QMap<QString, QString> _pair_confirm_pending;
    QMap<QString, qint64> _pair_confirm_time;
    QList<QString> _pair_cred_awaited;
    QMap<QString, qint64> _pair_cred_await_time;
    QReadWriteLock _pair_mutex;
};

enum status {
    ready = 0,
    connected = 1,
    transferring = 2,
    result = 3,
};

#endif
