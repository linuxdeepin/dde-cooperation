// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_STR_H
#define CO_STR_H

#include "def.h"
#include "fastring.h"
#include "stl.h"

#include <vector>

namespace str {

co::vector<fastring> split(const fastring& s, char delim);
co::vector<fastring> split(const char* s, char delim);

} // namespace str

#endif // CO_STR_H
