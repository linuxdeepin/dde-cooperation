// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sessionworker.h"
#include "secureconfig.h"
#include "sessionmanager.h"
#include "sslcertconf.h"

#include "common/log.h"
#include "common/commonutils.h"

#include <QHostInfo>
#include <QStandardPaths>
#include <QCoreApplication>
#include <QStorageInfo>
#include <QUuid>
#include <QMessageAuthenticationCode>

#include <chrono>


namespace {

QString computePinProof(const QString &pin, const char *role,
                        const QString &clientFingerprint,
                        const QString &serverFingerprint,
                        const QString &nonce)
{
    QByteArray data;
    data.append(role);
    data.append('|');
    data.append(clientFingerprint.toUtf8());
    data.append('|');
    data.append(serverFingerprint.toUtf8());
    data.append('|');
    data.append(nonce.toUtf8());
    return QString::fromLatin1(
            QMessageAuthenticationCode::hash(data, pin.toUtf8(), QCryptographicHash::Sha256).toHex());
}

bool constantTimeStringEquals(const std::string &a, const std::string &b)
{
    if (a.size() != b.size())
        return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

}   // namespace

SessionWorker::SessionWorker(QObject *parent)
    : QObject(parent)
{
    DLOG << "SessionWorker created";
    // create own asio service
    _asioService = std::make_shared<AsioService>();
    if (!_asioService) {
        ELOG << "carete ASIO for session worker ERROR!";
        return;
    }
    _asioService->Start();

    QObject::connect(this, &SessionWorker::onRemoteDisconnected, this, &SessionWorker::handleRemoteDisconnected, Qt::QueuedConnection);
    QObject::connect(this, &SessionWorker::onRejectConnection, this, &SessionWorker::handleRejectConnection, Qt::QueuedConnection);
}

SessionWorker::~SessionWorker()
{
    DLOG << "SessionWorker destroyed";
    _asioService->Stop();
}

bool SessionWorker::onTunnelMessage(const std::string &remote, const proto::OriginMessage &msg)
{
    return onTunnelMessage(QStringLiteral("__local__").toStdString(), remote, msg);
}

bool SessionWorker::onTunnelMessage(const std::string &sessionId, const std::string &remote,
                                    const proto::OriginMessage &msg)
{
    if (!isTunnelMessageType(msg.mask))
        return false;

    if (!isSessionAuthenticated(sessionId)) {
        WLOG << "onTunnelMessage: rejected unauthenticated session:" << sessionId
             << "remote:" << remote;
        return false;
    }

    if (static_cast<int64_t>(msg.json_msg.size()) > TUNNEL_MAX_FRAME_SIZE) {
        WLOG << "onTunnelMessage: drop oversized frame, mask:" << msg.mask
             << "size:" << msg.json_msg.size();
        return true;
    }

    QByteArray payload;
    if (!msg.json_msg.empty())
        payload = QByteArray(msg.json_msg.data(), static_cast<int>(msg.json_msg.size()));

    emit tunnelMessageReceived(msg.mask, payload, QString::fromStdString(remote));
    return true;
}

void SessionWorker::onReceivedMessage(const proto::OriginMessage &request, proto::OriginMessage *response)
{
    handleIncomingMessage(QStringLiteral("__local__").toStdString(), "", request, response);
}

void SessionWorker::onReceivedMessage(const std::string &sessionId, const std::string &remote,
                                      const proto::OriginMessage &request, proto::OriginMessage *response)
{
    handleIncomingMessage(sessionId, remote, request, response);
}

qint64 SessionWorker::nowMs() const
{
    const qint64 overrideMs = _clockOverrideMs.load();
    if (overrideMs >= 0)
        return overrideMs;
    return static_cast<qint64>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

QString SessionWorker::pinAttemptKey(const QString &remote, const std::string &sessionId) const
{
    if (!remote.isEmpty())
        return QStringLiteral("remote:") + remote;
    return QStringLiteral("session:") + QString::fromStdString(sessionId);
}

bool SessionWorker::pinMatchesLocked(const QString &candidate) const
{
    if (candidate.isEmpty() || _savedPin.isEmpty())
        return false;
    const QByteArray a = candidate.toUtf8();
    const QByteArray b = _savedPin.toUtf8();
    if (a.size() != b.size())
        return false;
    unsigned char diff = 0;
    for (int i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a.at(i) ^ b.at(i));
    return diff == 0;
}

bool SessionWorker::pinMatches(const QString &candidate) const
{
    std::lock_guard<std::mutex> locker(_authMutex);
    return pinMatchesLocked(candidate);
}

bool SessionWorker::verifyPinForLogin(const QString &remote, const std::string &sessionId,
                                      const QString &candidate)
{
    const QString key = pinAttemptKey(remote, sessionId);
    const qint64 now = nowMs();
    std::lock_guard<std::mutex> locker(_authMutex);

    if (_savedPin.isEmpty())
        return false;

    if (_pinExpiresAtMs > 0 && now >= _pinExpiresAtMs) {
        DLOG << "Pairing PIN expired";
        return false;
    }

    PinAttemptState &state = _pinAttempts[key];
    if (state.lockoutUntilMs > now) {
        DLOG << "Pairing PIN temporarily locked out for:" << remote.toStdString();
        return false;
    }

    if (!pinMatchesLocked(candidate)) {
        state.failures += 1;
        if (state.failures >= kMaxPinAttempts) {
            const int lockoutLevel = 1 + (state.failures - kMaxPinAttempts) / kMaxPinAttempts;
            qint64 delay = kPinLockoutMs;
            for (int i = 1; i < lockoutLevel; ++i)
                delay = std::min(delay * 2, kPinMaxLockoutMs);
            state.lockoutUntilMs = now + delay;
            WLOG << "Too many failed pairing PIN attempts from:" << remote.toStdString()
                 << "locked out for ms:" << delay;
        }
        return false;
    }

    _pinAttempts.remove(key);
    return true;
}

bool SessionWorker::verifyPinBoundLogin(const QString &remote, const std::string &sessionId,
                                      const LoginMessage &req, QString *serverProof)
{
    const QString key = pinAttemptKey(remote, sessionId);
    const qint64 now = nowMs();
    std::lock_guard<std::mutex> locker(_authMutex);

    if (_savedPin.isEmpty())
        return false;
    if (_pinExpiresAtMs > 0 && now >= _pinExpiresAtMs)
        return false;

    PinAttemptState &state = _pinAttempts[key];
    if (state.lockoutUntilMs > now)
        return false;

    const QString clientFingerprint =
            _sessionCertificates.value(QString::fromStdString(sessionId));
    const QString serverFingerprint =
            QString::fromStdString(SslCertConf::ins()->getFingerPrint());
    const QString nonce = QString::fromStdString(req.nonce);
    const QString expected = computePinProof(_savedPin, "client", clientFingerprint,
                                             serverFingerprint, nonce);
    const bool ok = !clientFingerprint.isEmpty() && !serverFingerprint.isEmpty()
            && !nonce.isEmpty()
            && constantTimeStringEquals(expected.toStdString(), req.auth);
    if (!ok) {
        state.failures += 1;
        if (state.failures >= kMaxPinAttempts) {
            const int lockoutLevel = 1 + (state.failures - kMaxPinAttempts) / kMaxPinAttempts;
            qint64 delay = kPinLockoutMs;
            for (int i = 1; i < lockoutLevel; ++i)
                delay = std::min(delay * 2, kPinMaxLockoutMs);
            state.lockoutUntilMs = now + delay;
            WLOG << "Too many failed pairing PIN attempts from:" << remote.toStdString()
                 << "locked out for ms:" << delay;
        }
        return false;
    }
    _pinAttempts.remove(key);
    if (serverProof) {
        *serverProof = computePinProof(_savedPin, "server", clientFingerprint,
                                       serverFingerprint, nonce);
    }
    return true;
}

std::string SessionWorker::verifyPinBoundLoginResponse(const std::string &response)
{
    PinLoginContext ctx;
    {
        std::lock_guard<std::mutex> locker(_pinLoginMutex);
        if (!_pinLoginContext.active)
            return response;
        ctx = _pinLoginContext;
        _pinLoginContext = PinLoginContext {};
    }
    auto failedResponse = []() {
        LoginMessage denied;
        return denied.as_json().serialize();
    };
    picojson::value value;
    const std::string err = picojson::parse(value, response);
    if (!err.empty()) {
        WLOG << "Rejected malformed PIN login response";
        return failedResponse();
    }
    LoginMessage reply;
    try {
        reply.from_json(value);
    } catch (...) {
        WLOG << "Rejected malformed PIN login response fields";
        return failedResponse();
    }
    const QString expected = computePinProof(ctx.pin, "server", ctx.clientFingerprint,
                                             ctx.serverFingerprint, ctx.nonce);
    if (reply.proof.empty()
        || !constantTimeStringEquals(expected.toStdString(), reply.proof)) {
        WLOG << "Rejected PIN login response: server certificate-bound proof mismatch";
        reply.auth.clear();
        reply.proof.clear();
        return reply.as_json().serialize();
    }
    return response;
}

void SessionWorker::closeServerSession(const std::string &sessionId)
{
    if (_server)
        _server->disconnectSession(sessionId);
}

bool SessionWorker::isSessionAuthenticated(const std::string &sessionId) const
{
    std::lock_guard<std::mutex> locker(_authMutex);
    const QString token = _sessionTokens.value(QString::fromStdString(sessionId));
    return !token.isEmpty();
}

void SessionWorker::setSessionAuthenticated(const std::string &sessionId, const QString &remote,
                                            const QString &token, const QString &name)
{
    std::lock_guard<std::mutex> locker(_authMutex);
    const QString key = QString::fromStdString(sessionId);
    _sessionTokens.insert(key, token);
    _sessionRemotes.insert(key, remote);
    _sessionNames.insert(key, name);
}

void SessionWorker::clearSessionAuth(const std::string &sessionId)
{
    std::lock_guard<std::mutex> locker(_authMutex);
    const QString key = QString::fromStdString(sessionId);
    _sessionTokens.remove(key);
    _sessionRemotes.remove(key);
    _sessionNames.remove(key);
    _sessionCertificates.remove(key);
}

void SessionWorker::onSessionClosed(const std::string &sessionId)
{
    const QString key = QString::fromStdString(sessionId);
    QString remote;
    {
        std::lock_guard<std::mutex> locker(_authMutex);
        remote = _sessionRemotes.value(key);
        _sessionTokens.remove(key);
        _sessionRemotes.remove(key);
        _sessionNames.remove(key);
        _sessionCertificates.remove(key);
    }
    if (!remote.isEmpty())
        DLOG << "Cleared session authentication for:" << remote.toStdString();
}

void SessionWorker::onPeerCertificate(const std::string &sessionId, const std::string &remote,
                                     const std::string &fingerprint)
{
    if (fingerprint.empty())
        return;
    const QString key = QString::fromStdString(sessionId);
    std::lock_guard<std::mutex> locker(_authMutex);
    _sessionCertificates.insert(key, QString::fromStdString(fingerprint));
    DLOG << "Recorded TLS peer certificate for session:" << key.toStdString()
         << " remote:" << remote;
}

bool SessionWorker::sessionHasTrustedCertificate(const std::string &sessionId) const
{
    QString fingerprint;
    {
        std::lock_guard<std::mutex> locker(_authMutex);
        fingerprint = _sessionCertificates.value(QString::fromStdString(sessionId));
    }
    if (fingerprint.isEmpty())
        return false;
    return SslCertConf::ins()->isTrustedFingerprintForRole(
            fingerprint.toStdString(), SslCertConf::TrustRole::Client);
}

void SessionWorker::setClientSessionAuthenticated(bool authenticated)
{
    if (!_client)
        return;
    const std::string sid = _client->sessionId();
    if (sid.empty())
        return;
    const QString key = QString::fromStdString(sid);
    QString peerFingerprint;
    {
        std::lock_guard<std::mutex> locker(_authMutex);
        if (authenticated) {
            // Bind authentication to the concrete client session id so a fresh
            // connection cannot inherit a previous connection's login state.
            _sessionTokens.insert(key, QStringLiteral("client-validated"));
            _sessionRemotes.insert(key, QString());
            _sessionNames.insert(key, QStringLiteral("client"));
            if (_pinPairingEnabled.load(std::memory_order_acquire))
                peerFingerprint = _sessionCertificates.value(key);
        } else {
            _sessionTokens.remove(key);
            _sessionRemotes.remove(key);
            _sessionNames.remove(key);
        }
    }
    if (!peerFingerprint.isEmpty()) {
        // File-transfer workers use strict TLS in both roles, so pin the
        // paired peer for both Server and Client roles.
        SslCertConf::ins()->writeTrustPrint(true, peerFingerprint.toStdString());
        SslCertConf::ins()->writeTrustPrint(false, peerFingerprint.toStdString());
        DLOG << "Pinned peer certificate for both roles after PIN pairing";
    }
}

void SessionWorker::handleIncomingMessage(const std::string &sessionId, const std::string &remote,
                                          const proto::OriginMessage &request, proto::OriginMessage *response)
{
    DLOG << "onReceivedMessage id=" << request.id << " mask=" << request.mask;
    response->id = request.id;
    const int type = request.mask;

    // Enforce the frame size before any parsing or copy. An oversized frame is
    // a protocol violation, so close only the offending session.
    if (static_cast<int64_t>(request.json_msg.size()) > SESSION_MAX_JSON_FRAME_SIZE) {
        WLOG << "Rejected oversized RPC frame, mask:" << type
             << "size:" << request.json_msg.size() << "session:" << sessionId;
        response->mask = DO_FAILED;
        response->json_msg.clear();
        closeServerSession(sessionId);
        return;
    }

    // Authentication must be checked before JSON parsing for every message
    // other than the login request.
    if (type != REQ_LOGIN && !isSessionAuthenticated(sessionId)) {
        WLOG << "Rejected unauthenticated RPC mask:" << type
             << "session:" << sessionId << "remote:" << remote;
        response->mask = DO_FAILED;
        response->json_msg.clear();
        return;
    }

    response->mask = DO_SUCCESS;

    if (request.json_msg.empty()) {
        DLOG << "empty json message";
        return;
    }

    picojson::value v;
    std::string err = picojson::parse(v, request.json_msg);
    if (!err.empty()) {
        DLOG << "Failed to parse JSON data: " << err;
        if (type != REQ_LOGIN) {
            response->mask = DO_FAILED;
            response->json_msg.clear();
        }
        return;
    }

    try {
    if (type == REQ_LOGIN) {
        LoginMessage req, res;
        req.from_json(v);
        QString nice = QString::fromStdString(req.name);
        const QByteArray pinByte = QByteArray::fromStdString(req.auth);
        const QString dePin = QString::fromUtf8(QByteArray::fromBase64(pinByte));
        bool accepted = false;
        if (req.method == "cert") {
            // Trusted-certificate login: the session's TLS peer certificate was
            // already validated by the handshake and must be trusted for the
            // client role. No PIN is involved.
            accepted = req.auth.empty() && sessionHasTrustedCertificate(sessionId);
            if (!accepted)
                WLOG << "Rejected certificate login for untrusted session:" << sessionId;
        } else if (req.method == "pin-bound") {
            QString serverProof;
            accepted = verifyPinBoundLogin(QString::fromStdString(remote), sessionId,
                                           req, &serverProof);
            if (accepted)
                res.proof = serverProof.toStdString();
        } else if (req.method.empty() || req.method == "pin") {
            if (_pinPairingEnabled.load(std::memory_order_acquire)) {
                WLOG << "Rejected legacy PIN login in PIN pairing mode:" << sessionId;
            } else {
                accepted = !pinByte.isEmpty() && !dePin.isEmpty()
                        && verifyPinForLogin(QString::fromStdString(remote), sessionId, dePin);
            }
        } else {
            WLOG << "Rejected unknown login method:" << req.method;
        }
        if (accepted) {
            DLOG << "Login authenticated";
            const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
            setSessionAuthenticated(sessionId, QString::fromStdString(remote), token, nice);
            res.auth = token.toStdString();
            if (_pinPairingEnabled.load(std::memory_order_acquire)
                && (req.method.empty() || req.method == "pin" || req.method == "pin-bound")) {
                QString peerFingerprint;
                {
                    std::lock_guard<std::mutex> locker(_authMutex);
                    peerFingerprint = _sessionCertificates.value(QString::fromStdString(sessionId));
                }
                if (!peerFingerprint.isEmpty()) {
                    // File-transfer workers use strict TLS in both roles, so
                    // pin the paired peer for both Client and Server roles.
                    SslCertConf::ins()->writeTrustPrint(false, peerFingerprint.toStdString());
                    SslCertConf::ins()->writeTrustPrint(true, peerFingerprint.toStdString());
                    DLOG << "Pinned peer certificate for both roles after PIN pairing";
                }
            }
            updateLogin(nice, true);
            emit onConnectChanged(LOGIN_SUCCESS, nice);
        } else {
            DLOG << "Login rejected";
            clearSessionAuth(sessionId);
            res.auth = "";
            emit onConnectChanged(LOGIN_DENIED, nice);
            emit onRejectConnection();
            closeServerSession(sessionId);
        }
        res.name = deepin_cross::CommonUitls::getFirstIp();
        response->json_msg = res.as_json().serialize();
        return;
    }

    if (_extMsghandler) {
        DLOG << "External message handler exists, trying to handle message";
        SessionPeerIdentity peer;
        peer.sessionId = sessionId;
        peer.remote = remote;
        {
            std::lock_guard<std::mutex> locker(_authMutex);
            peer.certificateFingerprint =
                    _sessionCertificates.value(QString::fromStdString(sessionId)).toStdString();
        }
        std::string res_json;
        bool handled = _extMsghandler(request.mask, v, peer, &res_json);
        if (handled) {
            DLOG << "Message handled by external handler";
            response->json_msg = res_json;
            return;
        }
    }

    switch (type) {
    case REQ_FREE_SPACE: {
        DLOG << "Handling REQ_FREE_SPACE";
        FreeSpaceMessage req, res;
        req.from_json(v);
        int remainSpace = 0;
        res.free = remainSpace;
        response->json_msg = res.as_json().serialize();
    } break;
    case REQ_TRANS_DATAS: {
        DLOG << "Handling REQ_TRANS_DATAS";
        TransDataMessage req, res;
        req.from_json(v);

        QString endpoint = QString::fromStdString(req.endpoint);
        QStringList nameList;
        for (auto name : req.names)
            nameList.append(QString::fromStdString(name));

        res.id = req.id;
        res.names = req.names;
        res.flag = true;
        res.size = 0;
        response->json_msg = res.as_json().serialize();

        emit onTransData(endpoint, nameList, req.tunnel, QString::fromStdString(req.service));
        uint64_t total = req.size;
        if (total > 0) {
            DLOG << "Total transfer size is known:" << total;
            QString oneName = nameList.join(";");
            emit onTransCount(oneName, total);
        }
        return;
    } break;
    case REQ_TRANS_CANCLE: {
        TransCancelMessage req, res;
        req.from_json(v);
        DLOG << "recv cancel id: " << req.id << " " << req.reason;
        res.id = req.id;
        res.name = req.name;
        res.reason = "";
        response->json_msg = res.as_json().serialize();
        emit onCancelJob(QString::fromStdString(req.id), QString::fromStdString(req.reason));
        return;
    } break;
    case CAST_INFO:
        DLOG << "Handling CAST_INFO";
        break;
    case INFO_TRANS_COUNT: {
        DLOG << "Handling INFO_TRANS_COUNT";
        TransDataMessage req, res;
        req.from_json(v);
        QStringList nameList;
        for (auto name : req.names)
            nameList.append(QString::fromStdString(name));
        QString oneName = nameList.join(";");
        uint64_t total = req.size;
        res.id = req.id;
        res.names = req.names;
        res.flag = req.flag;
        res.size = total;
        response->json_msg = res.as_json().serialize();
        emit onTransCount(oneName, total);
        return;
    } break;
    default:
        DLOG << "unkown type: " << type;
        break;
    }
    } catch (const std::exception &ex) {
        WLOG << "Rejected malformed RPC payload: " << ex.what()
             << " mask:" << request.mask;
        response->mask = DO_FAILED;
        response->json_msg.clear();
    }
}

bool SessionWorker::onStateChanged(int state, std::string &msg)
{
//    RPC_PINGOUT = -3,
//    RPC_ERROR = -2,
//    RPC_DISCONNECTED = -1,
//    RPC_DISCONNECTING = 0,
//    RPC_CONNECTING = 1,
//    RPC_CONNECTED = 2,
    bool result = false;
    QString addr = QString::fromStdString(msg);

    switch (state) {
    case RPC_CONNECTED: {
        _connectedAddress = addr;
        DLOG << "connected remote: " << msg;
        _tryConnect = true;
        result = true;
    }
    break;
    case RPC_DISCONNECTED: {
        if (addr.isEmpty()) {
            DLOG << "disconnect with NULL, retry? " << _tryConnect;
            return _tryConnect;
        } else {
            DLOG << "disconnected remote: " << msg;
            emit onRemoteDisconnected(addr);
        }
    }
    break;
    case RPC_ERROR: {
        // code = 110: timeout, unabled ping
        WLOG << "error remote code: " << msg;
        // The peer's error text is not guaranteed to be numeric (a raw OS or
        // SSL message reaches here on some platforms), so never let stoi's
        // invalid_argument escape: an uncaught exception in this io_context
        // thread terminates the whole application.
        int code = 0;
        try {
            code = std::stoi(msg);
        } catch (const std::exception &) {
            ELOG << "invalid error code: " << msg;
            emit onConnectChanged(state, addr);
            return false;
        }
        if (asio::error::host_unreachable == code
            || asio::error::timed_out == code) {
            ELOG << "ping failed or timeout: " << msg;
            emit onConnectChanged(code, addr);
            return false;
        }
    }
    break;
    case RPC_PINGOUT: {
        // receive pong timeout
        DLOG << "timeout remote: " << msg;
        emit onRemoteDisconnected(addr);
    }
    break;
    default:
        DLOG << "other handling CONNECTING or DISCONNECTING: " << msg;
        break;
    }

    emit onConnectChanged(state, addr);

    return result;
}

void SessionWorker::setExtMessageHandler(ExtenMessageHandler cb)
{
    DLOG << "Setting external message handler";
    _extMsghandler = std::move(cb);
}

void SessionWorker::setPinPairingEnabled(bool enabled)
{
    DLOG << "Setting PIN pairing TLS mode:" << enabled;
    _pinPairingEnabled.store(enabled, std::memory_order_release);
}

bool SessionWorker::isPinPairingEnabled() const
{
    return _pinPairingEnabled.load(std::memory_order_acquire);
}

bool SessionWorker::preparePinBoundLogin(const QString &password, LoginMessage &req)
{
    if (!_pinPairingEnabled.load(std::memory_order_acquire) || !_client || password.isEmpty())
        return false;
    const QString key = QString::fromStdString(_client->sessionId());
    QString serverFingerprint;
    {
        std::lock_guard<std::mutex> locker(_authMutex);
        serverFingerprint = _sessionCertificates.value(key);
    }
    const QString clientFingerprint = QString::fromStdString(SslCertConf::ins()->getFingerPrint());
    if (serverFingerprint.isEmpty() || clientFingerprint.isEmpty())
        return false;
    const QString nonce = QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex());
    const QString proof = computePinProof(password, "client", clientFingerprint,
                                          serverFingerprint, nonce);
    req.method = "pin-bound";
    req.auth = proof.toStdString();
    req.nonce = nonce.toStdString();
    req.proof.clear();
    {
        std::lock_guard<std::mutex> locker(_pinLoginMutex);
        _pinLoginContext.pin = password;
        _pinLoginContext.clientFingerprint = clientFingerprint;
        _pinLoginContext.serverFingerprint = serverFingerprint;
        _pinLoginContext.nonce = nonce;
        _pinLoginContext.active = true;
    }
    return true;
}

void SessionWorker::stop()
{
    DLOG << "Stopping session worker";
    {
        std::lock_guard<std::mutex> locker(_pinLoginMutex);
        _pinLoginContext = PinLoginContext {};
    }
    if (_server) {
        DLOG << "Stopping server";
        // Stop the server
        _server->Stop();
    }

    if (_client) {
        DLOG << "Stopping client";
        _client->DisconnectAndStop();
    }
}

bool SessionWorker::startListen(int port)
{
    DLOG << "Starting listener on port:" << port;
    if (!listen(port)) {
        ELOG << "Fail to start local listen:" << port;
        return false;
    }

    return true;
}

bool SessionWorker::netTouch(QString &address, int port)
{
    DLOG << "netTouch to address: " << address.toStdString() << " port: " << port << " realIP: " << _realIP.toStdString();

    bool hasConnected = false;
    if (_client && _client->hasConnected(address.toStdString())) {
        hasConnected = _client->IsConnected();
        DLOG << "Client already has connection to " << address.toStdString() << ": " << hasConnected;
    }

    if (hasConnected) {
        DLOG << "Connection already exists, returning true";
        return true;
    }

    DLOG << "No existing connection, trying to connect";
    return connect(address, port);
}

void SessionWorker::disconnectRemote()
{
    DLOG << "Disconnecting remote";
    if (_client) {
        DLOG << "Async disconnecting client";
        _client->DisconnectAsync();
    }
    if (_server) {
        DLOG << "Disconnecting all clients from server";
        _server->DisconnectAll();
    }
}

QString SessionWorker::sendRequest(const QString &target, const proto::OriginMessage &request)
{
    QString jsonContent = "";

    DLOG << "sendRequest to target: " << target.toStdString() << " realIP: " << _realIP.toStdString();

    if (_client && _client->hasConnected(target.toStdString())) {
        DLOG << "Sending sync request via client";
        auto res = _client->syncRequest(target.toStdString(), request);
        jsonContent = QString::fromStdString(res.json_msg);
        return jsonContent;
    }

    if (_server && _server->hasConnected(target.toStdString())) {
        DLOG << "Sending sync request via server";
        auto res = _server->syncRequest(target.toStdString(), request);
        jsonContent = QString::fromStdString(res.json_msg);
        return jsonContent;
    }

    WLOG << "Not found connected session for: " << target.toStdString();
    return jsonContent;
}

bool SessionWorker::sendAsyncRequest(const QString &target, const proto::OriginMessage &request)
{
    if (target.isEmpty()) {
        ELOG << "empty target ip!!!";
        return false;
    }

    DLOG << "sendAsyncRequest to target: " << target.toStdString() << " realIP: " << _realIP.toStdString();

    // Sleep for release something
    BaseKit::Thread::YieldCurrent();
    BaseKit::Thread::Sleep(1);

    std::string ip = target.toStdString();
    if (doAsyncRequest(_client.get(), ip, request)) {
        DLOG << "sendAsyncRequest to server: " << ip;
        return true;
    }

    if (doAsyncRequest(_server.get(), ip, request)) {
        DLOG << "sendAsyncRequest to client: " << ip;
        return true;
    }

    WLOG << "Failed to send async request to target:" << target.toStdString()
         << "mask:" << request.mask;
    return false;
}

void SessionWorker::sendTunnelMessage(const QString &target, int mask, const QByteArray &payload)
{
    if (target.isEmpty()) {
        WLOG << "sendTunnelMessage: empty target";
        return;
    }

    std::string ip = target.toStdString();
    std::string data;
    if (!payload.isEmpty())
        data.assign(payload.constData(), static_cast<size_t>(payload.size()));

    // Prefer the session that actually belongs to the target peer. The client
    // side may be connected to a different device (e.g. a transfer session),
    // and blindly using it would leak tunnel frames to the wrong peer.
    if (_client && _client->hasConnected(ip)) {
        _client->sendMessage(ip, mask, data);
        return;
    }

    if (_server && _server->hasConnected(ip)) {
        _server->sendMessage(ip, mask, data);
        return;
    }

    // NAT fallback: the advertised IP may differ from the socket endpoint.
    if (_client && _client->IsConnected()) {
        WLOG << "sendTunnelMessage: using connected client fallback for:" << ip;
        _client->sendMessage(ip, mask, data);
        return;
    }

    WLOG << "sendTunnelMessage: no connected session for:" << ip;
}

void SessionWorker::updatePincode(QString code)
{
    if (code.trimmed().isEmpty()) {
        WLOG << "Ignoring empty pincode update";
        return;
    }
    DLOG << "Updating pincode";
    const qint64 now = nowMs();
    std::lock_guard<std::mutex> locker(_authMutex);
    _savedPin = code;
    _pinExpiresAtMs = now + kPinTtlMs;
    _pinAttempts.clear();
    // Changing the pairing secret invalidates existing authenticated sessions.
    _sessionTokens.clear();
    _sessionRemotes.clear();
    _sessionNames.clear();
}

void SessionWorker::updateLogin(QString ip, bool logined)
{
    DLOG << "Updating login status for ip:" << ip.toStdString() << "logined:" << logined;
    {
        std::lock_guard<std::mutex> locker(_authMutex);
        _login_hosts.insert(ip, logined);
    }
    if (_client) {
        DLOG << "Starting client heartbeat";
        _client->startHeartbeat();
    }
}

bool SessionWorker::isClientLogin(QString &ip)
{
    DLOG << "Checking if client is logged in:" << ip.toStdString();
    if (!_client)
        return false;
    const bool hasConnected = _client->hasConnected(ip.toStdString())
            && _client->IsConnected() && _client->IsHandshaked();
    const bool authenticated = isSessionAuthenticated(_client->sessionId());
    DLOG << "Client connection status:" << hasConnected
         << "session:" << _client->sessionId();
    return authenticated && hasConnected;
}

bool SessionWorker::isServerLogined(const QString &ip)
{
    const bool connected = _server && _server->hasConnected(ip.toStdString());
    bool authenticated = false;
    {
        std::lock_guard<std::mutex> locker(_authMutex);
        for (auto it = _sessionRemotes.cbegin(); it != _sessionRemotes.cend(); ++it) {
            if (it.value() == ip && !_sessionTokens.value(it.key()).isEmpty()) {
                authenticated = true;
                break;
            }
        }
    }
    DLOG << "Checking server session for:" << ip.toStdString()
         << "connected:" << connected << "authenticated:" << authenticated;
    return connected && authenticated;
}

void SessionWorker::setRealIP(const QString &realIP)
{
    DLOG << "SessionWorker: Setting real IP to " << realIP.toStdString();
    
    _realIP = realIP;
    
    if (_client) {
        _client->setRealIP(realIP.toStdString());
        DLOG << "Real IP set for existing client: " << realIP.toStdString();
    } else {
        DLOG << "Real IP stored, will be set when client is created";
    }
}

QString SessionWorker::getRealIP() const
{
    DLOG << "Getting real IP:" << _realIP.toStdString();
    return _realIP;
}

bool SessionWorker::listen(int port)
{
    DLOG << "Attempting to listen on port:" << port;
    // Create a new proto protocol server
    if (!_server) {
        DLOG << "Creating new server instance";
        auto context = _pinPairingEnabled.load(std::memory_order_acquire)
                ? SecureConfig::pairingServerContext()
                : SecureConfig::serverContext();

        _server = std::make_shared<ProtoServer>(_asioService, context, port);
        _server->SetupReuseAddress(true);
        _server->SetupReusePort(true);

        auto self(this->shared_from_this());
        _server->setCallbacks(self);
    }

    // Start the server
    DLOG << "Starting server";
    return _server->Start();
}

bool SessionWorker::connect(QString &address, int port)
{
    DLOG << "Attempting to connect to address:" << address.toStdString() << "port:" << port;
    auto context = _pinPairingEnabled.load(std::memory_order_acquire)
            ? SecureConfig::pairingClientContext()
            : SecureConfig::clientContext();

    if (!_client) {
        DLOG << "Creating new client instance";
        _client = std::make_shared<ProtoClient>(_asioService, context, address.toStdString(), port);

        // Set real IP for NAT/Router scenarios
        std::string realIP = _realIP.isEmpty() ? deepin_cross::CommonUitls::getIpForTarget(address) : _realIP.toStdString();
        if (!realIP.empty()) {
            _client->setRealIP(realIP);
            DLOG << "Set real IP for client: " << realIP << (_realIP.isEmpty() ? " (auto-detected)" : " (manually set)");
        }

        auto self(this->shared_from_this());
        _client->setCallbacks(self);
    } else {
        if (_connectedAddress.compare(address) == 0) {
            LOG << "This target has been conntectd: " << address.toStdString();
            return _client->IsConnected() ? true : _client->ConnectAsync();
        } else {
            DLOG << "Connecting to a different target, creating new connection";
            // different target, create new connection.
            _client->DisconnectAndStop();
            _client = std::make_shared<ProtoClient>(_asioService, context, address.toStdString(), port);

            // Set real IP for NAT/Router scenarios
            std::string realIP = _realIP.isEmpty() ? deepin_cross::CommonUitls::getIpForTarget(address) : _realIP.toStdString();
            if (!realIP.empty()) {
                _client->setRealIP(realIP);
                DLOG << "Set real IP for new client: " << realIP << (_realIP.isEmpty() ? " (auto-detected)" : " (manually set)");
            }

            auto self(this->shared_from_this());
            _client->setCallbacks(self);
        }
    }

    int wait_cout = 0;
    _tryConnect = false;
    DLOG << "Connecting async";
    _client->ConnectAsync();
    // wait until has reply, total 1s timeout
    while (!_client->connectReplyed()) {
        if (wait_cout > 2000) {
            DLOG << "Connection attempt timed out";
            break;
        }
        BaseKit::Thread::Sleep(1);
        BaseKit::Thread::YieldCurrent();
        wait_cout++;
    };

    DLOG << "Connection status:" << _client->IsConnected()
         << " handshaked:" << _client->IsHandshaked();
    // A TCP connection without a finished TLS handshake cannot carry any RPC;
    // reporting success there made the caller send a login request into a
    // stream that silently dropped it.
    return _client->IsConnected() && _client->IsHandshaked();
}

template<typename T>
bool SessionWorker::doAsyncRequest(T *endpoint, const std::string& target, const proto::OriginMessage &request)
{
    if (endpoint && endpoint->hasConnected(target)) {
        DLOG << "doAsyncRequest to " << target;
        return endpoint->asyncRequestWithHandler(target, request, [this](int32_t type, const std::string &response) {
            DLOG << "doAsyncRequest callback: " << type;
            const std::string verifiedResponse =
                    (type == REQ_LOGIN) ? verifyPinBoundLoginResponse(response) : response;
            QString res = QString::fromStdString(verifiedResponse);
            emit onRpcResult(type, res);
        });
    }
    return false;
}


void SessionWorker::handleRemoteDisconnected(const QString &remote)
{
    DLOG << "Handling remote disconnection for:" << remote.toStdString();
    if (_connectedAddress == remote) {
        DLOG << "Clearing connected address";
        _connectedAddress = "";
    }
    {
        std::lock_guard<std::mutex> locker(_authMutex);
        auto it = _login_hosts.find(remote);
        if (it != _login_hosts.end()) {
            DLOG << "Removing host from login list";
            _login_hosts.erase(it);
        }
        for (auto itTok = _sessionTokens.begin(); itTok != _sessionTokens.end();) {
            if (_sessionRemotes.value(itTok.key()) == remote) {
                _sessionRemotes.remove(itTok.key());
                _sessionNames.remove(itTok.key());
                itTok = _sessionTokens.erase(itTok);
            } else {
                ++itTok;
            }
        }
    }
}

void SessionWorker::handleRejectConnection()
{
    // Login failures close only the offending session (see closeServerSession);
    // never multicast a disconnect request to every connected peer.
    DLOG << "Not broadcasting reject disconnect to all sessions";
}
