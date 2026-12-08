// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "deskmesh/log.h"

#include <cstdio>
#include <mutex>

namespace deskmesh {
namespace {

std::mutex g_logMutex;
LogCallback g_logCallback;

} // namespace

void setLogCallback(LogCallback callback)
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logCallback = std::move(callback);
}

void logMessage(LogLevel level, const std::string &message)
{
    LogCallback callback;
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        callback = g_logCallback;
    }

    if (callback) {
        callback(level, message);
        return;
    }

    std::fprintf(stderr, "[deskmesh] %s: %s\n", logLevelName(level), message.c_str());
}

} // namespace deskmesh
