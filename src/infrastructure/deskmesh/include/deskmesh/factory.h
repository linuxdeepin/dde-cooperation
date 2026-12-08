// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "clipboard.h"
#include "export.h"
#include "hotkey.h"
#include "input.h"
#include "screenlayout.h"
#include "types.h"

#include <memory>
#include <string>

namespace deskmesh {

// A platform backend groups the capabilities available in the current
// session. Every create*() method returns nullptr when the corresponding
// capability is false; separate calls return independent objects that each
// own their own platform connection.
class DESKMESH_EXPORT IBackend {
public:
    virtual ~IBackend() = default;

    // "x11", "wayland", "windows", "macos" or "null".
    virtual std::string name() const = 0;

    virtual BackendCapabilities capabilities() const = 0;

    virtual std::unique_ptr<IInputInjector> createInputInjector() = 0;
    virtual std::unique_ptr<IInputCapture> createInputCapture() = 0;
    virtual std::unique_ptr<IClipboard> createClipboard() = 0;
    virtual std::unique_ptr<IScreenLayout> createScreenLayout() = 0;
    virtual std::unique_ptr<IGlobalHotkey> createGlobalHotkey() = 0;
};

// Select a backend for the current session.
//
// Linux selection order:
//   1. DESKMESH_BACKEND=x11|wayland|null overrides auto-detection
//      (intended for tests and explicit embedding, e.g. XWayland).
//   2. XDG_SESSION_TYPE/WAYLAND_DISPLAY indicate Wayland; the Wayland backend
//      is tried and, if unavailable, selection falls back to X11.
//   3. X11 when DISPLAY is set and a connection can be opened.
//   4. The null backend, so callers can always rely on a non-null object.
//
// Windows selects the "windows" backend unless DESKMESH_BACKEND=null is set
// (or the process is attached to a non-interactive window station such as a
// service). macOS selects "macos" unless DESKMESH_BACKEND=null is set.
// DESKMESH_BACKEND=windows|win32 and =macos|cocoa|darwin force the native
// backend on the corresponding platform; values for other platforms are
// ignored with a warning.
//
// The reason for the final choice is logged and available through
// backendSelectionReason().
DESKMESH_EXPORT std::unique_ptr<IBackend> createBackend();

// Name of the backend createBackend() would select right now.
DESKMESH_EXPORT std::string backendName();

// Human-readable explanation of the last selection decision.
DESKMESH_EXPORT std::string backendSelectionReason();

} // namespace deskmesh
