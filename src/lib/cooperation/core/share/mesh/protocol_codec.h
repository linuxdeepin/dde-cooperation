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

// The legacy ProtocolUtil uses fixed-width big-endian integers and
// length-prefixed strings. Writer/Reader implement the same framing without
// exceptions so callers can fail closed on malformed input.
class Writer {
public:
    Writer() = default;

    bool writeU8(uint8_t value);
    bool writeU16(uint16_t value);
    bool writeU32(uint32_t value);
    bool writeRaw(std::string_view bytes);
    bool writeCode(std::string_view code);
    bool writeString(std::string_view value);
    bool writeListU32(const std::vector<uint32_t> &values);

    bool ok() const { return ok_; }
    const std::string &error() const { return error_; }
    const std::string &bytes() const { return data_; }
    std::string take();
    std::size_t size() const { return data_.size(); }

private:
    bool fail(std::string message);

    std::string data_;
    std::string error_;
    bool ok_ = true;
};

class Reader {
public:
    explicit Reader(std::string_view data);

    bool readU8(uint8_t &value);
    bool readU16(uint16_t &value);
    bool readU32(uint32_t &value);
    bool readRaw(char *dst, std::size_t size);
    bool readString(std::string &value);
    bool readListU32(std::vector<uint32_t> &values);
    bool expect(std::string_view bytes);
    bool readCode(std::string_view &code);

    bool ok() const { return ok_; }
    const std::string &error() const { return error_; }
    std::size_t remaining() const { return data_.size() - pos_; }
    std::size_t position() const { return pos_; }
    bool atEnd() const { return pos_ == data_.size(); }

private:
    bool fail(std::string message);

    std::string_view data_;
    std::size_t pos_ = 0;
    std::string error_;
    bool ok_ = true;
};

// Handshake. encodeHello() produces "Barrier" + major/minor (16-bit BE each).
std::string encodeHello(const Hello &hello);
bool decodeHello(std::string_view data, Hello &hello, std::string *error = nullptr);

std::string encodeHelloBack(const HelloBack &hello);
bool decodeHelloBack(std::string_view data, HelloBack &hello, std::string *error = nullptr);

// Message encoders/decoders. Each full message starts with its four-byte code.
std::string encodeEnter(const EnterInfo &info);
bool decodeEnter(std::string_view data, EnterInfo &info, std::string *error = nullptr);

std::string encodeKeyDown(const KeyInfo &info);
bool decodeKeyDown(std::string_view data, KeyInfo &info, std::string *error = nullptr);
std::string encodeKeyUp(const KeyInfo &info);
bool decodeKeyUp(std::string_view data, KeyInfo &info, std::string *error = nullptr);
std::string encodeKeyRepeat(const KeyRepeatInfo &info);
bool decodeKeyRepeat(std::string_view data, KeyRepeatInfo &info, std::string *error = nullptr);

std::string encodeMouseMove(const Position &position);
bool decodeMouseMove(std::string_view data, Position &position, std::string *error = nullptr);
std::string encodeMouseRelMove(const WheelDelta &delta);
bool decodeMouseRelMove(std::string_view data, WheelDelta &delta, std::string *error = nullptr);
std::string encodeMouseWheel(const WheelDelta &delta);
bool decodeMouseWheel(std::string_view data, WheelDelta &delta, std::string *error = nullptr);
std::string encodeMouseButton(std::string_view code, uint8_t button);
bool decodeMouseButton(std::string_view code, std::string_view data, uint8_t &button,
                       std::string *error = nullptr);

std::string encodeClipboardAnnounce(const ClipboardAnnounce &announce);
bool decodeClipboardAnnounce(std::string_view data, ClipboardAnnounce &announce,
                             std::string *error = nullptr);

std::string encodeClipboardData(const ClipboardPacket &packet);
bool decodeClipboardData(std::string_view data, ClipboardPacket &packet,
                         std::string *error = nullptr);

std::string encodeScreenInfo(const ScreenInfo &info);
bool decodeScreenInfo(std::string_view data, ScreenInfo &info, std::string *error = nullptr);

std::string encodeSetOptions(const std::vector<uint32_t> &options);
bool decodeSetOptions(std::string_view data, std::vector<uint32_t> &options,
                      std::string *error = nullptr);

std::string encodeFileTransfer(const FileTransferPacket &packet);
bool decodeFileTransfer(std::string_view data, FileTransferPacket &packet,
                        std::string *error = nullptr);

std::string encodeDragInfo(const DragInfoPacket &packet);
bool decodeDragInfo(std::string_view data, DragInfoPacket &packet,
                    std::string *error = nullptr);

std::string encodeScreenSaver(uint8_t state);
bool decodeScreenSaver(std::string_view data, uint8_t &state, std::string *error = nullptr);

std::string encodeVersionError(const VersionError &version);
bool decodeVersionError(std::string_view data, VersionError &version,
                        std::string *error = nullptr);

// Messages with no payload (CNOP, CBYE, COUT, CROP, CIAK, CALV, QINF, EBSY,
// EUNK, EBAD). The code is written verbatim and must be four bytes.
std::string encodeSimpleMessage(std::string_view code);
bool decodeSimpleMessage(std::string_view data, std::string_view code,
                         std::string *error = nullptr);

} // namespace mesh
} // namespace share
} // namespace coop
