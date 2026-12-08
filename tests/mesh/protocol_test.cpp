// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "lib/cooperation/core/share/mesh/protocol_codec.h"

#include <string>
#include <vector>

using namespace coop::share::mesh;

namespace {

std::string bytes(std::initializer_list<unsigned char> values)
{
    std::string result;
    for (unsigned char value : values)
        result.push_back(static_cast<char>(value));
    return result;
}

} // namespace

TEST(ProtocolWriterTest, WritesFixedWidthBigEndianIntegers)
{
    Writer writer;
    ASSERT_TRUE(writer.writeU8(0x12));
    ASSERT_TRUE(writer.writeU16(0x3456));
    ASSERT_TRUE(writer.writeU32(0x789abcde));
    EXPECT_EQ(writer.bytes(), bytes({0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde}));
}

TEST(ProtocolWriterTest, WritesLengthPrefixedString)
{
    Writer writer;
    ASSERT_TRUE(writer.writeString("abc"));
    EXPECT_EQ(writer.bytes(), bytes({0x00, 0x00, 0x00, 0x03, 'a', 'b', 'c'}));
}

TEST(ProtocolWriterTest, RejectsOversizedString)
{
    Writer writer;
    std::string tooLong(kMaxStringLength + 1, 'x');
    EXPECT_FALSE(writer.writeString(tooLong));
    EXPECT_FALSE(writer.ok());
}

TEST(ProtocolWriterTest, RejectsNonFourByteCode)
{
    Writer writer;
    EXPECT_FALSE(writer.writeCode("ABC"));
    EXPECT_FALSE(writer.ok());
}

TEST(ProtocolReaderTest, ReadsPrimitives)
{
    const std::string data = bytes({0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde});
    Reader reader(data);

    uint8_t u8 = 0;
    uint16_t u16 = 0;
    uint32_t u32 = 0;
    ASSERT_TRUE(reader.readU8(u8));
    ASSERT_TRUE(reader.readU16(u16));
    ASSERT_TRUE(reader.readU32(u32));
    EXPECT_EQ(u8, 0x12);
    EXPECT_EQ(u16, 0x3456);
    EXPECT_EQ(u32, 0x789abcde);
    EXPECT_TRUE(reader.atEnd());
}

TEST(ProtocolReaderTest, ReadsLengthPrefixedString)
{
    const std::string data = bytes({0x00, 0x00, 0x00, 0x02, 0x00, 'z'});
    Reader reader(data);
    std::string value;
    ASSERT_TRUE(reader.readString(value));
    EXPECT_EQ(value, std::string("\0z", 2));
    EXPECT_TRUE(reader.atEnd());
}

TEST(ProtocolReaderTest, RejectsTruncatedInput)
{
    Reader reader(bytes({0x01, 0x02}));
    uint32_t value = 0;
    EXPECT_FALSE(reader.readU32(value));
    EXPECT_FALSE(reader.ok());
}

TEST(ProtocolReaderTest, RejectsOversizedString)
{
    // Length 1 MiB + 1, without payload: rejected before allocation.
    Reader reader(bytes({0x00, 0x10, 0x00, 0x01}));
    std::string value;
    EXPECT_FALSE(reader.readString(value));
    EXPECT_FALSE(reader.ok());
}

TEST(ProtocolHelloTest, EncodesBarrierPrefixAndVersions)
{
    const std::string data = encodeHello({1, 6});
    EXPECT_EQ(data, std::string("Barrier") + bytes({0x00, 0x01, 0x00, 0x06}));
}

TEST(ProtocolHelloTest, DecodesHello)
{
    Hello hello;
    std::string error;
    ASSERT_TRUE(decodeHello(encodeHello({1, 6}), hello, &error)) << error;
    EXPECT_EQ(hello.major, 1);
    EXPECT_EQ(hello.minor, 6);
}

TEST(ProtocolHelloTest, RejectsBadOrTruncatedHello)
{
    Hello hello;
    std::string error;
    EXPECT_FALSE(decodeHello("NotBarrier\0\1\0\6", hello, &error));
    EXPECT_FALSE(error.empty());

    EXPECT_FALSE(decodeHello(std::string("Barrier") + bytes({0x00, 0x01}), hello, &error));
    EXPECT_FALSE(error.empty());
}

TEST(ProtocolHelloTest, DecodesHelloBackWithName)
{
    HelloBack hello {1, 6, "10.0.0.5"};
    const std::string data = encodeHelloBack(hello);
    ASSERT_FALSE(data.empty());

    HelloBack decoded;
    std::string error;
    ASSERT_TRUE(decodeHelloBack(data, decoded, &error)) << error;
    EXPECT_EQ(decoded.major, 1);
    EXPECT_EQ(decoded.minor, 6);
    EXPECT_EQ(decoded.name, "10.0.0.5");
}

