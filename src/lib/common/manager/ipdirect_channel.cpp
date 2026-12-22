// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipdirect_channel.h"
#include "sslcertconf.h"

#include <QString>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace IpDirect {

namespace {

qint64 steadyNowMs()
{
    return static_cast<qint64>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

std::shared_ptr<NetUtil::Asio::SSLContext> requireServerContext()
{
    auto context = createTlsContext(true);
    if (!context)
        throw std::runtime_error("failed to create IP direct TLS server context");
    return context;
}

}   // namespace

// ---------------------------------------------------------------------------
// Server session
// ---------------------------------------------------------------------------

class IpDirectSession : public NetUtil::Asio::SSLSession
{
public:
    IpDirectSession(const std::shared_ptr<NetUtil::Asio::SSLServer> &server,
                    std::weak_ptr<IpDirectServer> owner,
                    IpDirectServer::Options options)
        : NetUtil::Asio::SSLSession(server),
          _owner(std::move(owner)),
          _options(std::move(options))
    {
    }

    bool sendFrame(const QByteArray &frame, bool closeAfterSend)
    {
        if (frame.isEmpty()) {
            if (closeAfterSend) {
                _closeAfterSend.store(false);
                Disconnect();
            }
            return false;
        }
        if (!IsHandshaked()) {
            if (closeAfterSend) {
                _closeAfterSend.store(false);
                Disconnect();
            }
            return false;
        }
        if (closeAfterSend)
            _closeAfterSend.store(true);
        if (!SendAsync(frame.constData(), frame.size())) {
            _closeAfterSend.store(false);
            if (closeAfterSend)
                Disconnect();
            return false;
        }
        return true;
    }

protected:
    void onConnected() override
    {
        if (_options.handshakeTimeoutMs <= 0)
            return;
        _handshakeTimer = std::make_shared<NetUtil::Asio::Timer>(server()->service());
        std::weak_ptr<NetUtil::Asio::SSLSession> weakSession = shared_from_this();
        _handshakeTimer->Setup([weakSession](bool canceled) {
            if (canceled)
                return;
            if (auto session = weakSession.lock()) {
                if (session->IsConnected() && !session->IsHandshaked())
                    session->Disconnect();
            }
        });
        _handshakeTimer->Setup(BaseKit::Timespan::milliseconds(_options.handshakeTimeoutMs));
        _handshakeTimer->WaitAsync();
    }

    void onHandshaked() override
    {
        cancelTimer(_handshakeTimer);
        _remoteIp = currentRemoteIp();
        if (currentPeerFingerprint().isEmpty()) {
            Disconnect();
            return;
        }
        if (_options.requestReadTimeoutMs > 0) {
            _readTimer = std::make_shared<NetUtil::Asio::Timer>(server()->service());
            std::weak_ptr<NetUtil::Asio::SSLSession> weakSession = shared_from_this();
            _readTimer->Setup([weakSession](bool canceled) {
                if (canceled)
                    return;
                if (auto session = weakSession.lock())
                    session->Disconnect();
            });
            _readTimer->Setup(BaseKit::Timespan::milliseconds(_options.requestReadTimeoutMs));
            _readTimer->WaitAsync();
        }
    }

    void onDisconnected() override
    {
        cancelTimer(_handshakeTimer);
        cancelTimer(_readTimer);
        if (auto owner = _owner.lock())
            owner->handleSessionClosed(id().string());
    }

    void onReceived(const void *buffer, size_t size) override
    {
        if (!buffer || size == 0)
            return;
        _receiveBuffer.append(static_cast<const char *>(buffer), static_cast<int>(size));
        if (_receiveBuffer.size() > kMaxFrameSize * 2) {
            sendLocalReject(QByteArray(), RejectReason::Malformed);
            return;
        }

        while (!_closing.load() && _receiveBuffer.size() >= kHeaderSize) {
            RequestCodec::Header header;
            QString error;
            if (!RequestCodec::decodeHeader(_receiveBuffer, &header, &error)) {
                sendLocalReject(QByteArray(), RejectReason::Malformed);
                return;
            }
            const int total = kHeaderSize + header.payloadLength;
            if (total > kMaxFrameSize) {
                sendLocalReject(QByteArray(), RejectReason::Malformed);
                return;
            }
            if (_receiveBuffer.size() < total)
                return;
            const QByteArray frame = _receiveBuffer.left(total);
            _receiveBuffer.remove(0, total);

            Message message;
            if (!RequestCodec::decode(frame, &message, &error)) {
                sendLocalReject(QByteArray(), RejectReason::Malformed);
                return;
            }
            handleDecodedMessage(message);
            if (_closing.load())
                return;
        }
    }

