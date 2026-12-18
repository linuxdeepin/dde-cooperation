// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PROTOCLIENT_H
#define PROTOCLIENT_H

#include "asioservice.h"
#include "protoendpoint.h"

#include "asio/ssl_client.h"
#include "string/format.h"
#include "threads/thread.h"

#include <mutex>
#include <utility>

class ProtoClient : public NetUtil::Asio::SSLClient, public ProtoEndpoint
{
public:
    // Every cooperation session carries latency sensitive traffic (RPC
    // replies and reverse-tunnel frames). Nagle plus delayed ACK stalls the
    // tunnel window for tens of milliseconds per round and drops transfer
    // throughput from hundreds of MB/s to a few MB/s, so keep it off.
    template <typename... Args>
    explicit ProtoClient(Args &&...args)
        : NetUtil::Asio::SSLClient(std::forward<Args>(args)...)
    {
        SetupNoDelay(true);
    }

    void DisconnectAndStop();

    bool connectReplyed();

    bool hasConnected(const std::string &ip) override;

    // Stable identity of this client connection. Session authentication is
    // bound to this id rather than a process-wide placeholder.
    std::string sessionId() const { return id().string(); }

    bool startHeartbeat();

    void setRealIP(const std::string &real_ip);

protected:
    void onConnected() override;

    void onHandshaked() override;

    void onDisconnected() override;

    void onError(int error, const std::string &category, const std::string &message) override;

    // Protocol handlers
    void onReceive(const ::proto::DisconnectRequest &request) override;
    void onReceive(const ::proto::OriginMessage &response) override;
    void onReceive(const ::proto::MessageReject &reject) override;
    void onReceive(const ::proto::MessageNotify &notify) override;

    // Protocol implementation
    void onReceived(const void *buffer, size_t size) override;
    size_t onSend(const void *data, size_t size) override;

    void onReceiveError(const char *reason) override;

private:
    void handlePong(const std::string &remote);

    bool pingMessageStart();
    void pingTimerStop();

    std::string connectedHost() const;
    void setConnectedHost(const std::string &host);
    std::string realIP() const;

    void onHeartbeatTimeout(bool canceled);

private:
    std::atomic<bool> _stop { false };
    std::atomic<bool> _connect_replay { false };

    // Written by asio callbacks and read by callers on other threads
    // (hasConnected through the tunnel send path).
    mutable std::mutex _host_mutex;
    std::string _connected_host = { "" };
    std::string _real_ip = { "" };
    // heartbeat: ping <-> pong
    std::shared_ptr<Timer> _ping_timer { nullptr };
    std::atomic<int> _nopong_count { 0 };
};

#endif // PROTOCLIENT_H
