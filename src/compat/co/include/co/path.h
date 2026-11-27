// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_PATH_H
#define CO_PATH_H

#include "def.h"
#include "fastring.h"
#include <utility>

namespace path {

fastring join(const fastring& a, const fastring& b);
fastring join(const char* a, const char* b);
fastring join(const fastring& a, const char* b);
fastring join(const char* a, const fastring& b);

std::pair<fastring, fastring> split(const fastring& p);
std::pair<fastring, fastring> split(const char* p);

fastring dir(const fastring& p);
fastring dir(const char* p);

fastring ext(const fastring& p);
fastring ext(const char* p);

} // namespace path

#endif // CO_PATH_H
