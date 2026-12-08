// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Windows headers must be included before the public deskmesh headers in a
// translation unit, for the same reason as Xlib: they define many macros.
#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#    define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#    define _WIN32_WINNT 0x0601 // Windows 7: AddClipboardFormatListener, MOD_NOREPEAT
#endif
#ifndef UNICODE
#    define UNICODE
#endif
#ifndef _UNICODE
#    define _UNICODE
#endif

#include <windows.h>