TEST(ProtocolHelloTest, RejectsOversizedHelloBack)
{
    HelloBack hello {1, 6, std::string(kMaxHelloLength, 'n')};
    EXPECT_TRUE(encodeHelloBack(hello).empty());

    const std::string oversized(kMaxHelloLength + 1, 'x');
    HelloBack decoded;
    std::string error;
    EXPECT_FALSE(decodeHelloBack(oversized, decoded, &error));
    EXPECT_FALSE(error.empty());
}

TEST(ProtocolEnterTest, RoundTripsSignedCoordinatesAndSequence)
{
    EnterInfo info;
    info.x = -1;
    info.y = 1234;
    info.sequence = 0xdeadbeef;
    info.mask = 0x0012;

    const std::string data = encodeEnter(info);
    ASSERT_EQ(data.size(), 14u);
    EXPECT_EQ(data.substr(0, 4), msg::kEnter);

    EnterInfo decoded;
    std::string error;
    ASSERT_TRUE(decodeEnter(data, decoded, &error)) << error;
    EXPECT_EQ(decoded.x, -1);
    EXPECT_EQ(decoded.y, 1234);
    EXPECT_EQ(decoded.sequence, 0xdeadbeef);
    EXPECT_EQ(decoded.mask, 0x0012);
}

TEST(ProtocolKeyTest, RoundTripsKeyDownUpAndRepeat)
{
    const KeyInfo key {0x0061, 0x0002, 0x0026};
    KeyInfo decodedKey;
    std::string error;

    ASSERT_TRUE(decodeKeyDown(encodeKeyDown(key), decodedKey, &error)) << error;
    EXPECT_EQ(decodedKey.key, key.key);
    EXPECT_EQ(decodedKey.mask, key.mask);
    EXPECT_EQ(decodedKey.button, key.button);

    ASSERT_TRUE(decodeKeyUp(encodeKeyUp(key), decodedKey, &error)) << error;
    EXPECT_EQ(decodedKey.key, key.key);

    const KeyRepeatInfo repeat {0x0061, 0x0002, 3, 0x0026};
    KeyRepeatInfo decodedRepeat;
    ASSERT_TRUE(decodeKeyRepeat(encodeKeyRepeat(repeat), decodedRepeat, &error)) << error;
    EXPECT_EQ(decodedRepeat.count, 3);
    EXPECT_EQ(decodedRepeat.button, 0x0026);
}

TEST(ProtocolMouseTest, RoundTripsMoveRelativeWheelAndButtons)
{
    Position position {-320, 1080};
    Position decodedPosition;
    std::string error;
    ASSERT_TRUE(decodeMouseMove(encodeMouseMove(position), decodedPosition, &error)) << error;
    EXPECT_EQ(decodedPosition.x, -320);
    EXPECT_EQ(decodedPosition.y, 1080);

    WheelDelta delta {-2, 5};
    WheelDelta decodedDelta;
    ASSERT_TRUE(decodeMouseRelMove(encodeMouseRelMove(delta), decodedDelta, &error)) << error;
    EXPECT_EQ(decodedDelta.dx, -2);
    EXPECT_EQ(decodedDelta.dy, 5);

    ASSERT_TRUE(decodeMouseWheel(encodeMouseWheel(delta), decodedDelta, &error)) << error;
    EXPECT_EQ(decodedDelta.dx, -2);
    EXPECT_EQ(decodedDelta.dy, 5);

    uint8_t button = 0;
    ASSERT_TRUE(decodeMouseButton(msg::kMouseDown, encodeMouseButton(msg::kMouseDown, 3), button,
                                  &error))
            << error;
    EXPECT_EQ(button, 3);
}

TEST(ProtocolClipboardTest, RoundTripsAnnounceAndBinaryData)
{
    ClipboardAnnounce announce {1, 42};
    ClipboardAnnounce decodedAnnounce;
    std::string error;
    ASSERT_TRUE(decodeClipboardAnnounce(encodeClipboardAnnounce(announce), decodedAnnounce,
                                       &error))
            << error;
    EXPECT_EQ(decodedAnnounce.id, 1);
    EXPECT_EQ(decodedAnnounce.sequence, 42);

    ClipboardPacket packet;
    packet.id = 0;
    packet.sequence = 7;
    packet.mark = static_cast<uint8_t>(ClipboardMark::Data);
    packet.data = std::string("\0binary\0payload", 15);

    ClipboardPacket decodedPacket;
    ASSERT_TRUE(decodeClipboardData(encodeClipboardData(packet), decodedPacket, &error)) << error;
    EXPECT_EQ(decodedPacket.id, 0);
    EXPECT_EQ(decodedPacket.sequence, 7);
    EXPECT_EQ(decodedPacket.mark, static_cast<uint8_t>(ClipboardMark::Data));
    EXPECT_EQ(decodedPacket.data, packet.data);
}

