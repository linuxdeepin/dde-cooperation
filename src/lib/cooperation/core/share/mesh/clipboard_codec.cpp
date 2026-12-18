// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "clipboard_codec.h"

#if defined(COOP_MESH_HAVE_PNG)
#    include <png.h>
#endif

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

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

void appendU32(std::string &out, uint32_t value)
{
    out.push_back(static_cast<char>((value >> 24) & 0xff));
    out.push_back(static_cast<char>((value >> 16) & 0xff));
    out.push_back(static_cast<char>((value >> 8) & 0xff));
    out.push_back(static_cast<char>(value & 0xff));
}

bool readU32(std::string_view data, std::size_t &pos, uint32_t &value)
{
    if (data.size() - pos < 4)
        return false;
    value = (static_cast<uint32_t>(static_cast<uint8_t>(data[pos])) << 24)
            | (static_cast<uint32_t>(static_cast<uint8_t>(data[pos + 1])) << 16)
            | (static_cast<uint32_t>(static_cast<uint8_t>(data[pos + 2])) << 8)
            | static_cast<uint32_t>(static_cast<uint8_t>(data[pos + 3]));
    pos += 4;
    return true;
}

#if defined(COOP_MESH_HAVE_PNG)
void putU16(std::string &out, std::size_t offset, uint16_t value)
{
    out[offset] = static_cast<char>(value & 0xff);
    out[offset + 1] = static_cast<char>((value >> 8) & 0xff);
}
#endif

void putU32(std::string &out, std::size_t offset, uint32_t value)
{
    out[offset] = static_cast<char>(value & 0xff);
    out[offset + 1] = static_cast<char>((value >> 8) & 0xff);
    out[offset + 2] = static_cast<char>((value >> 16) & 0xff);
    out[offset + 3] = static_cast<char>((value >> 24) & 0xff);
}

uint16_t getU16(std::string_view data, std::size_t offset)
{
    return static_cast<uint16_t>(static_cast<uint8_t>(data[offset])
                                 | (static_cast<uint16_t>(static_cast<uint8_t>(data[offset + 1])) << 8));
}

uint32_t getU32(std::string_view data, std::size_t offset)
{
    return static_cast<uint32_t>(static_cast<uint8_t>(data[offset]))
           | (static_cast<uint32_t>(static_cast<uint8_t>(data[offset + 1])) << 8)
           | (static_cast<uint32_t>(static_cast<uint8_t>(data[offset + 2])) << 16)
           | (static_cast<uint32_t>(static_cast<uint8_t>(data[offset + 3])) << 24);
}

void addFormat(std::string &out, ClipboardFormat format, const std::string &data)
{
    appendU32(out, static_cast<uint32_t>(format));
    appendU32(out, static_cast<uint32_t>(data.size()));
    out.append(data);
}

} // namespace

std::string marshalClipboard(const ClipboardPayload &payload)
{
    uint32_t count = 0;
    if (payload.hasText)
        ++count;
    if (payload.hasHtml)
        ++count;
    if (payload.hasBitmap)
        ++count;

    std::string result;
    result.reserve(4 + payload.text.size() + payload.html.size() + payload.bitmap.size() + count * 8);
    appendU32(result, count);
    if (payload.hasText)
        addFormat(result, ClipboardFormat::Text, payload.text);
    if (payload.hasHtml)
        addFormat(result, ClipboardFormat::Html, payload.html);
    if (payload.hasBitmap)
        addFormat(result, ClipboardFormat::Bitmap, payload.bitmap);
    return result;
}

