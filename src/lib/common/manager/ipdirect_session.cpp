// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipdirect_session.h"

#include "asioservice.h"
#include "ipdirect_channel.h"
#include "sslcertconf.h"

#include <QString>

#include <iostream>
#include <utility>

namespace IpDirect {

Coordinator::Coordinator()
    : Coordinator(Options {})
{
}

Coordinator::Coordinator(const Options &options)
    : _options(options),
      _service(std::make_shared<AsioService>())
{
    if (_service)
        _service->Start();
}

Coordinator::~Coordinator()
{
    std::shared_ptr<IpDirectClient> client;
    std::shared_ptr<IpDirectServer> server;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        client = _client;
        _client.reset();
        _challengeHandler = {};
        _resultHandler = {};
        _promptHandler = {};
        _promptResolvedHandler = {};
        _prompts.clear();
    }
    if (client)
        client->stop();
    {
        std::lock_guard<std::mutex> locker(_mutex);
        server = _server;
        _server.reset();
    }
    if (server)
        server->Stop();
    if (_service)
        _service->Stop();
}

bool Coordinator::startServer()
{
    std::shared_ptr<IpDirectServer> server;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        if (_server)
            return true;
        IpDirectServer::Options serverOptions;
        serverOptions.port = _options.port;
        serverOptions.deviceName = _options.deviceName;
        serverOptions.promptTimeoutMs = _options.promptTimeoutMs;
        serverOptions.handshakeTimeoutMs = _options.handshakeTimeoutMs;
        serverOptions.requestReadTimeoutMs = _options.requestReadTimeoutMs;
        serverOptions.rateLimitWindowMs = _options.rateLimitWindowMs;
        serverOptions.rateLimitMaxRequests = _options.rateLimitMaxRequests;
        serverOptions.replayTtlMs = _options.replayTtlMs;
        serverOptions.maxPendingRequests = _options.maxPendingRequests;
        server = IpDirectServer::create(_service, serverOptions);
    }
    if (!server)
        return false;

    std::weak_ptr<Coordinator> weakSelf = shared_from_this();
    server->setPolicyHandler([weakSelf]() {
        auto self = weakSelf.lock();
        if (!self)
            return false;
        PolicyHandler handler;
        {
            std::lock_guard<std::mutex> locker(self->_mutex);
            handler = self->_policyHandler;
        }
        return handler ? handler() : false;
    });
    server->setPromptHandler([weakSelf](const PromptRequest &request) {
        auto self = weakSelf.lock();
        if (!self)
            return;
        PromptInfo info;
        info.requestId = request.requestId;
        info.sourceIp = request.sourceIp;
        info.deviceName = request.deviceName;
        info.sas = request.sas;
        info.clientFingerprint = request.clientFingerprint;
        info.intent = request.intent;
        info.timeoutMs = request.timeoutMs;
        PromptHandler handler;
        {
            std::lock_guard<std::mutex> locker(self->_mutex);
            self->_prompts.insert(request.requestId, info);
            handler = self->_promptHandler;
        }
        if (handler)
            handler(info);
    });
    server->setResolutionHandler([weakSelf](const RequestResolution &resolution) {
        auto self = weakSelf.lock();
        if (!self)
            return;
        PromptInfo info;
        bool hadPrompt = false;
        {
            std::lock_guard<std::mutex> locker(self->_mutex);
            auto it = self->_prompts.find(resolution.requestId);
            if (it != self->_prompts.end()) {
                info = it.value();
                self->_prompts.erase(it);
                hadPrompt = true;
            }
        }
        if (!hadPrompt)
            return;
        PromptResolvedHandler handler;
        {
            std::lock_guard<std::mutex> locker(self->_mutex);
            handler = self->_promptResolvedHandler;
        }
        if (handler)
            handler(info, resolution.accepted, resolution.reason);
    });

    {
        std::lock_guard<std::mutex> locker(_mutex);
        _server = server;
    }
    if (!server->start()) {
        std::lock_guard<std::mutex> locker(_mutex);
        if (_server == server)
            _server.reset();
        return false;
    }
    return true;
}

void Coordinator::stopServer()
{
    std::shared_ptr<IpDirectServer> server;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        server = _server;
        _server.reset();
        _prompts.clear();
    }
    if (server)
        server->Stop();
}

void Coordinator::setPolicyHandler(PolicyHandler handler)
{
    std::lock_guard<std::mutex> locker(_mutex);
    _policyHandler = std::move(handler);
}

void Coordinator::setPromptHandler(PromptHandler handler)
{
    std::lock_guard<std::mutex> locker(_mutex);
    _promptHandler = std::move(handler);
}

void Coordinator::setPromptResolvedHandler(PromptResolvedHandler handler)
{
    std::lock_guard<std::mutex> locker(_mutex);
    _promptResolvedHandler = std::move(handler);
}

void Coordinator::setDeviceName(const QString &deviceName)
{
    std::shared_ptr<IpDirectServer> server;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        _options.deviceName = deviceName;
        server = _server;
    }
    if (server)
        server->setDeviceName(deviceName);
}