    void onEmpty() override
    {
        if (_closeAfterSend.exchange(false))
            Disconnect();
    }

private:
    void cancelTimer(std::shared_ptr<NetUtil::Asio::Timer> &timer)
    {
        if (timer) {
            timer->Cancel();
            timer.reset();
        }
    }

    QString currentRemoteIp()
    {
        try {
            return QString::fromStdString(socket().remote_endpoint().address().to_string());
        } catch (...) {
            return QStringLiteral("unknown");
        }
    }

    QByteArray currentPeerFingerprint()
    {
        if (_peerFingerprint.isEmpty())
            _peerFingerprint = peerCertificateFingerprint(stream().native_handle());
        return _peerFingerprint;
    }

    void sendLocalReject(const QByteArray &requestId, RejectReason reason)
    {
        _closing.store(true);
        Message reply;
        reply.type = MessageType::Reject;
        if (requestId.size() == kRequestIdSize)
            reply.requestId = requestId;
        reply.reason = reason;
        QByteArray frame;
        QString error;
        if (!RequestCodec::encode(reply, &frame, &error) || !sendFrame(frame, true))
            Disconnect();
    }

    void handleDecodedMessage(const Message &message)
    {
        auto owner = _owner.lock();
        if (!owner) {
            Disconnect();
            return;
        }

        if (!_requestSeen.load()) {
            cancelTimer(_readTimer);
            if (message.type != MessageType::Request) {
                sendLocalReject(message.requestId, RejectReason::InvalidState);
                return;
            }
            _requestSeen.store(true);
            _requestId = message.requestId;
            auto self = std::static_pointer_cast<IpDirectSession>(shared_from_this());
            std::weak_ptr<IpDirectSession> weakSelf = self;
            auto send = [weakSelf](const QByteArray &frame, bool closeAfterSend) {
                auto session = weakSelf.lock();
                if (!session)
                    return false;
                return session->sendFrame(frame, closeAfterSend);
            };
            owner->handleRequest(id().string(),
                                 _remoteIp.isEmpty() ? currentRemoteIp() : _remoteIp,
                                 currentPeerFingerprint(), message, send);
            return;
        }

        if (message.type == MessageType::Cancel && message.requestId == _requestId) {
            owner->handleCancel(id().string(), message.requestId);
            return;
        }
        sendLocalReject(message.requestId, RejectReason::InvalidState);
    }

private:
    std::weak_ptr<IpDirectServer> _owner;
    IpDirectServer::Options _options;
    QString _remoteIp;
    QByteArray _peerFingerprint;
    QByteArray _receiveBuffer;
    QByteArray _requestId;
    std::shared_ptr<NetUtil::Asio::Timer> _handshakeTimer;
    std::shared_ptr<NetUtil::Asio::Timer> _readTimer;
    std::atomic<bool> _requestSeen { false };
    std::atomic<bool> _closing { false };
    std::atomic<bool> _closeAfterSend { false };
};

// ---------------------------------------------------------------------------
// Server
// ---------------------------------------------------------------------------

std::shared_ptr<IpDirectServer> IpDirectServer::create(
        const std::shared_ptr<NetUtil::Asio::Service> &service,
        const Options &options)
{
    if (!service)
        return nullptr;
    try {
        return std::make_shared<IpDirectServer>(service, options);
    } catch (const std::exception &e) {
        std::cerr << "IpDirectServer creation failed: " << e.what() << std::endl;
        return nullptr;
    }
}

IpDirectServer::IpDirectServer(const std::shared_ptr<NetUtil::Asio::Service> &service,
                               const Options &options)
    : NetUtil::Asio::SSLServer(service, requireServerContext(), options.port),
      _options(options),
      _deviceName(options.deviceName)
{
    SetupNoDelay(true);
    SetupReuseAddress(true);
    SetupReusePort(true);
    _serverFingerprint = QByteArray::fromStdString(SslCertConf::ins()->getFingerPrint());
}

IpDirectServer::~IpDirectServer()
{
    std::shared_ptr<PendingRequest> dummy;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        for (auto &pending : _pending) {
            if (pending && pending->timer)
                pending->timer->Cancel();
        }
        _pending.clear();
    }
    if (IsStarted())
        NetUtil::Asio::SSLServer::Stop();
}

