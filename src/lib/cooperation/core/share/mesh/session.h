// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "protocol_codec.h"
#include "secure_stream.h"

#include <cstddef>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>

namespace coop {
namespace share {
namespace mesh {

enum class SessionState {
    Idle,
    Listening,
    Connecting,
    Handshaking,
    Connected,
    Closed,
};

const char *sessionStateName(SessionState state) noexcept;

// Shared lifecycle state for client/server sessions. Only encrypted
// connections are ever created; a session that cannot prove the peer's
// fingerprint ends up Closed with a descriptive lastError().
class Session {
public:
    using StateHandler = std::function<void(SessionState, const std::string &)>;

    Session() = default;
    virtual ~Session() = default;

    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    virtual void stop() = 0;

    SessionState state() const;
    bool isConnected() const;
    std::string lastError() const;

    // Invoked from the session thread(s); must not block or destroy the
    // session object.
    void setStateHandler(StateHandler handler);

protected:
    void setState(SessionState state, const std::string &error = {});
    void reportClosed(const std::string &error);

private:
    mutable std::mutex stateMutex_;
    SessionState state_ = SessionState::Idle;
    std::string lastError_;
    StateHandler stateHandler_;
};

// Read helpers shared by client and server sessions. They operate on the
// blocking TLS stream and translate every failure into a human-readable
// message instead of throwing.
bool readExact(TlsStream &stream, void *data, std::size_t size, std::string *error);
bool readExact(TlsStream &stream, std::string &out, std::size_t size, std::string *error);

// Legacy Barrier wraps every stream write in PacketStreamFilter: a 4-byte
// big-endian payload length followed by the payload. This applies to the
// handshake frames as well as command/data messages. readFrame() reads one
// such packet; writeAll() writes one such packet while holding `mutex` across
// the whole frame, including short writes.
bool readFrame(TlsStream &stream, std::string &payload, std::string *error);
bool writeAll(TlsStream &stream, std::string_view data, std::mutex &mutex,
              std::string *error);

// Read one framed "Barrier" + 16-bit major/minor packet.
bool readHello(TlsStream &stream, Hello &hello, std::string *error);
// Read one framed "Barrier" + versions + length-prefixed name packet.
bool readHelloBack(TlsStream &stream, HelloBack &hello, std::string *error);

// Read one complete framed protocol message (4-byte code plus its payload).
// The payload size is validated from the message code inside the frame.
// Malformed or oversized messages fail closed.
bool readMessage(TlsStream &stream, std::string &message, std::string *error);

// The protocol treats a hello name longer than 1024 bytes as a protocol error.
bool validHelloName(const std::string &name);

} // namespace mesh
} // namespace share
} // namespace coop
