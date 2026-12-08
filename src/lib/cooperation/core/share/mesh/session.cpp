// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "session.h"

#include <algorithm>
#include <utility>

namespace coop {
namespace share {
namespace mesh {

namespace {

bool fail(std::string *error, std::string message)
{
    if (error)
        *error = std::move(message);
    return false;
}

void appendU32(std::string &out, uint32_t value)
{
    out.push_back(static_cast<char>((value >> 24) & 0xff));
    out.push_back(static_cast<char>((value >> 16) & 0xff));
    out.push_back(static_cast<char>((value >> 8) & 0xff));
    out.push_back(static_cast<char>(value & 0xff));
}

uint32_t readU32(const char *data)
{
    return (static_cast<uint32_t>(static_cast<unsigned char>(data[0])) << 24)
           | (static_cast<uint32_t>(static_cast<unsigned char>(data[1])) << 16)
           | (static_cast<uint32_t>(static_cast<unsigned char>(data[2])) << 8)
           | static_cast<uint32_t>(static_cast<unsigned char>(data[3]));
}

bool readPayload(TlsStream &stream, std::string &message, std::size_t size,
                 std::string *error)
{
    if (size > kMaxMessageLength || message.size() + size > kMaxMessageLength)
        return fail(error, "message exceeds the maximum length");
    if (size == 0)
        return true;
    std::string payload;
    if (!readExact(stream, payload, size, error))
        return false;
    message.append(payload);
    return true;
}

bool readStringPayload(TlsStream &stream, std::string &message, std::string *error)
{
    char header[4] = {};
    if (!readExact(stream, header, sizeof(header), error))
        return false;
    const uint32_t length = readU32(header);
    if (length > kMaxStringLength)
        return fail(error, "string exceeds the maximum length");
    message.append(header, sizeof(header));
    return readPayload(stream, message, length, error);
}

bool readListPayload(TlsStream &stream, std::string &message, std::string *error)
{
    char header[4] = {};
    if (!readExact(stream, header, sizeof(header), error))
        return false;
    const uint32_t count = readU32(header);
    if (count > kMaxListLength)
        return fail(error, "list exceeds the maximum length");
    const uint64_t size = static_cast<uint64_t>(count) * 4u;
    if (size > kMaxMessageLength)
        return fail(error, "list exceeds the maximum message length");
    message.append(header, sizeof(header));
    return readPayload(stream, message, static_cast<std::size_t>(size), error);
}

} // namespace

const char *sessionStateName(SessionState state) noexcept
{
    switch (state) {
    case SessionState::Idle: return "idle";
    case SessionState::Listening: return "listening";
    case SessionState::Connecting: return "connecting";
    case SessionState::Handshaking: return "handshaking";
    case SessionState::Connected: return "connected";
    case SessionState::Closed: return "closed";
    }
    return "unknown";
}

SessionState Session::state() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    return state_;
}

std::string Session::lastError() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    return lastError_;
}

bool Session::isConnected() const
{
    return state() == SessionState::Connected;
}

void Session::setStateHandler(StateHandler handler)
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    stateHandler_ = std::move(handler);
}

void Session::setState(SessionState state, const std::string &error)
{
    StateHandler handler;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (state_ == state && error == lastError_)
            return;
        state_ = state;
        if (!error.empty() || state == SessionState::Closed)
            lastError_ = error;
        handler = stateHandler_;
    }
    if (handler)
        handler(state, error);
}

void Session::reportClosed(const std::string &error)
{
    setState(SessionState::Closed, error);
}

bool readExact(TlsStream &stream, void *data, std::size_t size, std::string *error)
{
    auto *out = static_cast<char *>(data);
    std::size_t done = 0;
    while (done < size) {
        asio::error_code ec;
        const std::size_t n = stream.read_some(out + done, size - done, ec);
        if (ec) {
            return fail(error, "read failed: " + ec.message());
        }
        if (n == 0)
            return fail(error, "connection closed by peer");
        done += n;
    }
    return true;
}

