// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_LOG_H
#define CO_LOG_H

#include "def.h"
#include "flag.h"
#include "atomic.h"

#include <iostream>
#include <string>

// Minimal coost-compatible logging shim.
// compat code uses `log::xx::g_minLogLevel` and the DLOG/LOG/WLOG/ELOG macros.
// The `_xx` wrapper matches coost and avoids clashing with the global math `log`.
namespace _xx {
namespace log {
namespace xx {

enum LogLevel {
    debug = 0,
    info = 1,
    warning = 2,
    error = 3,
    fatal = 4,
};

inline LogLevel g_minLogLevel = warning;

} // namespace xx
} // namespace log
} // namespace _xx

using namespace _xx;

#ifndef DLOG
#  define DLOG if (::_xx::log::xx::g_minLogLevel <= ::_xx::log::xx::debug) std::cout
#endif
#ifndef LOG
#  define LOG if (::_xx::log::xx::g_minLogLevel <= ::_xx::log::xx::info) std::cout
#endif
#ifndef WLOG
#  define WLOG if (::_xx::log::xx::g_minLogLevel <= ::_xx::log::xx::warning) std::cout
#endif
#ifndef ELOG
#  define ELOG if (::_xx::log::xx::g_minLogLevel <= ::_xx::log::xx::error) std::cerr
#endif
#ifndef FLOG
#  define FLOG if (::_xx::log::xx::g_minLogLevel <= ::_xx::log::xx::fatal) std::cerr
#endif

#ifndef DLOG_IF
#  define DLOG_IF(cond) if (cond) DLOG
#endif
#ifndef LOG_IF
#  define LOG_IF(cond) if (cond) LOG
#endif
#ifndef WLOG_IF
#  define WLOG_IF(cond) if (cond) WLOG
#endif
#ifndef ELOG_IF
#  define ELOG_IF(cond) if (cond) ELOG
#endif
#ifndef FLOG_IF
#  define FLOG_IF(cond) if (cond) FLOG
#endif

DEC_bool(log_detail);

#endif // CO_LOG_H
