// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "export.h"
#include "types.h"

#include <functional>

namespace deskmesh {

// Clipboard access (the CLIPBOARD selection on X11).
//
// read() performs a synchronous conversion from the current selection owner
// and may block for a short, bounded time (implementation timeout). It returns
// an empty vector when the MIME type is unavailable or the transfer failed;
// the reason is logged through the library log callback.
//
// write() declares ownership of the selection and serves the stored payload
// lazily when another client requests it. It is not a one-shot copy: the
// object must stay alive (and started) while consumers may paste. Large
// payloads are transferred incrementally (X11 INCR) to avoid overflowing the
// display server's maximum request size.
//
// Loop suppression: a payload published through write() is never delivered
// back through the change callback. The callback fires for selection changes
// caused by other clients only, exactly once per change.
//
// Platform MIME mapping:
//   * text/plain;charset=utf-8 and text/plain are supported everywhere.
//   * text/uri-list maps to CF_HDROP on Windows and file URLs on macOS.
//   * image/png is available on macOS and on X11 when the owner offers it;
//     on Windows the PNG format is used when present. Windows additionally
//     exposes image/bmp for CF_DIB/CF_DIBV5 payloads.
//   * Other MIME names are stored as named clipboard formats on Windows and
//     as custom pasteboard types on macOS, so same-application round trips
//     keep the exact MIME string.
class DESKMESH_EXPORT IClipboard {
public:
    virtual ~IClipboard() = default;

    virtual Status start() = 0;
    virtual void stop() = 0;

    // MIME types currently offered by the selection owner. For text
    // selections both "text/plain;charset=utf-8" and "text/plain" are
    // reported when applicable. Returns an empty vector on error.
    virtual std::vector<std::string> mimeTypes() const = 0;

    // Raw payload for `mime`, or an empty vector if unavailable.
    virtual std::vector<uint8_t> read(const std::string &mime) = 0;

    // Publish `data` as `mime` and become the selection owner.
    virtual Status write(const std::string &mime, const std::vector<uint8_t> &data) = 0;

    // Called (on an internal worker thread, never on the X11 I/O thread) when
    // another client takes ownership of the selection. The callback must not
    // block; read() may be called from it, but doing so synchronously from
    // the callback thread is safe because the X11 work is dispatched
    // internally.
    virtual void setCallback(std::function<void()> callback) = 0;
};

// Selection-aware clipboard operations. The plain IClipboard methods operate
// on Clipboard; this interface adds Primary (X11 only).
enum class ClipboardSelection {
    Clipboard,
    Primary
};

// Optional interface implemented by an IClipboard object. Discover it with
// asClipboardSelection(). Backends without a PRIMARY selection (Windows,
// macOS) return NotSupported for Primary and an empty list from mimeTypes().
class DESKMESH_EXPORT IClipboardSelection {
public:
    virtual ~IClipboardSelection() = default;

    virtual std::vector<std::string> mimeTypes(ClipboardSelection selection) const = 0;
    virtual std::vector<uint8_t> read(ClipboardSelection selection,
                                      const std::string &mime) = 0;
    virtual Status write(ClipboardSelection selection, const std::string &mime,
                         const std::vector<uint8_t> &data) = 0;
    virtual void setCallback(ClipboardSelection selection, std::function<void()> callback) = 0;
};

inline IClipboardSelection *asClipboardSelection(IClipboard *clipboard) noexcept
{
    return dynamic_cast<IClipboardSelection *>(clipboard);
}

} // namespace deskmesh
