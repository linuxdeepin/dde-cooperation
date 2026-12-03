// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_CHAN_H
#define CO_CHAN_H

#include "def.h"

#include <queue>
#include <mutex>
#include <condition_variable>
#include <chrono>

namespace co {

template <typename T>
class chan {
  public:
    explicit chan(size_t capacity = 1, int timeout_ms = -1)
        : _capacity(capacity), _timeout(timeout_ms), _closed(false), _done(false) {}

    ~chan() { close(); }

    chan(const chan&) = delete;
    chan& operator=(const chan&) = delete;

    void operator<<(const T& x) {
        std::unique_lock<std::mutex> lk(_m);
        _done = false;
        if (_timeout >= 0) {
            if (!_cv_not_full.wait_for(lk, std::chrono::milliseconds(_timeout),
                                       [this] { return _q.size() < _capacity || _closed; })) {
                return; // timeout
            }
        } else {
            _cv_not_full.wait(lk, [this] { return _q.size() < _capacity || _closed; });
        }
        if (_closed) return;
        _q.push(x);
        _done = true;
        _cv_not_empty.notify_one();
    }

    void operator>>(T& x) {
        std::unique_lock<std::mutex> lk(_m);
        _done = false;
        if (_timeout >= 0) {
            if (!_cv_not_empty.wait_for(lk, std::chrono::milliseconds(_timeout),
                                        [this] { return !_q.empty() || _closed; })) {
                return; // timeout
            }
        } else {
            _cv_not_empty.wait(lk, [this] { return !_q.empty() || _closed; });
        }
        if (_q.empty()) return;
        x = std::move(_q.front());
        _q.pop();
        _done = true;
        _cv_not_full.notify_one();
    }

    // return true if the last read or write operation was done successfully,
    // false if it timed out or the channel was closed.
    bool done() {
        std::unique_lock<std::mutex> lk(_m);
        return _done;
    }

    void close() {
        std::unique_lock<std::mutex> lk(_m);
        _closed = true;
        _cv_not_full.notify_all();
        _cv_not_empty.notify_all();
    }

    bool empty() const {
        std::unique_lock<std::mutex> lk(_m);
        return _q.empty();
    }

    size_t size() const {
        std::unique_lock<std::mutex> lk(_m);
        return _q.size();
    }

  private:
    mutable std::mutex _m;
    std::condition_variable _cv_not_full;
    std::condition_variable _cv_not_empty;
    std::queue<T> _q;
    size_t _capacity;
    int _timeout;
    bool _closed;
    bool _done;
};

} // namespace co

#endif // CO_CHAN_H
