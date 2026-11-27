// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_ATOMIC_H
#define CO_ATOMIC_H

// Minimal coost-compatible atomic helpers used by the legacy compat layer.
// Implemented with GCC/Clang __atomic builtins; MSVC falls back to std::atomic.

#if defined(_MSC_VER)

#include <atomic>

enum memory_order_t {
    mo_relaxed = static_cast<int>(std::memory_order_relaxed),
    mo_consume = static_cast<int>(std::memory_order_consume),
    mo_acquire = static_cast<int>(std::memory_order_acquire),
    mo_release = static_cast<int>(std::memory_order_release),
    mo_acq_rel = static_cast<int>(std::memory_order_acq_rel),
    mo_seq_cst = static_cast<int>(std::memory_order_seq_cst),
};

template <typename T>
inline T atomic_load(T* p, memory_order_t mo = mo_seq_cst) {
    return reinterpret_cast<std::atomic<T>*>(p)->load(static_cast<std::memory_order>(mo));
}

template <typename T, typename V>
inline void atomic_store(T* p, V v, memory_order_t mo = mo_seq_cst) {
    reinterpret_cast<std::atomic<T>*>(p)->store(static_cast<T>(v), static_cast<std::memory_order>(mo));
}

template <typename T, typename O, typename V>
inline T atomic_cas(T* p, O o, V v, memory_order_t smo = mo_seq_cst, memory_order_t fmo = mo_seq_cst) {
    T expected = static_cast<T>(o);
    reinterpret_cast<std::atomic<T>*>(p)->compare_exchange_strong(
        expected, static_cast<T>(v), static_cast<std::memory_order>(smo),
        static_cast<std::memory_order>(fmo));
    return expected;
}

#else

enum memory_order_t {
    mo_relaxed = __ATOMIC_RELAXED,
    mo_consume = __ATOMIC_CONSUME,
    mo_acquire = __ATOMIC_ACQUIRE,
    mo_release = __ATOMIC_RELEASE,
    mo_acq_rel = __ATOMIC_ACQ_REL,
    mo_seq_cst = __ATOMIC_SEQ_CST,
};

template <typename T>
inline T atomic_load(T* p, memory_order_t mo = mo_seq_cst) {
    return __atomic_load_n(p, mo);
}

template <typename T, typename V>
inline void atomic_store(T* p, V v, memory_order_t mo = mo_seq_cst) {
    __atomic_store_n(p, static_cast<T>(v), mo);
}

template <typename T, typename O, typename V>
inline T atomic_cas(T* p, O o, V v, memory_order_t smo = mo_seq_cst, memory_order_t fmo = mo_seq_cst) {
    T expected = static_cast<T>(o);
    __atomic_compare_exchange_n(p, &expected, static_cast<T>(v), false, smo, fmo);
    return expected;
}

#endif

#endif // CO_ATOMIC_H
