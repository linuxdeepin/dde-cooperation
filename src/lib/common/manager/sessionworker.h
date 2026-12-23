// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef SESSIONWORKER_H
#define SESSIONWORKER_H

#include "session/asioservice.h"
#include "session/protoserver.h"
#include "session/protoclient.h"
#include "session/tunnelproto.h"

#include "sessionproto.h"

#include <QObject>
#include <QMap>
#include <QByteArray>

#include <atomic>
#include <mutex>

class SessionWorker : public QObject, public SessionCallInterface
{
    Q_OBJECT
public:
    // Pairing PIN hardening policy: lock out after a bounded number of failed
    // attempts, escalate the lockout window, and expire stale PINs.
    static constexpr int kMaxPinAttempts = 5;
    static constexpr qint64 kPinLockoutMs = 30 * 1000;
    static constexpr qint64 kPinMaxLockoutMs = 5 * 60 * 1000;
    static constexpr qint64 kPinTtlMs = 5 * 60 * 1000;

    explicit SessionWorker(QObject *parent = nullptr);
    ~SessionWorker();

    void onReceivedMessage(const proto::OriginMessage &request, proto::OriginMessage *response) override;
    void onReceivedMessage(const std::string &sessionId, const std::string &remote,
                           const proto::OriginMessage &request, proto::OriginMessage *response) override;

    bool onStateChanged(int state, std::string &msg) override;

    bool onTunnelMessage(const std::string &remote, const proto::OriginMessage &msg) override;
    bool onTunnelMessage(const std::string &sessionId, const std::string &remote,
                         const proto::OriginMessage &msg) override;
    void onSessionClosed(const std::string &sessionId) override;
    void onPeerCertificate(const std::string &sessionId, const std::string &remote,
                           const std::string &fingerprint) override;

    void setExtMessageHandler(ExtenMessageHandler cb);

    // Data-transfer pairing mode: allow an untrusted (but valid) TLS peer
    // certificate for the session handshake; the certificate is pinned once
    // the pairing PIN login succeeds. Default is strict certificate trust.
    void setPinPairingEnabled(bool enabled);
    bool isPinPairingEnabled() const;

    // Build a channel-bound PIN login request (method="pin-bound") when PIN
    // pairing is active and the TLS peer certificate fingerprint is known.
    // Returns false to keep the legacy PIN request.
    bool preparePinBoundLogin(const QString &password, LoginMessage &req);

    void stop();
    bool startListen(int port);

    bool netTouch(QString &address, int port);
    void disconnectRemote();

    QString sendRequest(const QString &target, const proto::OriginMessage &request);
    bool sendAsyncRequest(const QString &target, const proto::OriginMessage &request);
    void sendTunnelMessage(const QString &target, int mask, const QByteArray &payload);

    void updatePincode(QString code);
    void updateLogin(QString ip, bool logined);
    void setClientSessionAuthenticated(bool authenticated);
    bool isClientLogin(QString &ip);
    // An authenticated peer may be connected through our server side (the
    // peer dialed us). That session is usable for outgoing RPCs as well.
    bool isServerLogined(const QString &ip);

    void setRealIP(const QString &realIP);
    QString getRealIP() const;

signals:
    void onTransData(const QString endpoint, const QStringList nameVector,
                     bool tunnel, const QString service);
    void onTransCount(const QString names, quint64 size);
    void onCancelJob(const QString jobid, const QString reason);
    void onConnectChanged(int result, QString reason);

    // local signals which emit from RPC
    void onRemoteDisconnected(const QString &remote);

    void onRejectConnection();

    // rpc async call result
    void onRpcResult(int32_t type, const QString &response);

    // I/O exception
    void onNetException(const QString &remote);

    // raw tunnel frame received from the session
    void tunnelMessageReceived(int mask, const QByteArray &payload, const QString &remote);
public slots:
    void handleRemoteDisconnected(const QString &remote);

    void handleRejectConnection();

private:
    void handleIncomingMessage(const std::string &sessionId, const std::string &remote,
                               const proto::OriginMessage &request, proto::OriginMessage *response);
    bool isSessionAuthenticated(const std::string &sessionId) const;
    void setSessionAuthenticated(const std::string &sessionId, const QString &remote,
                                 const QString &token, const QString &name);
    void clearSessionAuth(const std::string &sessionId);
    bool pinMatches(const QString &candidate) const;
    bool pinMatchesLocked(const QString &candidate) const;
    bool verifyPinForLogin(const QString &remote, const std::string &sessionId,
                           const QString &candidate);
    bool verifyPinBoundLogin(const QString &remote, const std::string &sessionId,
                             const LoginMessage &req, QString *serverProof);
    std::string verifyPinBoundLoginResponse(const std::string &response);
    bool sessionHasTrustedCertificate(const std::string &sessionId) const;
    qint64 nowMs() const;
    QString pinAttemptKey(const QString &remote, const std::string &sessionId) const;
    void closeServerSession(const std::string &sessionId);

    bool listen(int port);
    bool connect(QString &address, int port);

    template<typename T>
    bool doAsyncRequest(T *endpoint, const std::string &target, const proto::OriginMessage &request);

    std::shared_ptr<AsioService> _asioService;
    // rpc service and client
    std::shared_ptr<ProtoServer> _server { nullptr };
    std::shared_ptr<ProtoClient> _client { nullptr };

    ExtenMessageHandler _extMsghandler { nullptr };
    std::atomic<bool> _pinPairingEnabled { false };

    QString _savedPin = "";
    QString _accessToken = "";
    QString _connectedAddress = "";
    QString _realIP = "";

    // mark the connection need to retry after disconneted.
    bool _tryConnect { false };

    // <ip, login>: legacy status/UI bookkeeping, never used as authorization.
    QMap<QString, bool> _login_hosts;

    // Per-connection authentication state (session id -> token).
    struct PinAttemptState {
        int failures { 0 };
        qint64 lockoutUntilMs { 0 };
    };
    mutable std::mutex _authMutex;
    QMap<QString, QString> _sessionTokens;
    QMap<QString, QString> _sessionRemotes;
    QMap<QString, QString> _sessionNames;
    // TLS peer certificate fingerprints observed for each server-side session.
    QMap<QString, QString> _sessionCertificates;

    struct PinLoginContext {
        QString pin;
        QString clientFingerprint;
        QString serverFingerprint;
        QString nonce;
        bool active { false };
    };
    std::mutex _pinLoginMutex;
    PinLoginContext _pinLoginContext;
    QMap<QString, PinAttemptState> _pinAttempts;
    qint64 _pinExpiresAtMs { 0 };
    // Test-only clock override; negative means use the real monotonic clock.
    mutable std::atomic<qint64> _clockOverrideMs { -1 };
};

#endif // SESSIONWORKER_H