bool IpDirectServer::start()
{
    if (IsStarted())
        return true;
    return Start();
}

bool IpDirectServer::Stop()
{
    {
        std::lock_guard<std::mutex> locker(_mutex);
        for (auto &pending : _pending) {
            if (pending && pending->timer)
                pending->timer->Cancel();
        }
        _pending.clear();
    }
    if (!IsStarted())
        return false;
    return NetUtil::Asio::SSLServer::Stop();
}

std::shared_ptr<NetUtil::Asio::SSLSession> IpDirectServer::CreateSession(
        const std::shared_ptr<NetUtil::Asio::SSLServer> &server)
{
    auto owner = std::static_pointer_cast<IpDirectServer>(server);
    std::weak_ptr<IpDirectServer> weakOwner = owner;
    return std::make_shared<IpDirectSession>(server, weakOwner, _options);
}

void IpDirectServer::onDisconnected(std::shared_ptr<NetUtil::Asio::SSLSession> &session)
{
    if (session)
        handleSessionClosed(session->id().string());
}

void IpDirectServer::onError(int error, const std::string &category,
                             const std::string &message)
{
    std::cerr << "IpDirectServer error, code:" << error
              << " category:" << category
              << " message:" << message << std::endl;
}

void IpDirectServer::setPolicyHandler(PolicyHandler handler)
{
    std::lock_guard<std::mutex> locker(_mutex);
    _policyHandler = std::move(handler);
}

void IpDirectServer::setPromptHandler(PromptHandler handler)
{
    std::lock_guard<std::mutex> locker(_mutex);
    _promptHandler = std::move(handler);
}

void IpDirectServer::setResolutionHandler(ResolutionHandler handler)
{
    std::lock_guard<std::mutex> locker(_mutex);
    _resolutionHandler = std::move(handler);
}

void IpDirectServer::setDeviceName(const QString &deviceName)
{
    std::lock_guard<std::mutex> locker(_mutex);
    _deviceName = deviceName;
}

int IpDirectServer::pendingCount() const
{
    std::lock_guard<std::mutex> locker(_mutex);
    return _pending.size();
}

qint64 IpDirectServer::steadyNowMs() const
{
    return ::IpDirect::steadyNowMs();
}

bool IpDirectServer::registerRequestIdLocked(const QByteArray &requestId, qint64 now)
{
    for (auto it = _seenRequestIds.begin(); it != _seenRequestIds.end();) {
        if (now - it.value() > _options.replayTtlMs)
            it = _seenRequestIds.erase(it);
        else
            ++it;
    }
    if (_seenRequestIds.contains(requestId))
        return false;
    if (_seenRequestIds.size() >= 10000) {
        // Never let the replay cache grow unbounded. Drop the oldest entry.
        auto oldest = _seenRequestIds.begin();
        for (auto it = _seenRequestIds.begin(); it != _seenRequestIds.end(); ++it) {
            if (it.value() < oldest.value())
                oldest = it;
        }
        _seenRequestIds.erase(oldest);
    }
    _seenRequestIds.insert(requestId, now);
    return true;
}

bool IpDirectServer::allowRateLocked(const QString &sourceIp, qint64 now)
{
    if (_options.rateLimitMaxRequests <= 0 || _options.rateLimitWindowMs <= 0)
        return true;

    auto &events = _rateEvents[sourceIp];
    QVector<qint64> kept;
    kept.reserve(events.size() + 1);
    for (qint64 timestamp : events) {
        if (now - timestamp <= _options.rateLimitWindowMs)
            kept.append(timestamp);
    }
    if (kept.size() >= _options.rateLimitMaxRequests) {
        events = kept;
        return false;
    }
    kept.append(now);
    events = kept;

    if (_rateEvents.size() > 1024) {
        for (auto it = _rateEvents.begin(); it != _rateEvents.end();) {
            if (it.key() == sourceIp) {
                ++it;
                continue;
            }
            bool active = false;
            for (qint64 timestamp : it.value()) {
                if (now - timestamp <= _options.rateLimitWindowMs) {
                    active = true;
                    break;
                }
            }
            if (active)
                ++it;
            else
                it = _rateEvents.erase(it);
        }
    }
    return true;
}

