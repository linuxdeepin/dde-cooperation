// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_BYTE_ORDER_H
#define CO_BYTE_ORDER_H

#include "def.h"

#include <cstdint>

#if defined(_WIN32) || defined(__WIN32__) || defined(WIN32)
#  include <winsock2.h>
#  pragma comment(lib, "ws2_32.lib")
#else
#  include <arpa/inet.h>
#endif

inline uint16 ntoh16(uint16 v) { return ntohs(v); }
inline uint16 hton16(uint16 v) { return htons(v); }
inline uint32 ntoh32(uint32 v) { return ntohl(v); }
inline uint32 hton32(uint32 v) { return htonl(v); }

inline uint64 ntoh64(uint64 v) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return v;
#else
    return ((v & 0xFF00000000000000ULL) >> 56) |
           ((v & 0x00FF000000000000ULL) >> 40) |
           ((v & 0x0000FF0000000000ULL) >> 24) |
           ((v & 0x000000FF00000000ULL) >> 8) |
           ((v & 0x00000000FF000000ULL) << 8) |
           ((v & 0x0000000000FF0000ULL) << 24) |
           ((v & 0x000000000000FF00ULL) << 40) |
           ((v & 0x00000000000000FFULL) << 56);
#endif
}

inline uint64 hton64(uint64 v) { return ntoh64(v); }

#endif // CO_BYTE_ORDER_H
