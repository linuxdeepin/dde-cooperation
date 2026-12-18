// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef SESSION_H
#define SESSION_H

#include "proto_final_protocol.h"
#include <iostream>

enum SessionState {
    RPC_PINGOUT = -3,
    RPC_ERROR = -2,
    RPC_DISCONNECTED = -1,
    RPC_DISCONNECTING = 0,
    RPC_CONNECTING = 1,
    RPC_CONNECTED = 2,
};

class SessionCallInterface : public std::enable_shared_from_this<SessionCallInterface>
{
public:
    virtual void onReceivedMessage(const proto::OriginMessage &request, proto::OriginMessage *response) = 0;

    // Context-aware variant used by real client/server sessions. The default
    // forwards to the legacy overload so existing lightweight test callbacks
    // remain source-compatible.
    virtual void onReceivedMessage(const std::string &sessionId,
                                   const std::string &remote,
                                   const proto::OriginMessage &request,
                                   proto::OriginMessage *response)
    {
        (void)sessionId;
        (void)remote;
        onReceivedMessage(request, response);
    }

    virtual void onSessionClosed(const std::string &sessionId) { (void)sessionId; }

    // TLS peer certificate fingerprint observed after the handshake. Used by
    // trusted-certificate login; the default is a no-op for test callbacks.
    virtual void onPeerCertificate(const std::string &sessionId,
                                   const std::string &remote,
                                   const std::string &fingerprint)
    {
        (void)sessionId;
        (void)remote;
        (void)fingerprint;
    }

    virtual bool onStateChanged(int state, std::string &msg) = 0;

    // Return true when the message is a tunnel frame and must not enter the
    // request/response matching logic.
    virtual bool onTunnelMessage(const std::string &remote, const proto::OriginMessage &msg)
    {
        (void)remote;
        (void)msg;
        return false;
    }

    virtual bool onTunnelMessage(const std::string &sessionId,
                                 const std::string &remote,
                                 const proto::OriginMessage &msg)
    {
        (void)sessionId;
        return onTunnelMessage(remote, msg);
    }
};

#endif // SESSION_H
