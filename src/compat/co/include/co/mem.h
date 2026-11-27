// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_MEM_H
#define CO_MEM_H

#include "def.h"

#include <cstdlib>
#include <utility>

namespace co {

inline void* alloc(size_t n) { return std::malloc(n); }
inline void free(void* p) { std::free(p); }

template <typename T, typename... Args>
T* make(Args&&... args) {
    return new T(std::forward<Args>(args)...);
}

template <typename T>
void del(T* p) {
    delete p;
}

} // namespace co

#endif // CO_MEM_H