bool unmarshalClipboard(std::string_view data, ClipboardPayload &payload, std::string *error)
{
    if (data.size() > kMaxClipboardSize)
        return errorOut(error, "clipboard payload exceeds the size limit");
    if (data.size() < 4)
        return errorOut(error, "truncated clipboard payload");

    std::size_t pos = 0;
    uint32_t count = 0;
    readU32(data, pos, count);
    if (count > 1024)
        return errorOut(error, "too many clipboard formats");

    ClipboardPayload result;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t format = 0;
        uint32_t size = 0;
        if (!readU32(data, pos, format) || !readU32(data, pos, size))
            return errorOut(error, "truncated clipboard format header");
        if (size > data.size() - pos)
            return errorOut(error, "truncated clipboard format data");
        if (size > kMaxClipboardSize - pos)
            return errorOut(error, "clipboard format exceeds the size limit");

        const std::string_view value = data.substr(pos, size);
        pos += size;
        switch (static_cast<ClipboardFormat>(format)) {
        case ClipboardFormat::Text:
            result.hasText = true;
            result.text.assign(value);
            break;
        case ClipboardFormat::Html:
            result.hasHtml = true;
            result.html.assign(value);
            break;
        case ClipboardFormat::Bitmap:
            result.hasBitmap = true;
            result.bitmap.assign(value);
            break;
        default:
            // Unknown formats are skipped, but their bytes are consumed so
            // the following formats remain parseable.
            break;
        }
    }

    payload = std::move(result);
    return true;
}

bool bmpFileToDib(std::string_view bmp, std::string &dib, std::string *error)
{
    if (bmp.size() < 54)
        return errorOut(error, "BMP file is too short");
    if (bmp[0] != 'B' || bmp[1] != 'M')
        return errorOut(error, "not a BMP file");
    const uint32_t offsetBits = getU32(bmp, 10);
    if (offsetBits < 14 + 40 || offsetBits > bmp.size())
        return errorOut(error, "invalid BMP pixel data offset");

    // CF_DIB payloads carry the DIB header/palette/pixels without the
    // 14-byte BITMAPFILEHEADER.
    dib.assign(bmp.data() + 14, bmp.size() - 14);
    return true;
}

bool dibToBmpFile(std::string_view dib, std::string &bmp, std::string *error)
{
    if (dib.size() < 40)
        return errorOut(error, "BMP DIB is too short");

    const uint32_t headerSize = getU32(dib, 0);
    if (headerSize < 40 || headerSize > dib.size())
        return errorOut(error, "unsupported BMP DIB header");

    const uint16_t bitCount = getU16(dib, 14);
    const uint32_t compression = getU32(dib, 16);

    std::size_t paletteSize = 0;
    if (bitCount <= 8)
        paletteSize = static_cast<std::size_t>(1u << bitCount) * 4;
    else if (compression == 3 /* BI_BITFIELDS */ && headerSize == 40)
        paletteSize = 12;

    const std::size_t offsetBits = 14 + headerSize + paletteSize;
    if (offsetBits > 14 + dib.size())
        return errorOut(error, "truncated BMP DIB palette or pixel data");

    std::string file(14 + dib.size(), '\0');
    file[0] = 'B';
    file[1] = 'M';
    putU32(file, 2, static_cast<uint32_t>(file.size())); // bfSize
    putU32(file, 10, static_cast<uint32_t>(offsetBits)); // bfOffBits
    std::copy(dib.begin(), dib.end(), file.begin() + 14);
    bmp = std::move(file);
    return true;
}

namespace {

struct ChannelMask {
    uint32_t mask = 0;

    unsigned shift() const
    {
        unsigned value = 0;
        uint32_t bits = mask;
        while (bits && (bits & 1) == 0) {
            ++value;
            bits >>= 1;
        }
        return value;
    }

    unsigned width() const
    {
        unsigned value = 0;
        uint32_t bits = mask;
        while (bits && (bits & 1) == 0)
            bits >>= 1;
        while (bits & 1) {
            ++value;
            bits >>= 1;
        }
        return value;
    }

    uint8_t extract(uint32_t pixel) const
    {
        if (!mask)
            return 255;
        const unsigned bits = width();
        uint32_t value = (pixel & mask) >> shift();
        if (bits >= 8)
            return static_cast<uint8_t>(value >> (bits - 8));
        return static_cast<uint8_t>(value << (8 - bits));
    }
};

} // namespace

