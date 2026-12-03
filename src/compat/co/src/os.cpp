// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "co/os.h"

#include <cstdlib>

namespace os {

fastring homedir() {
#if defined(_WIN32) || defined(__WIN32__) || defined(WIN32)
    const char* h = std::getenv("USERPROFILE");
    if (!h) h = std::getenv("HOMEPATH");
#else
    const char* h = std::getenv("HOME");
#endif
    return fastring(h ? h : "");
}

} // namespace os
