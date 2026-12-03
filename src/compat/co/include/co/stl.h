// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_STL_H
#define CO_STL_H

#include "def.h"
#include "fastring.h"
#include "fastream.h"

#include <vector>
#include <list>
#include <map>
#include <unordered_map>
#include <memory>
#include <functional>
#include <cstring>

namespace co {

// coost-compatible vector: like std::vector, but pop_back() returns the
// removed element and remove(n) replaces the nth element with the last one.
template <typename T, typename Alloc = std::allocator<T>>
class vector : public std::vector<T, Alloc> {
    using Base = std::vector<T, Alloc>;

  public:
    using Base::Base;
    using Base::operator=;

    vector() = default;
    vector(const vector&) = default;
    vector(vector&&) noexcept = default;
    vector& operator=(const vector&) = default;
    vector& operator=(vector&&) noexcept = default;

    T pop_back() {
        T x(std::move(this->back()));
        Base::pop_back();
        return x;
    }

    void remove_back() {
        if (!this->empty()) Base::pop_back();
    }

    // Remove the nth element, moving the last element into its place.
    void remove(size_t n) {
        if (n >= this->size()) return;
        if (n + 1 != this->size()) {
            (*this)[n] = std::move(this->back());
        }
        Base::pop_back();
    }
};

template <typename T, typename Alloc = std::allocator<T>>
using list = std::list<T, Alloc>;

template <typename V, typename Alloc = std::allocator<std::pair<const int32, V>>>
using int32_map = std::map<int32, V, std::less<int32>, Alloc>;

struct CStrLess {
    bool operator()(const char* a, const char* b) const {
        return std::strcmp(a, b) < 0;
    }
};

struct CStrHash {
    size_t operator()(const char* s) const {
        size_t h = 0;
        for (; *s; ++s) h = h * 131 + static_cast<size_t>(*s);
        return h;
    }
};

struct CStrEqual {
    bool operator()(const char* a, const char* b) const {
        return std::strcmp(a, b) == 0;
    }
};

template <typename V>
using cstr_map = std::map<const char*, V, CStrLess>;

template <typename V>
using cstr_hash_map = std::unordered_map<const char*, V, CStrHash, CStrEqual>;

namespace detail {

template <typename K, typename V>
struct map_type {
    using type = std::map<K, V, std::less<K>>;
};

template <typename V>
struct map_type<const char*, V> {
    using type = std::map<const char*, V, CStrLess>;
};

} // namespace detail

template <typename K, typename V>
using map = typename detail::map_type<K, V>::type;

template <typename K, typename V, typename Hash = std::hash<K>,
          typename Eq = std::equal_to<K>,
          typename Alloc = std::allocator<std::pair<const K, V>>>
using hash_map = std::unordered_map<K, V, Hash, Eq, Alloc>;

template <typename T>
using stl_allocator = std::allocator<T>;

} // namespace co

#include "lru_map.h"

#endif // CO_STL_H
