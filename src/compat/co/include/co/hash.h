// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_HASH_H
#define CO_HASH_H

#include "fastring.h"

fastring base64_encode(const fastring& s);
fastring base64_encode(const char* s);
fastring base64_decode(const fastring& s);
fastring base64_decode(const char* s);

#endif // CO_HASH_H
