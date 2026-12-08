// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "protocol_codec.h"

#include <cstring>
#include <utility>

namespace coop {
namespace share {
namespace mesh {

namespace {

bool errorOut(std::string *error, std::string message)
{
    if (error)
        *error = std::move(message);
    return false;
}

bool readerError(const Reader &reader, std::string *error)
{
    return errorOut(error, reader.error().empty() ? "malformed message" : reader.error());
}

uint16_t toWire(int16_t value)
{
    return static_cast<uint16_t>(value);
}

int16_t fromWire(uint16_t value)
{
    return static_cast<int16_t>(value);
}

bool decodeExact(std::string_view data, std::string_view code, Reader &reader,
                 std::string *error)
{
    // `data` is the whole frame; decoding tolerates trailing bytes just like
    // the legacy ProtocolUtil, which leaves them for the next message.
    (void)data;
    if (!reader.expect(code))
        return readerError(reader, error);
    return true;
}

} // namespace

bool Writer::fail(std::string message)
{
    if (ok_) {
        ok_ = false;
        error_ = std::move(message);
    }
    return false;
}

bool Writer::writeU8(uint8_t value)
{
    if (!ok_)
        return false;
    return writeRaw(std::string_view(reinterpret_cast<const char *>(&value), 1));
}

bool Writer::writeU16(uint16_t value)
{
    if (!ok_)
        return false;
    const char bytes[2] = {
        static_cast<char>((value >> 8) & 0xff),
        static_cast<char>(value & 0xff),
    };
    return writeRaw(std::string_view(bytes, sizeof(bytes)));
}

bool Writer::writeU32(uint32_t value)
{
    if (!ok_)
        return false;
    const char bytes[4] = {
        static_cast<char>((value >> 24) & 0xff),
        static_cast<char>((value >> 16) & 0xff),
        static_cast<char>((value >> 8) & 0xff),
        static_cast<char>(value & 0xff),
    };
    return writeRaw(std::string_view(bytes, sizeof(bytes)));
}

bool Writer::writeRaw(std::string_view bytes)
{
    if (!ok_)
        return false;
    if (bytes.size() > kMaxMessageLength - data_.size())
        return fail("message exceeds maximum length");
    data_.append(bytes.data(), bytes.size());
    return true;
}

bool Writer::writeCode(std::string_view code)
{
    if (code.size() != 4)
        return fail("message code must be four bytes");
    return writeRaw(code);
}

bool Writer::writeString(std::string_view value)
{
    if (!ok_)
        return false;
    if (value.size() > kMaxStringLength)
        return fail("string exceeds maximum length");
    return writeU32(static_cast<uint32_t>(value.size())) && writeRaw(value);
}

bool Writer::writeListU32(const std::vector<uint32_t> &values)
{
    if (!ok_)
        return false;
    if (values.size() > kMaxListLength)
        return fail("list exceeds maximum length");
    if (!writeU32(static_cast<uint32_t>(values.size())))
        return false;
    for (uint32_t value : values) {
        if (!writeU32(value))
            return false;
    }
    return true;
}

std::string Writer::take()
{
    std::string result = std::move(data_);
    data_.clear();
    return result;
}

Reader::Reader(std::string_view data)
    : data_(data)
{
    if (data.size() > kMaxMessageLength)
        fail("message exceeds maximum length");
}

bool Reader::fail(std::string message)
{
    if (ok_) {
        ok_ = false;
        error_ = std::move(message);
    }
    return false;
}

bool Reader::readU8(uint8_t &value)
{
    if (!ok_)
        return false;
    if (pos_ + 1 > data_.size())
        return fail("truncated message");
    value = static_cast<uint8_t>(data_[pos_]);
    ++pos_;
    return true;
}

bool Reader::readU16(uint16_t &value)
{
    if (!ok_)
        return false;
    if (pos_ + 2 > data_.size())
        return fail("truncated message");
    value = static_cast<uint16_t>((static_cast<uint16_t>(static_cast<uint8_t>(data_[pos_])) << 8)
                                  | static_cast<uint8_t>(data_[pos_ + 1]));
    pos_ += 2;
    return true;
}

bool Reader::readU32(uint32_t &value)
{
    if (!ok_)
        return false;
    if (pos_ + 4 > data_.size())
        return fail("truncated message");
    value = (static_cast<uint32_t>(static_cast<uint8_t>(data_[pos_])) << 24)
            | (static_cast<uint32_t>(static_cast<uint8_t>(data_[pos_ + 1])) << 16)
            | (static_cast<uint32_t>(static_cast<uint8_t>(data_[pos_ + 2])) << 8)
            | static_cast<uint32_t>(static_cast<uint8_t>(data_[pos_ + 3]));
    pos_ += 4;
    return true;
}

bool Reader::readRaw(char *dst, std::size_t size)
{
    if (!ok_)
        return false;
    if (size > data_.size() - pos_)
        return fail("truncated message");
    if (size != 0)
        std::memcpy(dst, data_.data() + pos_, size);
    pos_ += size;
    return true;
}

bool Reader::readString(std::string &value)
{
    uint32_t size = 0;
    if (!readU32(size))
        return false;
    if (size > kMaxStringLength)
        return fail("string exceeds maximum length");
    if (size > data_.size() - pos_)
        return fail("truncated string");
    value.assign(data_.data() + pos_, size);
    pos_ += size;
    return true;
}

bool Reader::readListU32(std::vector<uint32_t> &values)
{
    uint32_t count = 0;
    if (!readU32(count))
        return false;
    if (count > kMaxListLength)
        return fail("list exceeds maximum length");
    if (static_cast<uint64_t>(count) * 4 > data_.size() - pos_)
        return fail("truncated list");
    values.clear();
    values.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t value = 0;
        if (!readU32(value))
            return false;
        values.push_back(value);
    }
    return true;
}

bool Reader::expect(std::string_view bytes)
{
    if (!ok_)
        return false;
    if (bytes.size() > data_.size() - pos_)
        return fail("truncated message");
    if (std::memcmp(data_.data() + pos_, bytes.data(), bytes.size()) != 0)
        return fail("unexpected message code");
    pos_ += bytes.size();
    return true;
}

bool Reader::readCode(std::string_view &code)
{
    if (!ok_)
        return false;
    if (4 > data_.size() - pos_)
        return fail("truncated message code");
    code = data_.substr(pos_, 4);
    pos_ += 4;
    return true;
}

std::string encodeHello(const Hello &hello)
{
    Writer writer;
    writer.writeRaw(msg::kHelloPrefix);
    writer.writeU16(hello.major);
    writer.writeU16(hello.minor);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeHello(std::string_view data, Hello &hello, std::string *error)
{
    Reader reader(data);
    if (!reader.expect(msg::kHelloPrefix))
        return readerError(reader, error);
    if (!reader.readU16(hello.major) || !reader.readU16(hello.minor))
        return readerError(reader, error);
    if (!reader.atEnd())
        return errorOut(error, "trailing bytes after hello");
    return true;
}

std::string encodeHelloBack(const HelloBack &hello)
{
    // "Barrier" (7) + major (2) + minor (2) + string length (4) + name.
    if (hello.name.size() + 15 > kMaxHelloLength)
        return std::string();
    Writer writer;
    writer.writeRaw(msg::kHelloPrefix);
    writer.writeU16(hello.major);
    writer.writeU16(hello.minor);
    writer.writeString(hello.name);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeHelloBack(std::string_view data, HelloBack &hello, std::string *error)
{
    if (data.size() > kMaxHelloLength)
        return errorOut(error, "hello reply too long");
    Reader reader(data);
    if (!reader.expect(msg::kHelloPrefix))
        return readerError(reader, error);
    if (!reader.readU16(hello.major) || !reader.readU16(hello.minor)
        || !reader.readString(hello.name))
        return readerError(reader, error);
    if (!reader.atEnd())
        return errorOut(error, "trailing bytes after hello reply");
    return true;
}

std::string encodeEnter(const EnterInfo &info)
{
    Writer writer;
    writer.writeCode(msg::kEnter);
    writer.writeU16(toWire(info.x));
    writer.writeU16(toWire(info.y));
    writer.writeU32(info.sequence);
    writer.writeU16(info.mask);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeEnter(std::string_view data, EnterInfo &info, std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kEnter, reader, error))
        return false;
    uint16_t x = 0;
    uint16_t y = 0;
    uint16_t mask = 0;
    if (!reader.readU16(x) || !reader.readU16(y) || !reader.readU32(info.sequence)
        || !reader.readU16(mask))
        return readerError(reader, error);
    info.x = fromWire(x);
    info.y = fromWire(y);
    info.mask = mask;
    return true;
}

std::string encodeKeyDown(const KeyInfo &info)
{
    Writer writer;
    writer.writeCode(msg::kKeyDown);
    writer.writeU16(info.key);
    writer.writeU16(info.mask);
    writer.writeU16(info.button);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeKeyDown(std::string_view data, KeyInfo &info, std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kKeyDown, reader, error))
        return false;
    if (!reader.readU16(info.key) || !reader.readU16(info.mask) || !reader.readU16(info.button))
        return readerError(reader, error);
    return true;
}

std::string encodeKeyUp(const KeyInfo &info)
{
    Writer writer;
    writer.writeCode(msg::kKeyUp);
    writer.writeU16(info.key);
    writer.writeU16(info.mask);
    writer.writeU16(info.button);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeKeyUp(std::string_view data, KeyInfo &info, std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kKeyUp, reader, error))
        return false;
    if (!reader.readU16(info.key) || !reader.readU16(info.mask) || !reader.readU16(info.button))
        return readerError(reader, error);
    return true;
}

std::string encodeKeyRepeat(const KeyRepeatInfo &info)
{
    Writer writer;
    writer.writeCode(msg::kKeyRepeat);
    writer.writeU16(info.key);
    writer.writeU16(info.mask);
    writer.writeU16(info.count);
    writer.writeU16(info.button);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeKeyRepeat(std::string_view data, KeyRepeatInfo &info, std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kKeyRepeat, reader, error))
        return false;
    if (!reader.readU16(info.key) || !reader.readU16(info.mask) || !reader.readU16(info.count)
        || !reader.readU16(info.button))
        return readerError(reader, error);
    return true;
}

