// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace coop {
namespace share {
namespace mesh {

// Legacy wire protocol version understood by this implementation.
// Only the latest protocol used by Barrier 2.4 is supported; older
// versions are rejected during the handshake.
inline constexpr uint16_t kProtocolMajorVersion = 1;
inline constexpr uint16_t kProtocolMinorVersion = 6;

inline constexpr uint16_t kDefaultPort = 24802;

// Handshake limits (must match the legacy protocol's kMaxHelloLength).
inline constexpr uint32_t kMaxHelloLength = 1024;

// Frame limits (must match the legacy protocol's PROTOCOL_MAX_* constants).
inline constexpr uint32_t kMaxMessageLength = 4u * 1024u * 1024u;
inline constexpr uint32_t kMaxListLength = 1024u * 1024u;
inline constexpr uint32_t kMaxStringLength = 1024u * 1024u;

// Keepalive policy (seconds between messages, missed messages until death).
inline constexpr double kKeepAliveRate = 3.0;
inline constexpr double kKeepAlivesUntilDeath = 3.0;

// Human-readable protocol tag used in logs.
const char *protocolVersionTag() noexcept;

// Message codes. These are sent as four ASCII bytes; the handshake uses
// the literal prefix "Barrier" followed by two 16-bit big-endian integers.
namespace msg {
inline constexpr std::string_view kHelloPrefix = "Barrier";
inline constexpr std::string_view kNoop = "CNOP";
inline constexpr std::string_view kClose = "CBYE";
inline constexpr std::string_view kEnter = "CINN";
inline constexpr std::string_view kLeave = "COUT";
inline constexpr std::string_view kClipboardAnnounce = "CCLP";
inline constexpr std::string_view kScreenSaver = "CSEC";
inline constexpr std::string_view kResetOptions = "CROP";
inline constexpr std::string_view kInfoAck = "CIAK";
inline constexpr std::string_view kKeepAlive = "CALV";
inline constexpr std::string_view kKeyDown = "DKDN";
inline constexpr std::string_view kKeyRepeat = "DKRP";
inline constexpr std::string_view kKeyUp = "DKUP";
inline constexpr std::string_view kMouseDown = "DMDN";
inline constexpr std::string_view kMouseUp = "DMUP";
inline constexpr std::string_view kMouseMove = "DMMV";
inline constexpr std::string_view kMouseRelMove = "DMRM";
inline constexpr std::string_view kMouseWheel = "DMWM";
inline constexpr std::string_view kClipboardData = "DCLP";
inline constexpr std::string_view kInfo = "DINF";
inline constexpr std::string_view kSetOptions = "DSOP";
inline constexpr std::string_view kFileTransfer = "DFTR";
inline constexpr std::string_view kDragInfo = "DDRG";
inline constexpr std::string_view kQueryInfo = "QINF";
inline constexpr std::string_view kIncompatible = "EICV";
inline constexpr std::string_view kBusy = "EBSY";
inline constexpr std::string_view kUnknown = "EUNK";
inline constexpr std::string_view kBad = "EBAD";
} // namespace msg

// Clipboard identifiers (must stay sequential starting at zero).
enum class ClipboardId : uint8_t {
    Clipboard = 0,
    Selection = 1,
};

// Clipboard stream chunk markers.
enum class ClipboardMark : uint8_t {
    Start = 1,
    Data = 2,
    End = 3,
};

// File transfer markers (parsed and discarded; business transfer is DTP2).
enum class FileTransferMark : uint8_t {
    Start = 1,
    Chunk = 2,
    End = 3,
};

// Handshake payloads.
struct Hello {
    uint16_t major = kProtocolMajorVersion;
    uint16_t minor = kProtocolMinorVersion;
};

struct HelloBack {
    uint16_t major = kProtocolMajorVersion;
    uint16_t minor = kProtocolMinorVersion;
    std::string name;
};

// CINN: screen entry (x, y, sequence, modifier mask).
struct EnterInfo {
    int16_t x = 0;
    int16_t y = 0;
    uint32_t sequence = 0;
    uint16_t mask = 0;
};

// DKDN / DKUP: key id, modifier mask, physical button.
struct KeyInfo {
    uint16_t key = 0;
    uint16_t mask = 0;
    uint16_t button = 0;
};

// DKRP: key repeat (key, mask, count, physical button).
struct KeyRepeatInfo {
    uint16_t key = 0;
    uint16_t mask = 0;
    uint16_t count = 0;
    uint16_t button = 0;
};

// DMMV / DMRM: absolute position or relative delta.
struct Position {
    int16_t x = 0;
    int16_t y = 0;
};

// DMWM: wheel delta in detents.
struct WheelDelta {
    int16_t dx = 0;
    int16_t dy = 0;
};

// CCLP: clipboard availability announcement.
struct ClipboardAnnounce {
    uint8_t id = 0;
    uint32_t sequence = 0;
};

// DCLP: one clipboard stream packet (metadata + payload).
struct ClipboardPacket {
    uint8_t id = 0;
    uint32_t sequence = 0;
    uint8_t mark = 0;
    std::string data;
};

// DINF: client screen geometry and cursor position (all 16-bit on the wire).
struct ScreenInfo {
    int16_t x = 0;
    int16_t y = 0;
    int16_t w = 0;
    int16_t h = 0;
    int16_t zone = 0;
    int16_t mouseX = 0;
    int16_t mouseY = 0;
};

// DFTR: file transfer packet (payload is intentionally discarded).
struct FileTransferPacket {
    uint8_t mark = 0;
    std::string data;
};

// DDRG: drag information packet (payload is intentionally discarded).
struct DragInfoPacket {
    uint16_t count = 0;
    std::string data;
};

// EICV: protocol version rejection.
struct VersionError {
    uint16_t major = 0;
    uint16_t minor = 0;
};

} // namespace mesh
} // namespace share
} // namespace coop
