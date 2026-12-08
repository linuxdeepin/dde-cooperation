// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <deskmesh/clipboard.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace coop {
namespace share {
namespace mesh {

// the legacy protocol's clipboard formats. The wire enum is stable; unknown values are
// ignored by unmarshalClipboard().
enum class ClipboardFormat : uint32_t {
    Text = 0,
    Html = 1,
    Bitmap = 2,
};

// Bitmap data is a BMP DIB: a BITMAPINFOHEADER (no 14-byte file header)
// followed by BI_RGB pixel data.
struct ClipboardPayload {
    bool hasText = false;
    bool hasHtml = false;
    bool hasBitmap = false;
    std::string text;
    std::string html;
    std::string bitmap;
};

inline constexpr std::size_t kMaxClipboardSize = 64u * 1024u * 1024u;

// IClipboard::marshall()/unmarshall() compatible framing:
//   4B format count + {4B format, 4B size, data}...
std::string marshalClipboard(const ClipboardPayload &payload);
bool unmarshalClipboard(std::string_view data, ClipboardPayload &payload,
                        std::string *error);

// BMP DIB (BITMAPINFOHEADER, 24/32bpp BI_RGB or BI_BITFIELDS) <-> BMP file.
// Windows clipboards expose native CF_DIB data, so the image path does not
// need a PNG round trip there.
bool bmpFileToDib(std::string_view bmp, std::string &dib, std::string *error);
bool dibToBmpFile(std::string_view dib, std::string &bmp, std::string *error);

// BMP DIB (BITMAPINFOHEADER, 24/32bpp BI_RGB) <-> PNG. Used to bridge
// the legacy protocol's Bitmap format and platforms whose clipboard only exposes
// image/png (X11). Built only when libpng is available
// (COOP_MESH_HAVE_PNG); otherwise both functions report an error.
bool bmpDibToPng(std::string_view dib, std::string &png, std::string *error);
bool pngToBmpDib(std::string_view png, std::string &dib, std::string *error);

// Platform clipboard image bridge. Reading prefers image/bmp (native DIB on
// Windows) and falls back to image/png (X11). Writing prefers image/bmp when
// the backend accepts it, then falls back to image/png.
bool readPlatformBitmap(deskmesh::IClipboard &clipboard,
                        const std::vector<std::string> &mimes,
                        std::string &dib, std::string *error);
deskmesh::Status writePlatformBitmap(deskmesh::IClipboard &clipboard,
                                     const std::string &dib, std::string *error);

} // namespace mesh
} // namespace share
} // namespace coop