std::string encodeMouseMove(const Position &position)
{
    Writer writer;
    writer.writeCode(msg::kMouseMove);
    writer.writeU16(toWire(position.x));
    writer.writeU16(toWire(position.y));
    return writer.ok() ? writer.take() : std::string();
}

bool decodeMouseMove(std::string_view data, Position &position, std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kMouseMove, reader, error))
        return false;
    uint16_t x = 0;
    uint16_t y = 0;
    if (!reader.readU16(x) || !reader.readU16(y))
        return readerError(reader, error);
    position.x = fromWire(x);
    position.y = fromWire(y);
    return true;
}

std::string encodeMouseRelMove(const WheelDelta &delta)
{
    Writer writer;
    writer.writeCode(msg::kMouseRelMove);
    writer.writeU16(toWire(delta.dx));
    writer.writeU16(toWire(delta.dy));
    return writer.ok() ? writer.take() : std::string();
}

bool decodeMouseRelMove(std::string_view data, WheelDelta &delta, std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kMouseRelMove, reader, error))
        return false;
    uint16_t dx = 0;
    uint16_t dy = 0;
    if (!reader.readU16(dx) || !reader.readU16(dy))
        return readerError(reader, error);
    delta.dx = fromWire(dx);
    delta.dy = fromWire(dy);
    return true;
}

