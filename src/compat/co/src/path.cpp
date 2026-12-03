// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "co/path.h"

#include <cstring>

namespace path {

static fastring do_join(const char* a, const char* b) {
    if (!a || a[0] == '\0') return fastring(b ? b : "");
    if (!b || b[0] == '\0') return fastring(a);
    fastring result(a);
    size_t alen = std::strlen(a);
    if (a[alen - 1] != '/' && b[0] != '/') {
        result.append('/');
    } else if (a[alen - 1] == '/' && b[0] == '/') {
        result.str().pop_back();
    }
    result.append(b);
    return result;
}

fastring join(const fastring& a, const fastring& b) { return do_join(a.c_str(), b.c_str()); }
fastring join(const char* a, const char* b) { return do_join(a, b); }
fastring join(const fastring& a, const char* b) { return do_join(a.c_str(), b); }
fastring join(const char* a, const fastring& b) { return do_join(a, b.c_str()); }

std::pair<fastring, fastring> split(const fastring& p) { return split(p.c_str()); }
std::pair<fastring, fastring> split(const char* p) {
    if (!p || p[0] == '\0') return {fastring(), fastring()};
    fastring s(p);
    size_t pos = s.str().find_last_of('/');
    if (pos == std::string::npos) return {fastring(), s};
    return {fastring(s.str().substr(0, pos)), fastring(s.str().substr(pos + 1))};
}

fastring dir(const fastring& p) { return split(p).first; }
fastring dir(const char* p) { return split(p).first; }

fastring ext(const fastring& p) { return ext(p.c_str()); }
fastring ext(const char* p) {
    if (!p) return fastring();
    fastring s(p);
    size_t dot = s.str().find_last_of('.');
    size_t sep = s.str().find_last_of('/');
    if (dot == std::string::npos) return fastring();
    if (sep != std::string::npos && dot < sep) return fastring();
    return fastring(s.str().substr(dot));
}

} // namespace path
