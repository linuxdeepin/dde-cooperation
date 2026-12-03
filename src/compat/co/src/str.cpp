// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "co/str.h"

namespace str {

co::vector<fastring> split(const fastring& s, char delim) {
    return split(s.c_str(), delim);
}

co::vector<fastring> split(const char* s, char delim) {
    co::vector<fastring> result;
    if (!s) return result;
    fastring current;
    for (const char* p = s; *p; ++p) {
        if (*p == delim) {
            result.push_back(current);
            current.clear();
        } else {
            current.append(*p);
        }
    }
    result.push_back(current);
    return result;
}

} // namespace str
