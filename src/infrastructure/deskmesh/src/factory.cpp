// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "backends.h"
#include "common/util.h"
#include "deskmesh/log.h"

#include <mutex>
#include <string>

namespace deskmesh {
namespace {

std::mutex g_reasonMutex;
std::string g_lastReason;

void storeReason(const std::string &reason)
{
    std::lock_guard<std::mutex> lock(g_reasonMutex);
    g_lastReason = reason;
}

#if defined(_WIN32)

enum class BackendKind {
    Windows,
    Null
};

const char *kindName(BackendKind kind)
{
    switch (kind) {
    case BackendKind::Windows: return "windows";
    case BackendKind::Null: return "null";
    }
    return "null";
}

BackendKind selectKind(std::string *reason)
{
    const std::string forced = detail::getEnv("DESKMESH_BACKEND");
    if (!forced.empty()) {
        const std::string lowered = detail::toLowerAscii(forced);
        if (lowered == "windows" || lowered == "win32") {
            *reason = "forced by DESKMESH_BACKEND=" + lowered;
            return BackendKind::Windows;
        }
        if (lowered == "null") {
            *reason = "forced by DESKMESH_BACKEND=null";
            return BackendKind::Null;
        }
        logMessage(LogLevel::Warning,
                   "Ignoring DESKMESH_BACKEND value '" + forced
                       + "' on Windows (expected windows|win32|null)");
    }

    std::string sessionReason;
    if (!detail::windowsSessionAvailable(&sessionReason)) {
        *reason = "no usable Windows desktop: " + sessionReason;
        return BackendKind::Null;
    }

    *reason = "Windows desktop session is available";
    return BackendKind::Windows;
}

#elif defined(__APPLE__)

enum class BackendKind {
    MacOs,
    Null
};

const char *kindName(BackendKind kind)
{
    switch (kind) {
    case BackendKind::MacOs: return "macos";
    case BackendKind::Null: return "null";
    }
    return "null";
}

BackendKind selectKind(std::string *reason)
{
    const std::string forced = detail::getEnv("DESKMESH_BACKEND");
    if (!forced.empty()) {
        const std::string lowered = detail::toLowerAscii(forced);
        if (lowered == "macos" || lowered == "cocoa" || lowered == "darwin") {
            *reason = "forced by DESKMESH_BACKEND=" + lowered;
            return BackendKind::MacOs;
        }
        if (lowered == "null") {
            *reason = "forced by DESKMESH_BACKEND=null";
            return BackendKind::Null;
        }
        logMessage(LogLevel::Warning,
                   "Ignoring DESKMESH_BACKEND value '" + forced
                       + "' on macOS (expected macos|cocoa|darwin|null)");
    }

    *reason = "macOS session is available";
    return BackendKind::MacOs;
}

#else

enum class BackendKind {
    X11,
    Wayland,
    Null
};

const char *kindName(BackendKind kind)
{
    switch (kind) {
    case BackendKind::X11: return "x11";
    case BackendKind::Wayland: return "wayland";
    case BackendKind::Null: return "null";
    }
    return "null";
}

BackendKind selectKind(std::string *reason)
{
    const std::string forced = detail::getEnv("DESKMESH_BACKEND");
    if (!forced.empty()) {
        const std::string lowered = detail::toLowerAscii(forced);
        if (lowered == "x11") {
            *reason = "forced by DESKMESH_BACKEND=x11";
            return BackendKind::X11;
        }
        if (lowered == "wayland") {
            *reason = "forced by DESKMESH_BACKEND=wayland";
            return BackendKind::Wayland;
        }
        if (lowered == "null") {
            *reason = "forced by DESKMESH_BACKEND=null";
            return BackendKind::Null;
        }
        logMessage(LogLevel::Warning,
                   "Ignoring unknown DESKMESH_BACKEND value: " + forced);
    }

    const bool waylandSession = detail::envEqualsNoCase("XDG_SESSION_TYPE", "wayland")
        || detail::envIsSet("WAYLAND_DISPLAY");

    if (waylandSession) {
        std::string why;
        if (detail::waylandBackendAvailable(&why)) {
            *reason = "Wayland session detected and backend available";
            return BackendKind::Wayland;
        }

        *reason = std::string("Wayland session detected but backend unavailable (")
            + why + "); falling back to X11";
    }

    std::string displayReason;
    if (detail::x11DisplayAvailable(&displayReason)) {
        if (reason->empty())
            *reason = "X11 display is available";
        else
            *reason += "; X11 display is available";
        return BackendKind::X11;
    }

    std::string message = "no usable backend";
    if (!reason->empty())
        message += ": " + *reason;
    message += "; X11 unavailable: " + displayReason;
    *reason = message;
    return BackendKind::Null;
}

#endif

} // namespace

std::unique_ptr<IBackend> createBackend()
{
    std::string reason;
    const BackendKind kind = selectKind(&reason);
    storeReason(reason);

    logMessage(LogLevel::Info, std::string("selected backend '") + kindName(kind)
                                   + "': " + reason);

    switch (kind) {
#if defined(_WIN32)
    case BackendKind::Windows: return detail::createWindowsBackend();
#elif defined(__APPLE__)
    case BackendKind::MacOs: return detail::createMacosBackend();
#else
    case BackendKind::X11: return detail::createX11Backend();
    case BackendKind::Wayland: return detail::createWaylandBackend();
#endif
    case BackendKind::Null: break;
    }
    return detail::createNullBackend();
}

std::string backendName()
{
    std::string reason;
    const BackendKind kind = selectKind(&reason);
    storeReason(reason);
    return kindName(kind);
}

std::string backendSelectionReason()
{
    std::lock_guard<std::mutex> lock(g_reasonMutex);
    return g_lastReason;
}

} // namespace deskmesh