void IpDirectServer::handleRequest(const std::string &sessionId,
                                   const QString &sourceIp,
                                   const QByteArray &peerFingerprint,
                                   const Message &request,
                                   std::function<bool(const QByteArray &, bool)> send)
{
    auto sendReject = [&send](const QByteArray &requestId, RejectReason reason) {
        Message reply;
        reply.type = MessageType::Reject;
        if (requestId.size() == kRequestIdSize)
            reply.requestId = requestId;
        reply.reason = reason;
        QByteArray frame;
        QString error;
        if (!RequestCodec::encode(reply, &frame, &error) || !send(frame, true))
            send(QByteArray(), true);
    };

    // Only a well-formed Request frame with a client fingerprint matching the
    // actual TLS peer certificate can enter the prompt flow.
    if (request.requestId.size() != kRequestIdSize
        || request.clientNonce.size() != kNonceSize
        || !request.serverNonce.isEmpty()
        || !request.sas.isEmpty()
        || request.reason != RejectReason::None
        || !request.serverFingerprint.isEmpty()
        || !request.serverDeviceName.isEmpty()
        || request.clientFingerprint.isEmpty()
        || request.clientFingerprint.size() > kMaxFingerprintBytes
        || request.clientDeviceName.size() > kMaxDeviceNameBytes
        || request.clientFingerprint != peerFingerprint) {
        sendReject(request.requestId, RejectReason::Malformed);
        return;
    }

    const QString peerIp = sourceIp.isEmpty() ? QStringLiteral("unknown") : sourceIp;
    const qint64 now = steadyNowMs();
    bool replay = false;
    bool rateLimited = false;
    PolicyHandler policyHandler;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        replay = !registerRequestIdLocked(request.requestId, now);
        if (!replay)
            rateLimited = !allowRateLocked(peerIp, now);
        policyHandler = _policyHandler;
    }
    if (replay) {
        sendReject(request.requestId, RejectReason::Replay);
        return;
    }
    if (rateLimited) {
        sendReject(request.requestId, RejectReason::RateLimited);
        return;
    }
    // Unconfigured servers fail closed instead of prompting implicitly.
    if (!policyHandler || !policyHandler()) {
        sendReject(request.requestId, RejectReason::PolicyDisabled);
        return;
    }

    QString deviceName;
    bool busy = false;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        busy = _pending.size() >= static_cast<size_t>(std::max(0, _options.maxPendingRequests))
                || _pending.contains(request.requestId);
        deviceName = _deviceName;
    }
    if (busy) {
        sendReject(request.requestId, RejectReason::Busy);
        return;
    }

    const QByteArray serverNonce = randomNonce();
    const QString sas = computeSas(request.clientFingerprint, _serverFingerprint,
                                   request.clientNonce, serverNonce, request.requestId);
    if (sas.isEmpty() || _serverFingerprint.isEmpty()) {
        sendReject(request.requestId, RejectReason::InternalError);
        return;
    }

    Message challenge;
    challenge.type = MessageType::Challenge;
    challenge.requestId = request.requestId;
    challenge.clientNonce = request.clientNonce;
    challenge.serverNonce = serverNonce;
    challenge.clientFingerprint = request.clientFingerprint;
    challenge.serverFingerprint = _serverFingerprint;
    challenge.clientDeviceName = request.clientDeviceName;
    challenge.serverDeviceName = limitedDeviceName(deviceName);
    challenge.sas = sas.toLatin1();
    QByteArray challengeFrame;
    QString error;
    if (!RequestCodec::encode(challenge, &challengeFrame, &error)) {
        sendReject(request.requestId, RejectReason::InternalError);
        return;
    }

    auto pending = std::make_shared<PendingRequest>();
    pending->requestId = request.requestId;
    pending->sessionId = sessionId;
    pending->sourceIp = peerIp;
    pending->deviceName = QString::fromUtf8(request.clientDeviceName);
    pending->clientFingerprint = request.clientFingerprint;
    pending->serverFingerprint = _serverFingerprint;
    pending->clientNonce = request.clientNonce;
    pending->serverNonce = serverNonce;
    pending->serverDeviceName = challenge.serverDeviceName;
    pending->intent = request.intent;
    pending->sas = sas;
    pending->send = std::move(send);

    PromptHandler promptHandler;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        if (_pending.size() >= static_cast<size_t>(std::max(0, _options.maxPendingRequests))
            || _pending.contains(request.requestId)) {
            busy = true;
        } else {
            pending->timer = std::make_shared<NetUtil::Asio::Timer>(service());
            std::weak_ptr<IpDirectServer> weakOwner =
                    std::static_pointer_cast<IpDirectServer>(shared_from_this());
            const QByteArray requestId = request.requestId;
            pending->timer->Setup([weakOwner, requestId](bool canceled) {
                if (canceled)
                    return;
                if (auto server = weakOwner.lock())
                    server->resolveRequest(requestId, false, RejectReason::Timeout);
            });
            pending->timer->Setup(BaseKit::Timespan::milliseconds(_options.promptTimeoutMs));
            pending->timer->WaitAsync();
            _pending.insert(request.requestId, pending);
            promptHandler = _promptHandler;
        }
    }
    if (busy) {
        sendReject(request.requestId, RejectReason::Busy);
        return;
    }

    if (!pending->send(challengeFrame, false)) {
        resolveRequest(request.requestId, false, RejectReason::InternalError);
        return;
    }

    if (promptHandler) {
        PromptRequest prompt;
        prompt.requestId = request.requestId;
        prompt.sourceIp = peerIp;
        prompt.deviceName = pending->deviceName;
        prompt.sas = sas;
        prompt.clientFingerprint = pending->clientFingerprint;
        prompt.serverFingerprint = pending->serverFingerprint;
        prompt.intent = pending->intent;
        prompt.timeoutMs = _options.promptTimeoutMs;
        promptHandler(prompt);
    }
}

