// SPDX-FileCopyrightText: 2025-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef LOGGING_LEVEL_H
#define LOGGING_LEVEL_H

#include <cstdint>

// wingdi.h（随 <windows.h> 进来）把 ERROR 定义成 0，会把下面的枚举项变成
// `0 = 0x3F`。这个宏在本工程的日志代码里没有用处，直接清掉。
#ifdef ERROR
#undef ERROR
#endif

namespace Logging {

//! Logging level
enum class Level : uint8_t
{
    NONE  = 0x00,   //!< Log nothing
    FATAL = 0x1F,   //!< Log fatal errors
    ERROR = 0x3F,   //!< Log errors
    WARN  = 0x7F,   //!< Log warnings
    INFO  = 0x9F,   //!< Log information
    DEBUG = 0xBF,   //!< Log debug
    ALL   = 0xFF    //!< Log everything
};

//! Stream output: Logging level
/*!
    \param stream - Output stream
    \param level - Logging level
    \return Output stream
*/
template <class TOutputStream>
TOutputStream& operator<<(TOutputStream& stream, Level level);

} // namespace Logging

#include "level.inl"

#endif // LOGGING_LEVEL_H
