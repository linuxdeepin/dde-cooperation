// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_TIME_H
#define CO_TIME_H

#include "def.h"

#include <chrono>
#include <thread>

namespace co {

class Timer {
  public:
    Timer() : _start(std::chrono::steady_clock::now()) {}

    int64 ms() const {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - _start)
            .count();
    }

    int64 sec() const {
        return std::chrono::duration_cast<std::chrono::seconds>(
                   std::chrono::steady_clock::now() - _start)
            .count();
    }

    void restart() { _start = std::chrono::steady_clock::now(); }

  private:
    std::chrono::steady_clock::time_point _start;
};

} // namespace co

namespace _xx {
namespace sleep {

inline void ms(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

inline void sec(int s) {
    std::this_thread::sleep_for(std::chrono::seconds(s));
}

} // namespace sleep
} // namespace _xx

using namespace _xx;

#endif // CO_TIME_H