bool bmpDibToPng(std::string_view dib, std::string &png, std::string *error)
{
#if !defined(COOP_MESH_HAVE_PNG)
    (void) dib;
    (void) png;
    return errorOut(error, "PNG clipboard support is not built");
#else
    if (dib.size() < 40)
        return errorOut(error, "BMP DIB is too short");

    const uint32_t headerSize = getU32(dib, 0);
    const int32_t width = static_cast<int32_t>(getU32(dib, 4));
    const int32_t signedHeight = static_cast<int32_t>(getU32(dib, 8));
    const uint16_t bitCount = getU16(dib, 14);
    const uint32_t compression = getU32(dib, 16);

    if (headerSize < 40 || headerSize > dib.size())
        return errorOut(error, "unsupported BMP DIB header");
    if (width <= 0 || signedHeight == 0)
        return errorOut(error, "invalid BMP DIB dimensions");
    if (bitCount != 24 && bitCount != 32)
        return errorOut(error, "unsupported BMP DIB bit depth (expected 24 or 32)");
    if (compression != 0 && !(compression == 3 && bitCount == 32))
        return errorOut(error,
                        "unsupported BMP DIB compression (expected BI_RGB or "
                        "BI_BITFIELDS for 32bpp)");

    // CF_DIBV5 (used by the Windows clipboard) keeps the channel masks
    // inside the 108/124-byte headers; BITMAPINFOHEADER keeps them in a
    // 12-byte block after the header.
    ChannelMask redMask;
    ChannelMask greenMask;
    ChannelMask blueMask;
    ChannelMask alphaMask;
    std::size_t pixelOffset = headerSize;
    if (compression == 3) {
        if (headerSize == 40) {
            pixelOffset += 12;
            if (dib.size() < 40 + 12)
                return errorOut(error, "truncated BMP DIB bitfield masks");
            redMask.mask = getU32(dib, 40);
            greenMask.mask = getU32(dib, 44);
            blueMask.mask = getU32(dib, 48);
        } else {
            if (dib.size() < 56)
                return errorOut(error, "truncated BMP DIB bitfield masks");
            redMask.mask = getU32(dib, 40);
            greenMask.mask = getU32(dib, 44);
            blueMask.mask = getU32(dib, 48);
            alphaMask.mask = getU32(dib, 52);
        }
        if (!redMask.mask || !greenMask.mask || !blueMask.mask)
            return errorOut(error, "invalid BMP DIB bitfield masks");
    }

    if (signedHeight == INT32_MIN)
        return errorOut(error, "invalid BMP DIB height");
    const uint32_t height = signedHeight < 0 ? static_cast<uint32_t>(-signedHeight)
                                             : static_cast<uint32_t>(signedHeight);
    if (height == 0)
        return errorOut(error, "invalid BMP DIB height");
    const uint64_t rgbaWidthBytes = static_cast<uint64_t>(width) * 4;
    if (rgbaWidthBytes > kMaxClipboardSize
        || static_cast<uint64_t>(height) > kMaxClipboardSize / rgbaWidthBytes)
        return errorOut(error, "BMP DIB is too large for a clipboard bitmap");
    const uint64_t stride = ((static_cast<uint64_t>(width) * bitCount + 31) / 32) * 4;
    const uint64_t pixelBytes = stride * height;
    if (pixelOffset > dib.size() || pixelBytes > dib.size() - pixelOffset)
        return errorOut(error, "truncated BMP DIB pixel data");

    const bool bottomUp = signedHeight > 0;
    std::vector<uint8_t> rgba(static_cast<std::size_t>(rgbaWidthBytes * height));
    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t sourceRow = bottomUp ? height - 1 - y : y;
        const uint8_t *row = reinterpret_cast<const uint8_t *>(dib.data()) + pixelOffset
                             + sourceRow * stride;
        uint8_t *dst = rgba.data() + static_cast<std::size_t>(y) * width * 4;
        for (int32_t x = 0; x < width; ++x) {
            const uint8_t *pixel = row + x * (bitCount / 8);
            if (compression == 0) {
                dst[x * 4 + 0] = pixel[2];
                dst[x * 4 + 1] = pixel[1];
                dst[x * 4 + 2] = pixel[0];
                // 32bpp BI_RGB DIBs carry alpha in the fourth byte (our own
                // pngToBmpDib writes it there); 24bpp has no alpha channel.
                dst[x * 4 + 3] = bitCount == 32 ? pixel[3] : 255;
            } else {
                const uint32_t value = static_cast<uint32_t>(pixel[0])
                                       | (static_cast<uint32_t>(pixel[1]) << 8)
                                       | (static_cast<uint32_t>(pixel[2]) << 16)
                                       | (static_cast<uint32_t>(pixel[3]) << 24);
                dst[x * 4 + 0] = redMask.extract(value);
                dst[x * 4 + 1] = greenMask.extract(value);
                dst[x * 4 + 2] = blueMask.extract(value);
                dst[x * 4 + 3] = alphaMask.extract(value);
            }
        }
    }

    png_image image {};
    image.version = PNG_IMAGE_VERSION;
    image.width = static_cast<png_uint_32>(width);
    image.height = height;
    image.format = PNG_FORMAT_RGBA;

    png_alloc_size_t size = 0;
    if (!png_image_write_to_memory(&image, nullptr, &size, 0, rgba.data(), 0, nullptr) || size == 0)
        return errorOut(error, std::string("failed to encode PNG: ") + image.message);

    std::string encoded;
    encoded.resize(size);
    if (!png_image_write_to_memory(&image, encoded.data(), &size, 0, rgba.data(), 0, nullptr)) {
        png_image_free(&image);
        return errorOut(error, std::string("failed to encode PNG: ") + image.message);
    }
    encoded.resize(size);
    png = std::move(encoded);
    return true;