void IpDirectServer::handleCancel(const std::string &sessionId, const QByteArray &requestId)
{
    {
        std::lock_guard<std::mutex> locker(_mutex);
        auto it = _pending.find(requestId);
        if (it == _pending.end() || !it.value() || it.value()->sessionId != sessionId)
            return;
    }
    resolveRequest(requestId, false, RejectReason::Canceled);
}

void IpDirectServer::handleSessionClosed(const std::string &sessionId)
{
    QVector<std::shared_ptr<PendingRequest>> removed;
    ResolutionHandler resolutionHandler;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        for (auto it = _pending.begin(); it != _pending.end();) {
            if (it.value() && it.value()->sessionId == sessionId) {
                removed.append(it.value());
                it = _pending.erase(it);
            } else {
                ++it;
            }
        }
        resolutionHandler = _resolutionHandler;
    }
    for (const auto &pending : removed) {
        if (pending->timer)
            pending->timer->Cancel();
        if (resolutionHandler) {
            RequestResolution resolution;
            resolution.requestId = pending->requestId;
            resolution.sourceIp = pending->sourceIp;
            resolution.deviceName = pending->deviceName;
            resolution.accepted = false;
            resolution.reason = RejectReason::ConnectionFailed;
            resolution.clientFingerprint = pending->clientFingerprint;
            resolution.serverFingerprint = pending->serverFingerprint;
            resolution.sas = pending->sas;
            resolution.intent = pending->intent;
            resolutionHandler(resolution);
        }
    }
}