bool Coordinator::pinPeerFingerprint(const QByteArray &fingerprint, bool peerIsServer)
{
    if (fingerprint.isEmpty())
        return false;
    try {
        // The SAS challenge authenticates both peers mutually, and the later
        // cooperation/mesh roles are decided by the cooperation flow, not by
        // who accepted the prompt. Pin the peer for both TLS roles so a paired
        // device can act as server or client in either direction; role
        // isolation still applies to peers that were never SAS-verified.
        SslCertConf::ins()->writeTrustPrint(peerIsServer, fingerprint.toStdString());
        SslCertConf::ins()->writeTrustPrint(!peerIsServer, fingerprint.toStdString());
    } catch (const std::exception &e) {
        std::cerr << "IP direct trust pin failed: " << e.what() << std::endl;
        return false;
    }
    const SslCertConf::TrustRole role = peerIsServer
            ? SslCertConf::TrustRole::Server
            : SslCertConf::TrustRole::Client;
    const SslCertConf::TrustRole otherRole = peerIsServer
            ? SslCertConf::TrustRole::Client
            : SslCertConf::TrustRole::Server;
    return SslCertConf::ins()->isTrustedFingerprintForRole(fingerprint.toStdString(), role)
            && SslCertConf::ins()->isTrustedFingerprintForRole(fingerprint.toStdString(), otherRole);
}

bool Coordinator::respond(const QByteArray &requestId, bool accept)
{
    PromptInfo info;
    bool found = false;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        auto it = _prompts.find(requestId);
        if (it != _prompts.end()) {
            info = it.value();
            found = true;
        }
    }
    if (!found)
        return false;

    if (accept && !pinPeerFingerprint(info.clientFingerprint, false)) {
        std::shared_ptr<IpDirectServer> server;
        {
            std::lock_guard<std::mutex> locker(_mutex);
            server = _server;
        }
        if (server)
            server->reject(requestId, RejectReason::InternalError);
        return false;
    }

    std::shared_ptr<IpDirectServer> server;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        server = _server;
    }
    if (!server)
        return false;
    return server->respond(requestId, accept);
}

bool Coordinator::rejectRequest(const QByteArray &requestId, RejectReason reason)
{
    std::shared_ptr<IpDirectServer> server;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        server = _server;
    }
    if (!server)
        return false;
    return server->reject(requestId,
                          reason == RejectReason::None ? RejectReason::UserRejected : reason);
}

int Coordinator::pendingPromptCount() const
{
    std::lock_guard<std::mutex> locker(_mutex);
    return _prompts.size();
}

void Coordinator::requestConnection(const QString &address, quint16 port,
                                    const QString &deviceName,
                                    ChallengeHandler challengeHandler,
                                    ResultHandler resultHandler,
                                    RequestIntent intent)
{
    std::shared_ptr<IpDirectClient> oldClient;
    std::shared_ptr<IpDirectClient> client;
    IpDirectClient::Options clientOptions;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        oldClient = _client;
        _client.reset();
        _challengeHandler = std::move(challengeHandler);
        _resultHandler = std::move(resultHandler);
        _requestAddress = address;
        if (!deviceName.isEmpty())
            _options.deviceName = deviceName;
        clientOptions.deviceName = _options.deviceName;
        clientOptions.intent = intent;
        clientOptions.responseTimeoutMs = _options.responseTimeoutMs;
        clientOptions.decisionTimeoutMs = _options.decisionTimeoutMs;
    }
    if (oldClient)
        oldClient->stop();

    client = IpDirectClient::create(_service, address, port, clientOptions);
    if (!client) {
        ResultHandler handler;
        {
            std::lock_guard<std::mutex> locker(_mutex);
            _challengeHandler = {};
            handler = _resultHandler;
            _resultHandler = {};
            _requestAddress.clear();
        }
        if (handler) {
            RequestResult result;
            result.accepted = false;
            result.reason = RejectReason::InternalError;
            result.targetAddress = address;
            handler(result);
        }
        return;
    }

    {
        std::lock_guard<std::mutex> locker(_mutex);
        if (_requestAddress != address) {
            client->stop();
            return;
        }
        _client = client;
    }

    std::weak_ptr<Coordinator> weakSelf = shared_from_this();
    client->setChallengeHandler([weakSelf, address](const IpDirectClient::Challenge &challenge) {
        auto self = weakSelf.lock();
        if (!self)
            return;
        ChallengeHandler handler;
        {
            std::lock_guard<std::mutex> locker(self->_mutex);
            if (self->_requestAddress != address)
                return;
            handler = self->_challengeHandler;
        }
        if (handler)
            handler(address, challenge.serverDeviceName, challenge.sas);
    });
    client->setResultHandler([weakSelf, address](const IpDirectClient::Result &clientResult) {
        auto self = weakSelf.lock();
        if (!self)
            return;
        RequestResult result;
        result.accepted = clientResult.accepted;
        result.reason = clientResult.reason;
        result.targetAddress = address;
        result.serverDeviceName = clientResult.serverDeviceName;
        result.sas = clientResult.sas;
        result.serverFingerprint = clientResult.serverFingerprint;
        result.requestId = clientResult.requestId;
        result.intent = clientResult.intent;
        if (result.accepted) {
            if (!self->pinPeerFingerprint(result.serverFingerprint, true)) {
                result.accepted = false;
                result.reason = RejectReason::InternalError;
            }
        }
        ResultHandler handler;
        {
            std::lock_guard<std::mutex> locker(self->_mutex);
            if (self->_requestAddress != address)
                return;
            self->_challengeHandler = {};
            handler = self->_resultHandler;
            self->_resultHandler = {};
            self->_client.reset();
            self->_requestAddress.clear();
        }
        if (handler)
            handler(result);
    });
    client->start();
}

void Coordinator::cancelRequest(const QString &address)
{
    std::shared_ptr<IpDirectClient> client;
    {
        std::lock_guard<std::mutex> locker(_mutex);
        if (!_client)
            return;
        if (!address.isEmpty() && address != _requestAddress)
            return;
        client = _client;
    }
    if (client)
        client->cancel();
}

bool Coordinator::isRequesting() const
{
    std::lock_guard<std::mutex> locker(_mutex);
    return _client != nullptr;
}

}   // namespace IpDirect
