// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_LRU_MAP_H
#define CO_LRU_MAP_H

#include "def.h"

#include <list>
#include <unordered_map>
#include <utility>

namespace co {

template <typename K, typename V, typename Hash = std::hash<K>,
          typename Eq = std::equal_to<K>>
class lru_map {
  public:
    using entry = std::pair<K, V>;
    using list_type = std::list<entry>;
    using iterator = typename list_type::iterator;
    using const_iterator = typename list_type::const_iterator;
    using map_type = std::unordered_map<K, iterator, Hash, Eq>;

    explicit lru_map(size_t capacity = 1024) : _capacity(capacity) {}

    iterator find(const K& key) {
        auto it = _index.find(key);
        if (it == _index.end()) return end();
        // move to front (most recently used)
        _list.splice(_list.begin(), _list, it->second);
        return _list.begin();
    }

    void insert(const K& key, const V& value) {
        auto it = _index.find(key);
        if (it != _index.end()) {
            it->second->second = value;
            _list.splice(_list.begin(), _list, it->second);
            return;
        }
        if (_capacity > 0 && _list.size() >= _capacity) {
            auto last = std::prev(_list.end());
            _index.erase(last->first);
            _list.pop_back();
        }
        _list.emplace_front(key, value);
        _index[key] = _list.begin();
    }

    void erase(iterator it) {
        if (it == end()) return;
        _index.erase(it->first);
        _list.erase(it);
    }

    void erase(const K& key) {
        auto it = _index.find(key);
        if (it == _index.end()) return;
        _list.erase(it->second);
        _index.erase(it);
    }

    void clear() {
        _list.clear();
        _index.clear();
    }

    size_t size() const { return _list.size(); }
    bool empty() const { return _list.empty(); }

    iterator begin() { return _list.begin(); }
    iterator end() { return _list.end(); }
    const_iterator begin() const { return _list.begin(); }
    const_iterator end() const { return _list.end(); }

  private:
    list_type _list;
    map_type _index;
    size_t _capacity;
};

} // namespace co

#endif // CO_LRU_MAP_H