bool IpDirectServer::resolveRequest(const QByteArray &requestId, bool accepted,
                                    RejectReason reason)
{
    std::shared_ptr<PendingRequest> pending;
    ResolutionHandler resolutionHandler;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        auto it = _pending.find(requestId);
        if (it == _pending.end() || !it.value())
            return false;
        pending = it.value();
        _pending.erase(it);
        resolutionHandler = _resolutionHandler;
    }
    if (pending->timer)
        pending->timer->Cancel();

    Message reply;
    RejectReason effectiveReason = RejectReason::None;
    if (accepted) {
        reply.type = MessageType::Accept;
        reply.requestId = pending->requestId;
        reply.clientNonce = pending->clientNonce;
        reply.serverNonce = pending->serverNonce;
        reply.clientFingerprint = pending->clientFingerprint;
        reply.serverFingerprint = pending->serverFingerprint;
        reply.serverDeviceName = pending->serverDeviceName;
        reply.sas = pending->sas.toLatin1();
    } else {
        effectiveReason = (reason == RejectReason::None) ? RejectReason::InternalError : reason;
        reply.type = MessageType::Reject;
        reply.requestId = pending->requestId;
        reply.reason = effectiveReason;
    }

    QByteArray frame;
    QString error;
    const bool encoded = RequestCodec::encode(reply, &frame, &error);
    if (pending->send) {
        if (!encoded || !pending->send(frame, true))
            pending->send(QByteArray(), true);
    }

    if (resolutionHandler) {
        RequestResolution resolution;
        resolution.requestId = pending->requestId;
        resolution.sourceIp = pending->sourceIp;
        resolution.deviceName = pending->deviceName;
        resolution.accepted = accepted;
        resolution.reason = accepted ? RejectReason::None : effectiveReason;
        resolution.clientFingerprint = pending->clientFingerprint;
        resolution.serverFingerprint = pending->serverFingerprint;
        resolution.sas = pending->sas;
        resolution.intent = pending->intent;
        resolutionHandler(resolution);
    }
    return true;
}

bool IpDirectServer::respond(const QByteArray &requestId, bool accept)
{
    return resolveRequest(requestId, accept, accept ? RejectReason::None : RejectReason::UserRejected);
}

bool IpDirectServer::reject(const QByteArray &requestId, RejectReason reason)
{
    return resolveRequest(requestId, false,
                          reason == RejectReason::None ? RejectReason::UserRejected : reason);
}

// ---------------------------------------------------------------------------
// Client
// ---------------------------------------------------------------------------

std::shared_ptr<IpDirectClient> IpDirectClient::create(
        const std::shared_ptr<NetUtil::Asio::Service> &service,
        const QString &address, quint16 port,
        const Options &options)
{
    if (!service)
        return nullptr;
    try {
        auto context = createTlsContext(false);
        if (!context)
            return nullptr;
        return std::make_shared<IpDirectClient>(service, context, address, port, options);
    } catch (const std::exception &e) {
        std::cerr << "IpDirectClient creation failed: " << e.what() << std::endl;
        return nullptr;
    }
}

IpDirectClient::IpDirectClient(const std::shared_ptr<NetUtil::Asio::Service> &service,
                               const std::shared_ptr<NetUtil::Asio::SSLContext> &context,
                               const QString &address, quint16 port,
                               const Options &options)
    : NetUtil::Asio::SSLClient(service, context, address.toStdString(), port),
      _options(options),
      _serverAddress(address)
{
    SetupNoDelay(true);
    _localFingerprint = QByteArray::fromStdString(SslCertConf::ins()->getFingerPrint());
}

void IpDirectClient::setChallengeHandler(ChallengeHandler handler)
{
    std::lock_guard<std::mutex> locker(_mutex);
    _challengeHandler = std::move(handler);
}

void IpDirectClient::setResultHandler(ResultHandler handler)
{
    std::lock_guard<std::mutex> locker(_mutex);
    _resultHandler = std::move(handler);
}

void IpDirectClient::start()
{
    {
        std::lock_guard<std::mutex> locker(_mutex);
        if (_state != State::Idle)
            return;
        _state = State::Connecting;
    }
    if (!ConnectAsync())
        finish(false, RejectReason::ConnectionFailed);
}

void IpDirectClient::cancel()
{
    QByteArray requestId;
    bool sendCancel = false;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        if (_state == State::Finished)
            return;
        requestId = _requestId;
        sendCancel = IsHandshaked() && requestId.size() == kRequestIdSize;
    }
    if (sendCancel) {
        Message cancelMessage;
        cancelMessage.type = MessageType::Cancel;
        cancelMessage.requestId = requestId;
        QByteArray frame;
        QString error;
        if (RequestCodec::encode(cancelMessage, &frame, &error))
            SendAsync(frame.constData(), frame.size());
    }
    finish(false, RejectReason::Canceled);
}

void IpDirectClient::stop()
{
    std::shared_ptr<NetUtil::Asio::Timer> timer;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        _state = State::Finished;
        timer = _timer;
        _timer.reset();
    }
    if (timer)
        timer->Cancel();
    if (IsConnected() || IsHandshaked())
        DisconnectAsync();
}

bool IpDirectClient::isFinished() const
{
    std::lock_guard<std::mutex> locker(_mutex);
    return _state == State::Finished;
}

