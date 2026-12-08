// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "deskmesh/factory.h"

#include <memory>
#include <string>

namespace deskmesh::detail {

std::unique_ptr<IBackend> createNullBackend();

#if defined(_WIN32)

std::unique_ptr<IBackend> createWindowsBackend();

// False when the process is attached to a non-interactive window station
// (for example a Windows service), where input injection and hooks cannot
// reach the user's desktop. `reason` receives a diagnostic.
bool windowsSessionAvailable(std::string *reason);

#elif defined(__APPLE__)

std::unique_ptr<IBackend> createMacosBackend();

#else

std::unique_ptr<IBackend> createX11Backend();
std::unique_ptr<IBackend> createWaylandBackend();

// True when DISPLAY is set and a connection can be opened. `reason` receives
// a diagnostic when it is not.
bool x11DisplayAvailable(std::string *reason);

// True when a usable Wayland backend exists. In P0 this is always false; the
// reason explains whether libei was found at build time.
bool waylandBackendAvailable(std::string *reason);

#endif

} // namespace deskmesh::detail
