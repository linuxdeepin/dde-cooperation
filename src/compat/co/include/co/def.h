// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_DEF_H
#define CO_DEF_H

#include <cstdint>
#include <cstddef>

typedef int8_t   int8;
typedef int16_t  int16;
typedef int32_t  int32;
typedef int64_t  int64;
typedef uint8_t  uint8;
typedef uint16_t uint16;
typedef uint32_t uint32;
typedef uint64_t uint64;

#ifndef unlikely
#if defined(_MSC_VER)
// MSVC 没有 __builtin_expect
#define unlikely(x)  (x)
#else
#define unlikely(x)  __builtin_expect(!!(x), 0)
#endif
#endif
#ifndef likely
#if defined(_MSC_VER)
#define likely(x)    (x)
#else
#define likely(x)    __builtin_expect(!!(x), 1)
#endif
#endif

#define DISALLOW_COPY_AND_ASSIGN(TypeName) \
    TypeName(const TypeName&) = delete;    \
    TypeName& operator=(const TypeName&) = delete

#define __coapi

#endif // CO_DEF_H
