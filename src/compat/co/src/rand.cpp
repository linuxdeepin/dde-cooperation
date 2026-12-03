// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "co/rand.h"

#include <random>

namespace co {

static const char default_charset[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";

fastring randstr(int len) {
    return randstr(default_charset, len);
}

fastring randstr(const char* charset, int len) {
    static thread_local std::random_device rd;
    static thread_local std::mt19937 gen(rd());
    fastring result;
    if (!charset || charset[0] == '\0' || len <= 0) return result;
    int charset_len = static_cast<int>(std::strlen(charset));
    std::uniform_int_distribution<int> dist(0, charset_len - 1);
    for (int i = 0; i < len; ++i) {
        result.append(charset[dist(gen)]);
    }
    return result;
}

} // namespace co
