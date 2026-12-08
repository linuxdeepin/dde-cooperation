// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "export.h"

#include <functional>
#include <string>

namespace deskmesh {

enum class LogLevel {
    Debug,
    Info,
    Warning,
    Error
};

inline const char *logLevelName(LogLevel level) noexcept
{
    switch (level) {
    case LogLevel::Debug: return "debug";
    case LogLevel::Info: return "info";
    case LogLevel::Warning: return "warning";
    case LogLevel::Error: return "error";
    }
    return "unknown";
}

// Receives library log records. The callback may be invoked from any internal
// thread and must not block. Passing an empty callback restores the default
// (one line per record on stderr).
using LogCallback = std::function<void(LogLevel level, const std::string &message)>;

// Install a process-wide log callback. This is safe to call at any time; the
// previous callback is replaced.
DESKMESH_EXPORT void setLogCallback(LogCallback callback);

// Emit a record through the current callback. Exposed so thin adapters can
// route their own diagnostics through the same sink.
DESKMESH_EXPORT void logMessage(LogLevel level, const std::string &message);

} // namespace deskmesh