TEST(ProtocolScreenInfoTest, RoundTripsGeometryAndCursor)
{
    ScreenInfo info;
    info.x = -1920;
    info.y = 0;
    info.w = 1920;
    info.h = 1080;
    info.zone = 0;
    info.mouseX = -100;
    info.mouseY = 540;

    ScreenInfo decoded;
    std::string error;
    ASSERT_TRUE(decodeScreenInfo(encodeScreenInfo(info), decoded, &error)) << error;
    EXPECT_EQ(decoded.x, -1920);
    EXPECT_EQ(decoded.y, 0);
    EXPECT_EQ(decoded.w, 1920);
    EXPECT_EQ(decoded.h, 1080);
    EXPECT_EQ(decoded.mouseX, -100);
    EXPECT_EQ(decoded.mouseY, 540);
}

TEST(ProtocolOptionsTest, RoundTripsUInt32List)
{
    const std::vector<uint32_t> options {0, 1, 0xdeadbeef};
    std::vector<uint32_t> decoded;
    std::string error;
    ASSERT_TRUE(decodeSetOptions(encodeSetOptions(options), decoded, &error)) << error;
    EXPECT_EQ(decoded, options);
}

TEST(ProtocolOptionsTest, RejectsOversizedListCount)
{
    // DSOP + count (1 MiB + 1) with no items.
    const std::string data = std::string(msg::kSetOptions)
                             + bytes({0x00, 0x10, 0x00, 0x01});
    std::vector<uint32_t> decoded;
    std::string error;
    EXPECT_FALSE(decodeSetOptions(data, decoded, &error));
    EXPECT_FALSE(error.empty());
}

TEST(ProtocolFileTransferTest, ParsesAndExposesPayload)
{
    FileTransferPacket packet;
    packet.mark = static_cast<uint8_t>(FileTransferMark::Chunk);
    packet.data = std::string("\0\1\2", 3);

    FileTransferPacket decoded;
    std::string error;
    ASSERT_TRUE(decodeFileTransfer(encodeFileTransfer(packet), decoded, &error)) << error;
    EXPECT_EQ(decoded.mark, packet.mark);
    EXPECT_EQ(decoded.data, packet.data);
}

TEST(ProtocolDragInfoTest, RoundTripsCountAndPayload)
{
    DragInfoPacket packet {2, "file:///tmp/a\nfile:///tmp/b"};
    DragInfoPacket decoded;
    std::string error;
    ASSERT_TRUE(decodeDragInfo(encodeDragInfo(packet), decoded, &error)) << error;
    EXPECT_EQ(decoded.count, 2);
    EXPECT_EQ(decoded.data, packet.data);
}

TEST(ProtocolSimpleMessageTest, RoundTripsAllPayloadlessMessages)
{
    const std::vector<std::string_view> codes {
        msg::kNoop, msg::kClose, msg::kLeave, msg::kResetOptions, msg::kInfoAck,
        msg::kKeepAlive, msg::kQueryInfo, msg::kBusy, msg::kUnknown, msg::kBad,
    };
    for (std::string_view code : codes) {
        const std::string data = encodeSimpleMessage(code);
        EXPECT_EQ(data, std::string(code));
        std::string error;
        EXPECT_TRUE(decodeSimpleMessage(data, code, &error)) << error;
    }
}

TEST(ProtocolSimpleMessageTest, RejectsMismatchedCode)
{
    std::string error;
    EXPECT_FALSE(decodeSimpleMessage("CNOP", msg::kClose, &error));
    EXPECT_FALSE(error.empty());
}

TEST(ProtocolScreenSaverAndVersionErrorTest, RoundTrips)
{
    uint8_t state = 0;
    std::string error;
    ASSERT_TRUE(decodeScreenSaver(encodeScreenSaver(1), state, &error)) << error;
    EXPECT_EQ(state, 1);

    VersionError version {1, 5};
    VersionError decoded;
    ASSERT_TRUE(decodeVersionError(encodeVersionError(version), decoded, &error)) << error;
    EXPECT_EQ(decoded.major, 1);
    EXPECT_EQ(decoded.minor, 5);
}

TEST(ProtocolDecodeErrorTest, RejectsWrongCodeAndTruncatedPayload)
{
    std::string error;
    KeyInfo key;

    // DKDN encoded, then decoded as DKUP.
    EXPECT_FALSE(decodeKeyUp(encodeKeyDown(key), key, &error));
    EXPECT_FALSE(error.empty());

    // Truncated payload (code only).
    error.clear();
    EXPECT_FALSE(decodeKeyDown(std::string(msg::kKeyDown), key, &error));
    EXPECT_FALSE(error.empty());
}
