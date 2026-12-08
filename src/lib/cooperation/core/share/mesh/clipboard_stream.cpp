// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "clipboard_stream.h"
#include "clipboard_codec.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <utility>

namespace coop {
namespace share {
namespace mesh {

namespace {

bool parseSize(const std::string &text, std::size_t &size)
{
    if (text.empty())
        return false;
    errno = 0;
    char *end = nullptr;
    const unsigned long long value = std::strtoull(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0')
        return false;
    if (value > kMaxClipboardSize)
        return false;
    size = static_cast<std::size_t>(value);
    return true;
}

bool errorOut(std::string *error, std::string message)
{
    if (error)
        *error = std::move(message);
    return false;
}

} // namespace

std::vector<ClipboardPacket> chunkClipboardData(std::string_view data, ClipboardId id,
                                                uint32_t sequence, std::size_t chunkSize)
{
    if (chunkSize == 0)
        chunkSize = kClipboardChunkSize;

    std::vector<ClipboardPacket> packets;
    packets.reserve(data.size() / chunkSize + 2);

    ClipboardPacket start;
    start.id = static_cast<uint8_t>(id);
    start.sequence = sequence;
    start.mark = static_cast<uint8_t>(ClipboardMark::Start);
    start.data = std::to_string(data.size());
    packets.push_back(std::move(start));

    std::size_t offset = 0;
    while (offset < data.size()) {
        const std::size_t size = std::min(chunkSize, data.size() - offset);
        ClipboardPacket chunk;
        chunk.id = static_cast<uint8_t>(id);
        chunk.sequence = sequence;
        chunk.mark = static_cast<uint8_t>(ClipboardMark::Data);
        chunk.data.assign(data.substr(offset, size));
        packets.push_back(std::move(chunk));
        offset += size;
    }

    ClipboardPacket end;
    end.id = static_cast<uint8_t>(id);
    end.sequence = sequence;
    end.mark = static_cast<uint8_t>(ClipboardMark::End);
    packets.push_back(std::move(end));

    return packets;
}

void ClipboardAccumulator::reset()
{
    started_ = false;
    finished_ = false;
    id_ = 0;
    sequence_ = 0;
    expected_ = 0;
    buffer_.clear();
}

bool ClipboardAccumulator::fail(std::string *error, const std::string &message)
{
    errorOut(error, message);
    reset();
    return false;
}

bool ClipboardAccumulator::feed(const ClipboardPacket &packet, std::string *completed,
                                bool *finished, std::string *error)
{
    if (finished_)
        return fail(error, "clipboard stream already finished");
    if (packet.id >= 2)
        return fail(error, "invalid clipboard id");

    const auto mark = static_cast<ClipboardMark>(packet.mark);
    if (mark == ClipboardMark::Start) {
        if (started_)
            return fail(error, "duplicate clipboard start packet");
        std::size_t expected = 0;
        if (!parseSize(packet.data, expected))
            return fail(error, "invalid clipboard size");
        started_ = true;
        id_ = packet.id;
        sequence_ = packet.sequence;
        expected_ = expected;
        buffer_.clear();
        buffer_.reserve(expected);
        if (finished)
            *finished = false;
        return true;
    }

    if (!started_)
        return fail(error, "clipboard packet before start");
    if (packet.id != id_ || packet.sequence != sequence_)
        return fail(error, "clipboard id/sequence changed mid-stream");

    if (mark == ClipboardMark::Data) {
        if (packet.data.size() > expected_ - buffer_.size())
            return fail(error, "clipboard data exceeds the declared size");
        buffer_.append(packet.data);
        if (finished)
            *finished = false;
        return true;
    }

    if (mark == ClipboardMark::End) {
        if (!packet.data.empty())
            return fail(error, "clipboard end packet carries data");
        if (buffer_.size() != expected_)
            return fail(error, "clipboard size mismatch");
        finished_ = true;
        if (completed)
            *completed = buffer_;
        if (finished)
            *finished = true;
        return true;
    }

    return fail(error, "unknown clipboard mark");
}

} // namespace mesh
} // namespace share
} // namespace coop