bool readExact(TlsStream &stream, std::string &out, std::size_t size, std::string *error)
{
    std::string buffer(size, '\0');
    if (!readExact(stream, buffer.data(), buffer.size(), error))
        return false;
    out.append(buffer);
    return true;
}

bool writeAll(TlsStream &stream, std::string_view data, std::mutex &mutex,
              std::string *error)
{
    std::lock_guard<std::mutex> lock(mutex);
    std::size_t done = 0;
    while (done < data.size()) {
        asio::error_code ec;
        const std::size_t n =
                stream.write_some(data.data() + done, data.size() - done, ec);
        if (ec) {
            return fail(error, "write failed: " + ec.message());
        }
        if (n == 0)
            return fail(error, "connection closed while writing");
        done += n;
    }
    return true;
}

bool readHello(TlsStream &stream, Hello &hello, std::string *error)
{
    char buffer[11] = {}; // "Barrier" (7) + major (2) + minor (2)
    if (!readExact(stream, buffer, sizeof(buffer), error))
        return false;
    return decodeHello(std::string_view(buffer, sizeof(buffer)), hello, error);
}

bool readHelloBack(TlsStream &stream, HelloBack &hello, std::string *error)
{
    char header[11] = {}; // "Barrier" (7) + major (2) + minor (2)
    if (!readExact(stream, header, sizeof(header), error))
        return false;
    char lengthBytes[4] = {};
    if (!readExact(stream, lengthBytes, sizeof(lengthBytes), error))
        return false;
    const uint32_t length = readU32(lengthBytes);
    if (length + 15 > kMaxHelloLength)
        return fail(error, "hello name exceeds the maximum length");
    std::string name;
    if (length > 0 && !readExact(stream, name, length, error))
        return false;

    std::string message(header, sizeof(header));
    appendU32(message, length);
    message.append(name);
    return decodeHelloBack(message, hello, error);
}

bool readMessage(TlsStream &stream, std::string &message, std::string *error)
{
    char codeBytes[4] = {};
    if (!readExact(stream, codeBytes, sizeof(codeBytes), error))
        return false;
    const std::string_view code(codeBytes, sizeof(codeBytes));
    message.assign(codeBytes, sizeof(codeBytes));

    if (code == msg::kNoop || code == msg::kClose || code == msg::kLeave
        || code == msg::kResetOptions || code == msg::kInfoAck
        || code == msg::kKeepAlive || code == msg::kQueryInfo
        || code == msg::kBusy || code == msg::kUnknown || code == msg::kBad) {
        return true;
    }
    if (code == msg::kEnter)
        return readPayload(stream, message, 10, error);
    if (code == msg::kKeyDown || code == msg::kKeyUp)
        return readPayload(stream, message, 6, error);
    if (code == msg::kKeyRepeat)
        return readPayload(stream, message, 8, error);
    if (code == msg::kMouseDown || code == msg::kMouseUp)
        return readPayload(stream, message, 1, error);
    if (code == msg::kMouseMove || code == msg::kMouseRelMove
        || code == msg::kMouseWheel)
        return readPayload(stream, message, 4, error);
    if (code == msg::kClipboardAnnounce)
        return readPayload(stream, message, 5, error);
    if (code == msg::kClipboardData) {
        if (!readPayload(stream, message, 6, error))
            return false;
        return readStringPayload(stream, message, error);
    }
    if (code == msg::kInfo)
        return readPayload(stream, message, 14, error);
    if (code == msg::kSetOptions)
        return readListPayload(stream, message, error);
    if (code == msg::kFileTransfer) {
        if (!readPayload(stream, message, 1, error))
            return false;
        return readStringPayload(stream, message, error);
    }
    if (code == msg::kDragInfo) {
        if (!readPayload(stream, message, 2, error))
            return false;
        return readStringPayload(stream, message, error);
    }
    if (code == msg::kScreenSaver)
        return readPayload(stream, message, 1, error);
    if (code == msg::kIncompatible)
        return readPayload(stream, message, 4, error);

    return fail(error, "unknown message code: " + std::string(code));
}

bool validHelloName(const std::string &name)
{
    return name.size() <= kMaxHelloLength;
}

} // namespace mesh
} // namespace share
} // namespace coop
