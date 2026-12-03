// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_RAND_H
#define CO_RAND_H

#include "def.h"
#include "fastring.h"

namespace co {

fastring randstr(int len);
fastring randstr(const char* charset, int len);

} // namespace co

#endif // CO_RAND_H
