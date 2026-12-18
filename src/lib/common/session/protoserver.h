// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PROTOSERVER_H
#define PROTOSERVER_H

#include "asioservice.h"
#include "protoendpoint.h"

#include "asio/ssl_server.h"

#include <utility>

class ProtoServer : public NetUtil::Asio::SSLServer, public ProtoEndpoint
{
public:
    // See ProtoClient: sessions must not coalesce small writes behind Nagle.
    template <typename... Args>
    explicit ProtoServer(Args &&...args)
        : NetUtil::Asio::SSLServer(std::forward<Args>(args)...)
    {
        SetupNoDelay(true);
    }

    bool hasConnected(const std::string &ip) override;

    // Bound accepted connections and unauthenticated TLS handshakes so a peer
    // cannot exhaust sockets or hold sessions open forever.
    void setMaxConnections(size_t maxConnections) { _max_connections = maxConnections; }
    size_t maxConnections() const { return _max_connections; }
    void setHandshakeTimeoutMs(int timeoutMs) { _handshake_timeout_ms = timeoutMs; }
    int handshakeTimeoutMs() const { return _handshake_timeout_ms; }

    // Disconnect exactly one server session by its session id, leaving other
    // connected peers untouched.
    bool disconnectSession(const std::string &sessionId);

protected:
    std::shared_ptr<NetUtil::Asio::SSLSession> CreateSession(const std::shared_ptr<NetUtil::Asio::SSLServer> &server) override;

protected:
    void onError(int error, const std::string &category, const std::string &message) override;

    void onConnected(std::shared_ptr<NetUtil::Asio::SSLSession>& session) override;

    void onDisconnected(std::shared_ptr<NetUtil::Asio::SSLSession>& session) override;

    // Protocol implementation
    size_t onSend(const void *data, size_t size) override;

private:
    bool startHeartbeat();

    void handlePing(const std::string &remote);

    void handleRealIPMapping(const std::string &real_ip, const std::string &remote_ip);

    void onHeartbeatTimeout(bool canceled);

private:
    // <ip, sessionid>. A reconnecting peer can briefly have both the old and
    // the new session, so keep all of them and route to the newest one.
    std::shared_mutex _sessionids_lock;
    std::multimap<std::string, BaseKit::UUID> _session_ids;

    // IP mapping for NAT/Router scenarios: <real_ip, remote_endpoint_ip>
    std::shared_mutex _ipmapping_lock;
    std::map<std::string, std::string> _real_to_remote_ip;
    std::map<std::string, std::string> _remote_to_real_ip;

    // heartbeat: ping <-> pong
    std::shared_ptr<Timer> _ping_timer { nullptr };
    // <ip, pinged>
    std::map<std::string, std::atomic<int>> _ping_remotes;

    size_t _max_connections { 64 };
    int _handshake_timeout_ms { 10000 };
};

#endif // PROTOSERVER_H
