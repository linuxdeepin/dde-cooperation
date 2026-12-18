// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "lib/cooperation/core/share/mesh/clipboard_codec.h"
#include "lib/cooperation/core/share/mesh/clipboard_stream.h"

#include <deskmesh/factory.h>

#include <string>
#include <climits>
#include <vector>

using namespace coop::share::mesh;

namespace {

void appendLeU16(std::string &out, uint16_t value)
{
    out.push_back(static_cast<char>(value & 0xff));
    out.push_back(static_cast<char>((value >> 8) & 0xff));
}

void appendLeU32(std::string &out, uint32_t value)
{
    out.push_back(static_cast<char>(value & 0xff));
    out.push_back(static_cast<char>((value >> 8) & 0xff));
    out.push_back(static_cast<char>((value >> 16) & 0xff));
    out.push_back(static_cast<char>((value >> 24) & 0xff));
}

void appendBeU32(std::string &out, uint32_t value)
{
    out.push_back(static_cast<char>((value >> 24) & 0xff));
    out.push_back(static_cast<char>((value >> 16) & 0xff));
    out.push_back(static_cast<char>((value >> 8) & 0xff));
    out.push_back(static_cast<char>(value & 0xff));
}

std::string makeDib(int width, int height, uint16_t bitCount,
                    const std::vector<uint8_t> &pixels)
{
    std::string dib;
    appendLeU32(dib, 40);
    appendLeU32(dib, static_cast<uint32_t>(width));
    appendLeU32(dib, static_cast<uint32_t>(height));
    appendLeU16(dib, 1);
    appendLeU16(dib, bitCount);
    appendLeU32(dib, 0); // BI_RGB
    appendLeU32(dib, static_cast<uint32_t>(pixels.size()));
    appendLeU32(dib, 0);
    appendLeU32(dib, 0);
    appendLeU32(dib, 0);
    appendLeU32(dib, 0);
    dib.append(reinterpret_cast<const char *>(pixels.data()), pixels.size());
    return dib;
}

uint32_t readLeU32(const std::string &data, std::size_t offset)
{
    return static_cast<uint32_t>(static_cast<uint8_t>(data[offset]))
           | (static_cast<uint32_t>(static_cast<uint8_t>(data[offset + 1])) << 8)
           | (static_cast<uint32_t>(static_cast<uint8_t>(data[offset + 2])) << 16)
           | (static_cast<uint32_t>(static_cast<uint8_t>(data[offset + 3])) << 24);
}

#ifdef COOP_MESH_HAVE_PNG
// BITMAPV5HEADER with BI_BITFIELDS masks, as Windows puts on CF_DIBV5.
std::string makeBitfieldsDib(int width, int height, uint32_t redMask,
                             uint32_t greenMask, uint32_t blueMask,
                             uint32_t alphaMask, const std::vector<uint8_t> &pixels)
{
    std::string dib;
    appendLeU32(dib, 124); // biSize
    appendLeU32(dib, static_cast<uint32_t>(width));
    appendLeU32(dib, static_cast<uint32_t>(height));
    appendLeU16(dib, 1);
    appendLeU16(dib, 32);
    appendLeU32(dib, 3); // BI_BITFIELDS
    appendLeU32(dib, static_cast<uint32_t>(pixels.size()));
    appendLeU32(dib, 0);
    appendLeU32(dib, 0);
    appendLeU32(dib, 0);
    appendLeU32(dib, 0);
    appendLeU32(dib, redMask);
    appendLeU32(dib, greenMask);
    appendLeU32(dib, blueMask);
    appendLeU32(dib, alphaMask);
    while (dib.size() < 124)
        dib.push_back('\0');
    dib.append(reinterpret_cast<const char *>(pixels.data()), pixels.size());
    return dib;
}
#endif // COOP_MESH_HAVE_PNG

} // namespace

