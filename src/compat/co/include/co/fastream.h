// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_FASTREAM_H
#define CO_FASTREAM_H

#include "fastring.h"
#include <string>

class fastream {
  public:
    fastream() = default;
    ~fastream() = default;

    fastream(const fastream&) = delete;
    fastream& operator=(const fastream&) = delete;
    fastream(fastream&&) = default;
    fastream& operator=(fastream&&) = default;

    fastream& operator<<(const char* s) { if (s) _buf += s; return *this; }
    fastream& operator<<(const fastring& s) { _buf += s.str(); return *this; }
    fastream& operator<<(const std::string& s) { _buf += s; return *this; }
    fastream& operator<<(char c) { _buf += c; return *this; }
    fastream& operator<<(bool v) { _buf += (v ? "true" : "false"); return *this; }
    template <typename T,
              typename = std::enable_if_t<std::is_integral_v<T> &&
                                          !std::is_same_v<T, bool> &&
                                          !std::is_same_v<T, char>>>
    fastream& operator<<(T v) { _buf += std::to_string(v); return *this; }
    fastream& operator<<(double v) { _buf += std::to_string(v); return *this; }

    fastring str() const { return fastring(_buf); }

    const std::string& buf() const { return _buf; }

  private:
    std::string _buf;
};

#endif // CO_FASTREAM_H