QByteArray IpDirectClient::requestId() const
{
    std::lock_guard<std::mutex> locker(_mutex);
    return _requestId;
}

QString IpDirectClient::sas() const
{
    std::lock_guard<std::mutex> locker(_mutex);
    return QString::fromLatin1(_sas);
}

QByteArray IpDirectClient::peerFingerprint() const
{
    std::lock_guard<std::mutex> locker(_mutex);
    return _peerFingerprint;
}

void IpDirectClient::onHandshaked()
{
    State state;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        state = _state;
    }
    if (state != State::Connecting) {
        DisconnectAsync();
        return;
    }

    const QByteArray peerFp = peerCertificateFingerprint(stream().native_handle());
    if (peerFp.isEmpty() || _localFingerprint.isEmpty()) {
        finish(false, RejectReason::InternalError);
        return;
    }

    const QByteArray requestId = randomRequestId();
    const QByteArray clientNonce = randomNonce();
    Message request;
    request.type = MessageType::Request;
    request.requestId = requestId;
    request.clientNonce = clientNonce;
    request.clientFingerprint = _localFingerprint;
    request.clientDeviceName = limitedDeviceName(_options.deviceName);
    request.intent = _options.intent;
    QByteArray frame;
    QString error;
    if (!RequestCodec::encode(request, &frame, &error)) {
        finish(false, RejectReason::InternalError);
        return;
    }

    {
        std::lock_guard<std::mutex> locker(_mutex);
        if (_state != State::Connecting)
            return;
        _state = State::WaitingChallenge;
        _requestId = requestId;
        _clientNonce = clientNonce;
        _peerFingerprint = peerFp;
    }
    rescheduleTimer(_options.responseTimeoutMs, RejectReason::Timeout);
    if (!SendAsync(frame.constData(), frame.size()))
        finish(false, RejectReason::InternalError);
}

void IpDirectClient::onReceived(const void *buffer, size_t size)
{
    if (!buffer || size == 0)
        return;
    _buffer.append(static_cast<const char *>(buffer), static_cast<int>(size));
    if (_buffer.size() > kMaxFrameSize * 2) {
        finish(false, RejectReason::Malformed);
        return;
    }

    while (_buffer.size() >= kHeaderSize) {
        RequestCodec::Header header;
        QString error;
        if (!RequestCodec::decodeHeader(_buffer, &header, &error)) {
            finish(false, RejectReason::Malformed);
            return;
        }
        const int total = kHeaderSize + header.payloadLength;
        if (total > kMaxFrameSize) {
            finish(false, RejectReason::Malformed);
            return;
        }
        if (_buffer.size() < total)
            return;
        const QByteArray frame = _buffer.left(total);
        _buffer.remove(0, total);

        Message message;
        if (!RequestCodec::decode(frame, &message, &error)) {
            finish(false, RejectReason::Malformed);
            return;
        }
        handleMessage(message);
        if (isFinished())
            return;
    }
}

void IpDirectClient::onDisconnected()
{
    finish(false, RejectReason::ConnectionFailed);
}

void IpDirectClient::onError(int error, const std::string &category,
                             const std::string &message)
{
    std::cerr << "IpDirectClient error, code:" << error
              << " category:" << category
              << " message:" << message << std::endl;
    finish(false, RejectReason::ConnectionFailed);
}

