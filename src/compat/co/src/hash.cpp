// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "co/hash.h"

#include <cstring>

static const char base64_chars[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int base64_index(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

fastring base64_encode(const fastring& s) {
    return base64_encode(s.c_str());
}

fastring base64_encode(const char* s) {
    fastring result;
    if (!s) return result;
    size_t len = std::strlen(s);
    result.append((len + 2) / 3 * 4, '\0');
    size_t out = 0;
    for (size_t i = 0; i < len; i += 3) {
        unsigned int n = static_cast<unsigned char>(s[i]) << 16;
        if (i + 1 < len) n |= static_cast<unsigned char>(s[i + 1]) << 8;
        if (i + 2 < len) n |= static_cast<unsigned char>(s[i + 2]);

        result.str()[out++] = base64_chars[(n >> 18) & 0x3F];
        result.str()[out++] = base64_chars[(n >> 12) & 0x3F];
        result.str()[out++] = (i + 1 < len) ? base64_chars[(n >> 6) & 0x3F] : '=';
        result.str()[out++] = (i + 2 < len) ? base64_chars[n & 0x3F] : '=';
    }
    result.str().resize(out);
    return result;
}

fastring base64_decode(const fastring& s) {
    return base64_decode(s.c_str());
}

fastring base64_decode(const char* s) {
    fastring result;
    if (!s) return result;
    size_t len = std::strlen(s);
    int val = 0, bits = 0;
    for (size_t i = 0; i < len; ++i) {
        if (s[i] == '=') break;
        int idx = base64_index(s[i]);
        if (idx < 0) continue;
        val = (val << 6) | idx;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            result.append(static_cast<char>((val >> bits) & 0xFF));
        }
    }
    return result;
}
