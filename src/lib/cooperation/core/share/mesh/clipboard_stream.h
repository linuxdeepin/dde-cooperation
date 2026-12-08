// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "protocol_types.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace coop {
namespace share {
namespace mesh {

inline constexpr std::size_t kClipboardChunkSize = 32u * 1024u;

// Split marshalled clipboard data into Protocol 1.6 stream packets:
// start (decimal total size) + 32 KiB data chunks + end.
std::vector<ClipboardPacket> chunkClipboardData(std::string_view data, ClipboardId id,
                                                uint32_t sequence,
                                                std::size_t chunkSize = kClipboardChunkSize);

// Reassembles the packets produced above. Stateful because the protocol
// interleaves clipboard packets with normal input messages.
class ClipboardAccumulator {
public:
    void reset();

    // Returns false and sets `error` on malformed/oversized streams.
    // On the end packet `completed` receives the payload and `finished` is true.
    bool feed(const ClipboardPacket &packet, std::string *completed, bool *finished,
              std::string *error);

    bool started() const { return started_; }
    bool finished() const { return finished_; }
    std::size_t expectedSize() const { return expected_; }
    std::size_t receivedSize() const { return buffer_.size(); }

private:
    bool fail(std::string *error, const std::string &message);

    bool started_ = false;
    bool finished_ = false;
    uint8_t id_ = 0;
    uint32_t sequence_ = 0;
    std::size_t expected_ = 0;
    std::string buffer_;
};

} // namespace mesh
} // namespace share
} // namespace coop