TEST(ClipboardCodecTest, MarshalsAndUnmarshalsAllFormats)
{
    ClipboardPayload payload;
    payload.hasText = true;
    payload.text = "hello";
    payload.hasHtml = true;
    payload.html = "<b>hello</b>";
    payload.hasBitmap = true;
    payload.bitmap = std::string("\0\1\2\3", 4);

    const std::string marshalled = marshalClipboard(payload);
    ASSERT_GE(marshalled.size(), 4u);
    EXPECT_EQ(marshalled.substr(0, 4), std::string("\0\0\0\3", 4));

    ClipboardPayload decoded;
    std::string error;
    ASSERT_TRUE(unmarshalClipboard(marshalled, decoded, &error)) << error;
    EXPECT_TRUE(decoded.hasText);
    EXPECT_EQ(decoded.text, payload.text);
    EXPECT_TRUE(decoded.hasHtml);
    EXPECT_EQ(decoded.html, payload.html);
    EXPECT_TRUE(decoded.hasBitmap);
    EXPECT_EQ(decoded.bitmap, payload.bitmap);
}

TEST(ClipboardCodecTest, SkipsUnknownFormats)
{
    std::string data;
    appendBeU32(data, 2);
    appendBeU32(data, 99); // unknown
    appendBeU32(data, 3);
    data.append("abc");
    appendBeU32(data, 0); // text
    appendBeU32(data, 2);
    data.append("hi");

    ClipboardPayload decoded;
    std::string error;
    ASSERT_TRUE(unmarshalClipboard(data, decoded, &error)) << error;
    EXPECT_TRUE(decoded.hasText);
    EXPECT_EQ(decoded.text, "hi");
    EXPECT_FALSE(decoded.hasHtml);
}

TEST(ClipboardCodecTest, RejectsTruncatedPayload)
{
    ClipboardPayload decoded;
    std::string error;
    EXPECT_FALSE(unmarshalClipboard(std::string("\0\0\0\1", 4), decoded, &error));

    std::string data;
    appendBeU32(data, 1);
    appendBeU32(data, 0);
    appendBeU32(data, 10);
    data.append("short");
    EXPECT_FALSE(unmarshalClipboard(data, decoded, &error));
}

