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

uint32_t readU32(const char *data)
{
    return (static_cast<uint32_t>(static_cast<unsigned char>(data[0])) << 24)
           | (static_cast<uint32_t>(static_cast<unsigned char>(data[1])) << 16)
           | (static_cast<uint32_t>(static_cast<unsigned char>(data[2])) << 8)
           | static_cast<uint32_t>(static_cast<unsigned char>(data[3]));
}

bool readerError(const Reader &reader, std::string *error)
{
    return fail(error, reader.error().empty() ? "malformed message" : reader.error());
}

bool requirePayloadSize(std::string_view payload, std::size_t expected,
                        std::string *error)
{
    if (payload.size() != expected)
        return fail(error, "invalid message length");
    return true;
}

bool readLengthPrefixedString(Reader &reader, std::string *error)
{
    std::string value;
    if (!reader.readString(value))
        return readerError(reader, error);
    return true;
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

bool readFrame(TlsStream &stream, std::string &payload, std::string *error)
{
    char lengthBytes[4] = {};
    if (!readExact(stream, lengthBytes, sizeof(lengthBytes), error))
        return false;
    const uint32_t length = readU32(lengthBytes);
    if (length > kMaxMessageLength)
        return fail(error, "message exceeds the maximum length");

    payload.clear();
    if (length == 0)
        return true;
    return readExact(stream, payload, length, error);
}

bool writeAll(TlsStream &stream, std::string_view data, std::mutex &mutex,
              std::string *error)
{
    if (data.size() > kMaxMessageLength)
        return fail(error, "message exceeds the maximum length");

    char header[4] = {};
    const uint32_t length = static_cast<uint32_t>(data.size());
    header[0] = static_cast<char>((length >> 24) & 0xff);
    header[1] = static_cast<char>((length >> 16) & 0xff);
    header[2] = static_cast<char>((length >> 8) & 0xff);
    header[3] = static_cast<char>(length & 0xff);

    std::lock_guard<std::mutex> lock(mutex);
    const auto writeChunk = [&](const char *bytes, std::size_t size) {
        std::size_t done = 0;
        while (done < size) {
            asio::error_code ec;
            const std::size_t n =
                    stream.write_some(bytes + done, size - done, ec);
            if (ec)
                return fail(error, "write failed: " + ec.message());
            if (n == 0)
                return fail(error, "connection closed while writing");
            done += n;
        }
        return true;
    };
    if (!writeChunk(header, sizeof(header)))
        return false;
    return writeChunk(data.data(), data.size());
}

bool readHello(TlsStream &stream, Hello &hello, std::string *error)
{
    std::string frame;
    if (!readFrame(stream, frame, error))
        return false;
    return decodeHello(frame, hello, error);
}

bool readHelloBack(TlsStream &stream, HelloBack &hello, std::string *error)
{
    std::string frame;
    if (!readFrame(stream, frame, error))
        return false;
    return decodeHelloBack(frame, hello, error);
}

bool readMessage(TlsStream &stream, std::string &message, std::string *error)
{
    if (!readFrame(stream, message, error))
        return false;
    if (message.size() < 4)
        return fail(error, "message is too short");

    const std::string_view code(message.data(), 4);
    const std::string_view payload(message.data() + 4, message.size() - 4);

    if (code == msg::kNoop || code == msg::kClose || code == msg::kLeave
        || code == msg::kResetOptions || code == msg::kInfoAck
        || code == msg::kKeepAlive || code == msg::kQueryInfo
        || code == msg::kBusy || code == msg::kUnknown || code == msg::kBad) {
        return requirePayloadSize(payload, 0, error);
    }
    if (code == msg::kEnter)
        return requirePayloadSize(payload, 10, error);
    if (code == msg::kKeyDown || code == msg::kKeyUp)
        return requirePayloadSize(payload, 6, error);
    if (code == msg::kKeyRepeat)
        return requirePayloadSize(payload, 8, error);
    if (code == msg::kMouseDown || code == msg::kMouseUp)
        return requirePayloadSize(payload, 1, error);
    if (code == msg::kMouseMove || code == msg::kMouseRelMove
        || code == msg::kMouseWheel)
        return requirePayloadSize(payload, 4, error);
    if (code == msg::kClipboardAnnounce)
        return requirePayloadSize(payload, 5, error);
    if (code == msg::kClipboardData) {
        Reader reader(payload);
        uint8_t id = 0;
        uint32_t sequence = 0;
        uint8_t mark = 0;
        if (!reader.readU8(id) || !reader.readU32(sequence) || !reader.readU8(mark))
            return readerError(reader, error);
        if (!readLengthPrefixedString(reader, error))
            return false;
        if (!reader.atEnd())
            return fail(error, "trailing bytes after message");
        return true;
    }
    if (code == msg::kInfo)
        return requirePayloadSize(payload, 14, error);
    if (code == msg::kSetOptions) {
        Reader reader(payload);
        std::vector<uint32_t> options;
        if (!reader.readListU32(options))
            return readerError(reader, error);
        if (!reader.atEnd())
            return fail(error, "trailing bytes after message");
        return true;
    }
    if (code == msg::kFileTransfer) {
        Reader reader(payload);
        uint8_t mark = 0;
        if (!reader.readU8(mark))
            return readerError(reader, error);
        if (!readLengthPrefixedString(reader, error))
            return false;
        if (!reader.atEnd())
            return fail(error, "trailing bytes after message");
        return true;
    }
    if (code == msg::kDragInfo) {
        Reader reader(payload);
        uint16_t count = 0;
        if (!reader.readU16(count))
            return readerError(reader, error);
        if (!readLengthPrefixedString(reader, error))
            return false;
        if (!reader.atEnd())
            return fail(error, "trailing bytes after message");
        return true;
    }
    if (code == msg::kScreenSaver)
        return requirePayloadSize(payload, 1, error);
    if (code == msg::kIncompatible)
        return requirePayloadSize(payload, 4, error);

    return fail(error, "unknown message code: " + std::string(code));
}

bool validHelloName(const std::string &name)
{
    return name.size() <= kMaxHelloLength;
}

} // namespace mesh
} // namespace share
} // namespace coop