#endif // COOP_MESH_HAVE_PNG
}

bool pngToBmpDib(std::string_view png, std::string &dib, std::string *error)
{
#if !defined(COOP_MESH_HAVE_PNG)
    (void) png;
    (void) dib;
    return errorOut(error, "PNG clipboard support is not built");
#else
    png_image image {};
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&image, png.data(), png.size()))
        return errorOut(error, std::string("failed to decode PNG: ") + image.message);

    image.format = PNG_FORMAT_RGBA;
    const uint32_t width = image.width;
    const uint32_t height = image.height;
    if (width == 0 || height == 0) {
        const std::string message = image.message;
        png_image_free(&image);
        return errorOut(error, "PNG has empty dimensions");
    }
    const uint64_t rowBytes = static_cast<uint64_t>(width) * 4;
    if (rowBytes > kMaxClipboardSize
        || static_cast<uint64_t>(height) > kMaxClipboardSize / rowBytes) {
        const std::string message = image.message;
        png_image_free(&image);
        return errorOut(error, "PNG is too large for a clipboard bitmap");
    }
    const std::size_t imageBytes = static_cast<std::size_t>(rowBytes * height);
    std::vector<uint8_t> rgba(imageBytes);
    if (!png_image_finish_read(&image, nullptr, rgba.data(), 0, nullptr)) {
        const std::string message = image.message;
        png_image_free(&image);
        return errorOut(error, "failed to decode PNG: " + message);
    }
    png_image_free(&image);

    std::string result(40 + static_cast<std::size_t>(rowBytes * height), '\0');
    putU32(result, 0, 40);                    // biSize
    putU32(result, 4, width);                 // biWidth
    putU32(result, 8, height);                // biHeight (bottom-up)
    putU16(result, 12, 1);                    // biPlanes
    putU16(result, 14, 32);                   // biBitCount
    putU32(result, 16, 0);                    // BI_RGB
    putU32(result, 20, static_cast<uint32_t>(rowBytes * height)); // biSizeImage

    char *dst = result.data() + 40;
    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t sourceRow = height - 1 - y; // PNG top-down -> DIB bottom-up
        const uint8_t *src = rgba.data() + static_cast<std::size_t>(sourceRow) * width * 4;
        uint8_t *row = reinterpret_cast<uint8_t *>(dst) + static_cast<std::size_t>(y) * rowBytes;
        for (uint32_t x = 0; x < width; ++x) {
            row[x * 4 + 0] = src[x * 4 + 2];
            row[x * 4 + 1] = src[x * 4 + 1];
            row[x * 4 + 2] = src[x * 4 + 0];
            row[x * 4 + 3] = src[x * 4 + 3];
        }
    }

    dib = std::move(result);
    return true;