std::string encodeMouseWheel(const WheelDelta &delta)
{
    Writer writer;
    writer.writeCode(msg::kMouseWheel);
    writer.writeU16(toWire(delta.dx));
    writer.writeU16(toWire(delta.dy));
    return writer.ok() ? writer.take() : std::string();
}

bool decodeMouseWheel(std::string_view data, WheelDelta &delta, std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kMouseWheel, reader, error))
        return false;
    uint16_t dx = 0;
    uint16_t dy = 0;
    if (!reader.readU16(dx) || !reader.readU16(dy))
        return readerError(reader, error);
    delta.dx = fromWire(dx);
    delta.dy = fromWire(dy);
    return true;
}

std::string encodeMouseButton(std::string_view code, uint8_t button)
{
    Writer writer;
    writer.writeCode(code);
    writer.writeU8(button);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeMouseButton(std::string_view code, std::string_view data, uint8_t &button,
                       std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, code, reader, error))
        return false;
    if (!reader.readU8(button))
        return readerError(reader, error);
    return true;
}

std::string encodeClipboardAnnounce(const ClipboardAnnounce &announce)
{
    Writer writer;
    writer.writeCode(msg::kClipboardAnnounce);
    writer.writeU8(announce.id);
    writer.writeU32(announce.sequence);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeClipboardAnnounce(std::string_view data, ClipboardAnnounce &announce,
                             std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kClipboardAnnounce, reader, error))
        return false;
    if (!reader.readU8(announce.id) || !reader.readU32(announce.sequence))
        return readerError(reader, error);
    return true;
}