void IpDirectClient::handleMessage(const Message &message)
{
    State state;
    QByteArray requestId;
    QByteArray clientNonce;
    QByteArray serverNonce;
    QByteArray localFp;
    QByteArray peerFp;
    QByteArray sas;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        state = _state;
        requestId = _requestId;
        clientNonce = _clientNonce;
        serverNonce = _serverNonce;
        localFp = _localFingerprint;
        peerFp = _peerFingerprint;
        sas = _sas;
    }
    if (state == State::Finished)
        return;
    if (message.requestId != requestId) {
        finish(false, RejectReason::InvalidState);
        return;
    }

    auto rejectReason = [](RejectReason reason) {
        return reason == RejectReason::None ? RejectReason::InternalError : reason;
    };

    if (state == State::WaitingChallenge) {
        if (message.type == MessageType::Reject) {
            finish(false, rejectReason(message.reason));
            return;
        }
        if (message.type != MessageType::Challenge) {
            finish(false, RejectReason::InvalidState);
            return;
        }
        if (message.serverNonce.size() != kNonceSize
            || message.clientNonce != clientNonce
            || message.clientFingerprint != localFp
            || message.serverFingerprint.isEmpty()
            || message.serverFingerprint != peerFp) {
            finish(false, RejectReason::SasMismatch);
            return;
        }
        const QString computed = computeSas(localFp, peerFp, clientNonce,
                                            message.serverNonce, requestId);
        if (computed.isEmpty() || computed.toLatin1() != message.sas) {
            finish(false, RejectReason::SasMismatch);
            return;
        }

        ChallengeHandler handler;
        Challenge challenge;
        {
            std::lock_guard<std::mutex> locker(_mutex);
            if (_state != State::WaitingChallenge)
                return;
            _serverNonce = message.serverNonce;
            _serverFingerprint = message.serverFingerprint;
            _sas = message.sas;
            _serverDeviceName = message.serverDeviceName;
            _state = State::WaitingDecision;
            handler = _challengeHandler;
            challenge.requestId = requestId;
            challenge.sas = computed;
            challenge.serverDeviceName = QString::fromUtf8(message.serverDeviceName);
            challenge.serverFingerprint = message.serverFingerprint;
        }
        rescheduleTimer(_options.decisionTimeoutMs, RejectReason::Timeout);
        if (handler)
            handler(challenge);
        return;
    }

    if (state == State::WaitingDecision) {
        if (message.type == MessageType::Reject) {
            finish(false, rejectReason(message.reason));
            return;
        }
        if (message.type != MessageType::Accept) {
            finish(false, RejectReason::InvalidState);
            return;
        }
        const QString computed = computeSas(localFp, peerFp, clientNonce,
                                            serverNonce, requestId);
        if (message.clientNonce != clientNonce
            || message.serverNonce != serverNonce
            || message.clientFingerprint != localFp
            || message.serverFingerprint != peerFp
            || message.sas != sas
            || computed.isEmpty()
            || computed.toLatin1() != message.sas) {
            finish(false, RejectReason::SasMismatch);
            return;
        }
        {
            std::lock_guard<std::mutex> locker(_mutex);
            if (_state != State::WaitingDecision)
                return;
            _serverFingerprint = message.serverFingerprint;
            _sas = message.sas;
            if (!message.serverDeviceName.isEmpty())
                _serverDeviceName = message.serverDeviceName;
        }
        finish(true, RejectReason::None);
        return;
    }

    finish(false, RejectReason::InvalidState);
}

void IpDirectClient::rescheduleTimer(int timeoutMs, RejectReason reason)
{
    std::lock_guard<std::mutex> locker(_mutex);
    if (_state == State::Finished)
        return;
    if (_timer) {
        _timer->Cancel();
        _timer.reset();
    }
    if (timeoutMs <= 0)
        return;
    auto self = std::static_pointer_cast<IpDirectClient>(shared_from_this());
    std::weak_ptr<IpDirectClient> weak = self;
    auto timer = std::make_shared<NetUtil::Asio::Timer>(service());
    timer->Setup([weak, reason](bool canceled) {
        if (canceled)
            return;
        if (auto client = weak.lock())
            client->finish(false, reason);
    });
    timer->Setup(BaseKit::Timespan::milliseconds(timeoutMs));
    timer->WaitAsync();
    _timer = timer;
}

void IpDirectClient::finish(bool accepted, RejectReason reason)
{
    ResultHandler handler;
    Result result;
    std::shared_ptr<NetUtil::Asio::Timer> timer;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        if (_state == State::Finished)
            return;
        _state = State::Finished;
        timer = _timer;
        _timer.reset();
        handler = _resultHandler;
        result.accepted = accepted;
        result.reason = accepted ? RejectReason::None : reason;
        result.requestId = _requestId;
        result.sas = QString::fromLatin1(_sas);
        result.serverDeviceName = QString::fromUtf8(_serverDeviceName);
        result.serverFingerprint = _serverFingerprint.isEmpty() ? _peerFingerprint
                                                                : _serverFingerprint;
        result.serverAddress = _serverAddress;
        result.intent = _options.intent;
    }
    if (timer)
        timer->Cancel();
    if (handler)
        handler(result);
    if (IsConnected() || IsHandshaked())
        DisconnectAsync();
}

}   // namespace IpDirect