#endif // COOP_MESH_HAVE_PNG
}

namespace {

bool hasMimeType(const std::vector<std::string> &mimes, const char *name)
{
    for (const std::string &mime : mimes) {
        if (mime == name)
            return true;
    }
    return false;
}

bool readMimeBitmap(deskmesh::IClipboard &clipboard, const char *mime, bool bmpFile,
                    std::string &dib, std::string *error)
{
    const std::vector<uint8_t> data = clipboard.read(mime);
    if (data.empty()) {
        if (error)
            error->clear();
        return false;
    }

    const std::string_view view(reinterpret_cast<const char *>(data.data()), data.size());
    return bmpFile ? bmpFileToDib(view, dib, error) : pngToBmpDib(view, dib, error);
}

} // namespace

bool readPlatformBitmap(deskmesh::IClipboard &clipboard,
                        const std::vector<std::string> &mimes, std::string &dib,
                        std::string *error)
{
#if defined(_WIN32)
    // Windows clipboards expose screenshots and copied images as CF_DIB,
    // which the platform layer turns into image/bmp. Prefer that path and
    // keep the PNG format only as a compatibility fallback.
    if (hasMimeType(mimes, "image/bmp")) {
        std::string conversionError;
        if (readMimeBitmap(clipboard, "image/bmp", true, dib, &conversionError))
            return true;
        if (error)
            *error = conversionError;
    }
    if (hasMimeType(mimes, "image/png"))
        return readMimeBitmap(clipboard, "image/png", false, dib, error);
    return false;
#else
    // X11 only publishes image/png for picture selections.
    if (!hasMimeType(mimes, "image/png"))
        return false;
    return readMimeBitmap(clipboard, "image/png", false, dib, error);
#endif
}

deskmesh::Status writePlatformBitmap(deskmesh::IClipboard &clipboard,
                                     const std::string &dib, std::string *error)
{
#if defined(_WIN32)
    // Publish CF_DIB so native Windows applications can paste the image.
    std::string bmp;
    std::string conversionError;
    if (dibToBmpFile(dib, bmp, &conversionError)) {
        const std::vector<uint8_t> bytes(bmp.begin(), bmp.end());
        deskmesh::Status status = clipboard.write("image/bmp", bytes);
        if (status)
            return status;
        if (status != deskmesh::StatusCode::NotSupported) {
            if (error)
                *error = status.message;
            return status;
        }
    } else if (error) {
        *error = conversionError;
    }
#endif

    std::string png;
    if (!bmpDibToPng(dib, png, error)) {
        return deskmesh::Status(deskmesh::StatusCode::NotSupported,
                                error ? *error : std::string("cannot encode clipboard bitmap"));
    }

    const std::vector<uint8_t> bytes(png.begin(), png.end());
    deskmesh::Status status = clipboard.write("image/png", bytes);
    if (!status && error)
        *error = status.message;
    return status;
}

} // namespace mesh
} // namespace share
} // namespace coop