TEST(ClipboardStreamTest, ChunksAndReassemblesLargePayload)
{
    std::string data(70000, '\0');
    for (std::size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<char>(i & 0xff);

    const auto packets = chunkClipboardData(data, ClipboardId::Clipboard, 42);
    ASSERT_EQ(packets.size(), 5u); // start + 3 data chunks + end
    EXPECT_EQ(packets[0].data, "70000");
    EXPECT_EQ(packets[0].mark, static_cast<uint8_t>(ClipboardMark::Start));
    EXPECT_EQ(packets[1].data.size(), kClipboardChunkSize);
    EXPECT_EQ(packets[3].data.size(), 70000 - 2 * kClipboardChunkSize);
    EXPECT_EQ(packets[4].mark, static_cast<uint8_t>(ClipboardMark::End));

    ClipboardAccumulator accumulator;
    std::string completed;
    std::string error;
    bool finished = false;
    for (const auto &packet : packets) {
        ASSERT_TRUE(accumulator.feed(packet, &completed, &finished, &error)) << error;
    }
    EXPECT_TRUE(finished);
    EXPECT_EQ(completed, data);
    EXPECT_EQ(accumulator.expectedSize(), data.size());
}

TEST(ClipboardStreamTest, RejectsOutOfOrderAndSizeMismatch)
{
    ClipboardAccumulator accumulator;
    std::string completed;
    std::string error;
    bool finished = false;

    ClipboardPacket dataPacket;
    dataPacket.id = 0;
    dataPacket.mark = static_cast<uint8_t>(ClipboardMark::Data);
    dataPacket.data = "x";
    EXPECT_FALSE(accumulator.feed(dataPacket, &completed, &finished, &error));

    ClipboardPacket start;
    start.id = 0;
    start.sequence = 1;
    start.mark = static_cast<uint8_t>(ClipboardMark::Start);
    start.data = "2";
    ASSERT_TRUE(accumulator.feed(start, &completed, &finished, &error)) << error;

    ClipboardPacket end;
    end.id = 0;
    end.sequence = 1;
    end.mark = static_cast<uint8_t>(ClipboardMark::End);
    EXPECT_FALSE(accumulator.feed(end, &completed, &finished, &error)); // expected 2, got 0
}

TEST(ClipboardStreamTest, RejectsOversizedStart)
{
    ClipboardPacket start;
    start.id = 0;
    start.mark = static_cast<uint8_t>(ClipboardMark::Start);
    start.data = "999999999999";

    ClipboardAccumulator accumulator;
    std::string completed;
    std::string error;
    bool finished = false;
    EXPECT_FALSE(accumulator.feed(start, &completed, &finished, &error));
}

TEST(ClipboardImageTest, ConvertsDibToBmpFileAndBack)
{
    const std::vector<uint8_t> pixels {
        0, 0, 255, 255, 0, 255, 0, 255,
        255, 0, 0, 255, 255, 255, 255, 255
    };
    const std::string dib = makeDib(2, 2, 32, pixels);

    std::string bmp;
    std::string error;
    ASSERT_TRUE(dibToBmpFile(dib, bmp, &error)) << error;
    ASSERT_GE(bmp.size(), 14u + dib.size());
    EXPECT_EQ(bmp[0], 'B');
    EXPECT_EQ(bmp[1], 'M');
    EXPECT_EQ(readLeU32(bmp, 2), static_cast<uint32_t>(bmp.size()));
    EXPECT_EQ(readLeU32(bmp, 10), 14u + 40u);

    std::string roundTrip;
    ASSERT_TRUE(bmpFileToDib(bmp, roundTrip, &error)) << error;
    EXPECT_EQ(roundTrip, dib);

    EXPECT_FALSE(dibToBmpFile("short", bmp, &error));
    EXPECT_FALSE(bmpFileToDib("BM", roundTrip, &error));
}

#ifdef COOP_MESH_HAVE_PNG
TEST(ClipboardImageTest, Converts32BitDibToPngAndBack)
{
    // 2x2 DIB, bottom-up: bottom row red/green, top row blue/white.
    const std::vector<uint8_t> pixels {
        0, 0, 255, 255, 0, 255, 0, 255, // bottom: red, green (BGRA)
        255, 0, 0, 255, 255, 255, 255, 255 // top: blue, white
    };
    const std::string dib = makeDib(2, 2, 32, pixels);

    std::string png;
    std::string error;
    ASSERT_TRUE(bmpDibToPng(dib, png, &error)) << error;
    ASSERT_GE(png.size(), 8u);
    EXPECT_EQ(png.substr(0, 8), std::string("\x89PNG\r\n\x1a\n", 8));

    std::string roundTrip;
    ASSERT_TRUE(pngToBmpDib(png, roundTrip, &error)) << error;
    ASSERT_GE(roundTrip.size(), 40u);
    EXPECT_EQ(readLeU32(roundTrip, 0), 40u);
    EXPECT_EQ(readLeU32(roundTrip, 4), 2u);
    EXPECT_EQ(readLeU32(roundTrip, 8), 2u);
    EXPECT_EQ(roundTrip.substr(40), dib.substr(40));
}

TEST(ClipboardImageTest, PreservesAlphaFor32BitDib)
{
    // 1x2 DIB, bottom-up: a fully transparent red pixel under a
    // half-transparent green one. 32bpp BI_RGB keeps alpha in the fourth
    // byte and the DIB -> PNG -> DIB round trip must not drop it.
    const std::vector<uint8_t> pixels {
        0, 0, 255, 0,   // bottom: transparent red (BGRA)
        0, 255, 0, 128  // top: half-transparent green
    };
    const std::string dib = makeDib(1, 2, 32, pixels);

    std::string png;
    std::string error;
    ASSERT_TRUE(bmpDibToPng(dib, png, &error)) << error;

    std::string roundTrip;
    ASSERT_TRUE(pngToBmpDib(png, roundTrip, &error)) << error;
    ASSERT_EQ(roundTrip.size(), dib.size());
    EXPECT_EQ(roundTrip.substr(40), dib.substr(40));
}

TEST(ClipboardImageTest, Converts24BitDib)
{
    // 2x1 DIB, 24bpp, stride 8 (6 bytes pixels + 2 padding).
    const std::vector<uint8_t> pixels {0, 0, 255, 0, 255, 0, 0, 0};
    const std::string dib = makeDib(2, 1, 24, pixels);

    std::string png;
    std::string error;
    ASSERT_TRUE(bmpDibToPng(dib, png, &error)) << error;

    std::string converted;
    ASSERT_TRUE(pngToBmpDib(png, converted, &error)) << error;
    EXPECT_EQ(readLeU32(converted, 4), 2u);
    EXPECT_EQ(readLeU32(converted, 8), 1u);
}

TEST(ClipboardImageTest, ConvertsBitfieldsDibFromWindowsClipboard)
{
    // 2x1 CF_DIBV5-style bitmap: red, green. Windows stores ARGB masks in
    // the V5 header and pixel values as 0xAARRGGBB.
    const std::vector<uint8_t> pixels {
        0x00, 0x00, 0xFF, 0xFF, // 0xFFFF0000 red
        0x00, 0xFF, 0x00, 0xFF  // 0xFF00FF00 green
    };
    const std::string dib = makeBitfieldsDib(2, 1, 0x00FF0000, 0x0000FF00,
                                             0x000000FF, 0xFF000000, pixels);

    std::string png;
    std::string error;
    ASSERT_TRUE(bmpDibToPng(dib, png, &error)) << error;

    std::string converted;
    ASSERT_TRUE(pngToBmpDib(png, converted, &error)) << error;
    ASSERT_GE(converted.size(), 40u + 8u);
    // pngToBmpDib writes a 32bpp BI_RGB bottom-up DIB: BGRA bytes.
    EXPECT_EQ(converted.substr(40),
              std::string("\x00\x00\xFF\xFF\x00\xFF\x00\xFF", 8));
}

TEST(ClipboardImageTest, RejectsInvalidInput)
{
    std::string output;
    std::string error;
    EXPECT_FALSE(bmpDibToPng("short", output, &error));
    EXPECT_FALSE(pngToBmpDib("not a png", output, &error));

    // Unsupported bit depth (16bpp).
    const std::string dib = makeDib(1, 1, 16, std::vector<uint8_t>(4, 0));
    EXPECT_FALSE(bmpDibToPng(dib, output, &error));

    // Truncated pixel data.
    std::string truncated = makeDib(2, 2, 32, std::vector<uint8_t>(4, 0));
    EXPECT_FALSE(bmpDibToPng(truncated, output, &error));
}
#endif // COOP_MESH_HAVE_PNG

// Each platform clipboard owns a private implementation; the destructor calls
// stop(), which must not lock a null Impl. The Windows backend was missing the
// constructor that creates it.
TEST(ClipboardBackendTest, CreateAndDestroy)
{
    auto backend = deskmesh::createBackend();
    ASSERT_NE(backend, nullptr);
    auto clipboard = backend->createClipboard();
    if (!clipboard)
        GTEST_SKIP() << "clipboard capability is unavailable";
    clipboard.reset();
}

TEST(ClipboardCodecTest, ClipboardSizeLimitRejectsOversizedDib)
{
    // Huge declared dimensions must be rejected before any pixel allocation.
    const std::string dib = makeDib(100000, 100000, 24, {});
    std::string png;
    std::string error;
    EXPECT_FALSE(bmpDibToPng(dib, png, &error));
    EXPECT_FALSE(error.empty());
}

TEST(ClipboardCodecTest, IntMinHeightRejectedWithoutUb)
{
    const std::string dib = makeDib(1, INT_MIN, 24, {});
    std::string png;
    std::string error;
    EXPECT_FALSE(bmpDibToPng(dib, png, &error));
    EXPECT_FALSE(error.empty());
}
