// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_CO_H
#define CO_CO_H

#include "def.h"
#include "atomic.h"
#include "fastring.h"
#include "stl.h"
#include "log.h"
#include "flag.h"
#include "chan.h"
#include "time.h"

#include <chrono>
#include <thread>
#include <utility>
#include <functional>

namespace co {

inline void sleep(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

namespace now {

inline int64 ms() {
    auto tp = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               tp.time_since_epoch())
        .count();
}

} // namespace now

// Minimal wait_group stub (only used in Win32 remoteservice.cpp, being replaced)
class wait_group {
  public:
    void add(unsigned int) {}
    void done() {}
    void wait() {}
};

// Minimal scheduler stub (only used in Win32 remoteservice.cpp, being replaced)
struct scheduler {
    void go(std::function<void()>) {}
};

inline scheduler* next_sched() {
    static scheduler s;
    return &s;
}

} // namespace co

#endif // CO_CO_H