std::string encodeClipboardData(const ClipboardPacket &packet)
{
    Writer writer;
    writer.writeCode(msg::kClipboardData);
    writer.writeU8(packet.id);
    writer.writeU32(packet.sequence);
    writer.writeU8(packet.mark);
    writer.writeString(packet.data);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeClipboardData(std::string_view data, ClipboardPacket &packet,
                         std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kClipboardData, reader, error))
        return false;
    if (!reader.readU8(packet.id) || !reader.readU32(packet.sequence)
        || !reader.readU8(packet.mark) || !reader.readString(packet.data))
        return readerError(reader, error);
    return true;
}

std::string encodeScreenInfo(const ScreenInfo &info)
{
    Writer writer;
    writer.writeCode(msg::kInfo);
    writer.writeU16(toWire(info.x));
    writer.writeU16(toWire(info.y));
    writer.writeU16(toWire(info.w));
    writer.writeU16(toWire(info.h));
    writer.writeU16(toWire(info.zone));
    writer.writeU16(toWire(info.mouseX));
    writer.writeU16(toWire(info.mouseY));
    return writer.ok() ? writer.take() : std::string();
}

bool decodeScreenInfo(std::string_view data, ScreenInfo &info, std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kInfo, reader, error))
        return false;
    uint16_t values[7] = {};
    for (uint16_t &value : values) {
        if (!reader.readU16(value))
            return readerError(reader, error);
    }
    info.x = fromWire(values[0]);
    info.y = fromWire(values[1]);
    info.w = fromWire(values[2]);
    info.h = fromWire(values[3]);
    info.zone = fromWire(values[4]);
    info.mouseX = fromWire(values[5]);
    info.mouseY = fromWire(values[6]);
    return true;
}

std::string encodeSetOptions(const std::vector<uint32_t> &options)
{
    Writer writer;
    writer.writeCode(msg::kSetOptions);
    writer.writeListU32(options);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeSetOptions(std::string_view data, std::vector<uint32_t> &options,
                      std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kSetOptions, reader, error))
        return false;
    if (!reader.readListU32(options))
        return readerError(reader, error);
    return true;
}

std::string encodeFileTransfer(const FileTransferPacket &packet)
{
    Writer writer;
    writer.writeCode(msg::kFileTransfer);
    writer.writeU8(packet.mark);
    writer.writeString(packet.data);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeFileTransfer(std::string_view data, FileTransferPacket &packet,
                        std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kFileTransfer, reader, error))
        return false;
    if (!reader.readU8(packet.mark) || !reader.readString(packet.data))
        return readerError(reader, error);
    return true;
}

std::string encodeDragInfo(const DragInfoPacket &packet)
{
    Writer writer;
    writer.writeCode(msg::kDragInfo);
    writer.writeU16(packet.count);
    writer.writeString(packet.data);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeDragInfo(std::string_view data, DragInfoPacket &packet, std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kDragInfo, reader, error))
        return false;
    if (!reader.readU16(packet.count) || !reader.readString(packet.data))
        return readerError(reader, error);
    return true;
}

std::string encodeScreenSaver(uint8_t state)
{
    Writer writer;
    writer.writeCode(msg::kScreenSaver);
    writer.writeU8(state);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeScreenSaver(std::string_view data, uint8_t &state, std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kScreenSaver, reader, error))
        return false;
    if (!reader.readU8(state))
        return readerError(reader, error);
    return true;
}

std::string encodeVersionError(const VersionError &version)
{
    Writer writer;
    writer.writeCode(msg::kIncompatible);
    writer.writeU16(version.major);
    writer.writeU16(version.minor);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeVersionError(std::string_view data, VersionError &version, std::string *error)
{
    Reader reader(data);
    if (!decodeExact(data, msg::kIncompatible, reader, error))
        return false;
    if (!reader.readU16(version.major) || !reader.readU16(version.minor))
        return readerError(reader, error);
    return true;
}

std::string encodeSimpleMessage(std::string_view code)
{
    Writer writer;
    writer.writeCode(code);
    return writer.ok() ? writer.take() : std::string();
}

bool decodeSimpleMessage(std::string_view data, std::string_view code, std::string *error)
{
    if (code.size() != 4)
        return errorOut(error, "message code must be four bytes");
    if (data.size() != 4 || data != code)
        return errorOut(error, "unexpected simple message");
    return true;
}

} // namespace mesh
} // namespace share
} // namespace coop
