// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_FASTRING_H
#define CO_FASTRING_H

#include "def.h"

#include <string>
#include <cstring>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <ostream>
#include <stdexcept>
#include <functional>

class fastream;

class fastring {
  public:
    static constexpr size_t npos = static_cast<size_t>(-1);

    fastring() = default;
    ~fastring() = default;

    fastring(const char* s) : _s(s ? s : "") {}
    fastring(const std::string& s) : _s(s) {}
    fastring(std::string&& s) noexcept : _s(std::move(s)) {}
    fastring(const fastring& s) = default;
    fastring(fastring&& s) noexcept = default;
    fastring& operator=(const fastring& s) = default;
    fastring& operator=(fastring&& s) noexcept = default;

    fastring(const char* s, size_t n) {
        if (s && n > 0) _s.assign(s, n);
    }

    fastring(size_t n, char c) : _s(n, c) {}

    char& operator[](size_t i) { return _s[i]; }
    const char& operator[](size_t i) const { return _s[i]; }

    char& back() { return _s.back(); }
    const char& back() const { return _s.back(); }

    void pop_back() { _s.pop_back(); }

    const char* c_str() const { return _s.c_str(); }
    const char* data() const { return _s.data(); }
    char* data() { return &_s[0]; }

    size_t size() const { return _s.size(); }
    size_t length() const { return _s.size(); }
    bool empty() const { return _s.empty(); }

    void clear() { _s.clear(); }
    void resize(size_t n) { _s.resize(n); }
    void reserve(size_t n) { _s.reserve(n); }

    size_t find(const fastring& s) const { return _s.find(s._s); }
    size_t find(const char* s) const { return _s.find(s ? s : ""); }
    size_t find(const char* s, size_t pos) const { return _s.find(s ? s : "", pos); }
    size_t find(char c) const { return _s.find(c); }

    size_t rfind(const fastring& s) const { return _s.rfind(s._s); }
    size_t rfind(const char* s) const { return _s.rfind(s ? s : ""); }
    size_t rfind(char c) const { return _s.rfind(c); }

    fastring substr(size_t pos = 0, size_t len = npos) const {
        return fastring(_s.substr(pos, len));
    }

    int compare(const fastring& s) const { return _s.compare(s._s); }
    int compare(const char* s) const { return _s.compare(s ? s : ""); }

    bool starts_with(const fastring& s) const {
        return _s.size() >= s._s.size() && std::memcmp(_s.data(), s._s.data(), s._s.size()) == 0;
    }
    bool starts_with(const char* s) const {
        if (!s) return false;
        size_t n = strlen(s);
        return _s.size() >= n && std::memcmp(_s.data(), s, n) == 0;
    }
    bool starts_with(char c) const { return !_s.empty() && _s[0] == c; }

    bool contains(char c) const { return _s.find(c) != std::string::npos; }
    bool contains(const char* s) const { return _s.find(s ? s : "") != std::string::npos; }
    bool contains(const fastring& s) const { return _s.find(s._s) != std::string::npos; }
    bool contains(const std::string& s) const { return _s.find(s) != std::string::npos; }

    size_t find_first_of(char c, size_t pos = 0) const { return _s.find_first_of(c, pos); }
    size_t find_first_of(const char* s, size_t pos = 0) const {
        return _s.find_first_of(s ? s : "", pos);
    }
    size_t find_first_of(const fastring& s, size_t pos = 0) const {
        return _s.find_first_of(s._s, pos);
    }
    size_t find_first_of(const std::string& s, size_t pos = 0) const {
        return _s.find_first_of(s, pos);
    }

    size_t find_first_not_of(char c, size_t pos = 0) const { return _s.find_first_not_of(c, pos); }
    size_t find_first_not_of(const char* s, size_t pos = 0) const {
        return _s.find_first_not_of(s ? s : "", pos);
    }
    size_t find_first_not_of(const fastring& s, size_t pos = 0) const {
        return _s.find_first_not_of(s._s, pos);
    }

    fastring& remove_prefix(const char* s) {
        size_t n = s ? strlen(s) : 0;
        if (n && starts_with(s)) _s.erase(0, n);
        return *this;
    }
    fastring& remove_prefix(const fastring& s) { return remove_prefix(s.c_str()); }
    fastring& remove_suffix(const char* s) {
        size_t n = s ? strlen(s) : 0;
        if (n && ends_with(s)) _s.resize(_s.size() - n);
        return *this;
    }
    fastring& remove_suffix(const fastring& s) { return remove_suffix(s.c_str()); }

    bool ends_with(const fastring& s) const {
        return _s.size() >= s._s.size() &&
               std::memcmp(_s.data() + _s.size() - s._s.size(), s._s.data(), s._s.size()) == 0;
    }
    bool ends_with(const char* s) const {
        if (!s) return false;
        size_t n = strlen(s);
        return _s.size() >= n && std::memcmp(_s.data() + _s.size() - n, s, n) == 0;
    }
    bool ends_with(char c) const { return !_s.empty() && _s.back() == c; }

    fastring& replace(const fastring& from, const fastring& to) {
        if (from.empty()) return *this;
        size_t pos = 0;
        while ((pos = _s.find(from._s, pos)) != std::string::npos) {
            _s.replace(pos, from._s.size(), to._s);
            pos += to._s.size();
        }
        return *this;
    }
    fastring& replace(const char* from, const char* to) {
        return replace(fastring(from ? from : ""), fastring(to ? to : ""));
    }

    fastring& append(const fastring& s) { _s += s._s; return *this; }
    fastring& append(const char* s) { if (s) _s += s; return *this; }
    fastring& append(const char* s, size_t n) { if (s && n) _s.append(s, n); return *this; }
    fastring& append(char c) { _s += c; return *this; }
    fastring& append(size_t n, char c) { _s.append(n, c); return *this; }

    fastring& operator<<(const fastring& s) { _s += s._s; return *this; }
    fastring& operator<<(const char* s) { if (s) _s += s; return *this; }
    fastring& operator<<(const std::string& s) { _s += s; return *this; }
    fastring& operator<<(char c) { _s += c; return *this; }
    fastring& operator<<(bool v) { _s += (v ? "true" : "false"); return *this; }
    template <typename T,
              typename = std::enable_if_t<std::is_integral_v<T> &&
                                          !std::is_same_v<T, bool> &&
                                          !std::is_same_v<T, char>>>
    fastring& operator<<(T v) { _s += std::to_string(v); return *this; }
    fastring& operator<<(double v) { _s += std::to_string(v); return *this; }

    fastring& operator+=(const fastring& s) { _s += s._s; return *this; }
    fastring& operator+=(const char* s) { if (s) _s += s; return *this; }
    fastring& operator+=(const std::string& s) { _s += s; return *this; }
    fastring& operator+=(char c) { _s += c; return *this; }

    fastring operator+(const fastring& s) const { fastring r = *this; r += s; return r; }
    fastring operator+(const char* s) const { fastring r = *this; if (s) r += s; return r; }
    fastring operator+(char c) const { fastring r = *this; r += c; return r; }

    fastring& operator=(const char* s) { _s = (s ? s : ""); return *this; }
    fastring& operator=(const std::string& s) { _s = s; return *this; }
    fastring& operator=(char c) { _s = c; return *this; }

    const std::string& str() const { return _s; }
    std::string& str() { return _s; }

  private:
    std::string _s;
};

inline bool operator==(const fastring& a, const fastring& b) { return a.compare(b) == 0; }
inline bool operator==(const fastring& a, const char* b) { return a.compare(b) == 0; }
inline bool operator==(const char* a, const fastring& b) { return b.compare(a) == 0; }
inline bool operator!=(const fastring& a, const fastring& b) { return a.compare(b) != 0; }
inline bool operator!=(const fastring& a, const char* b) { return a.compare(b) != 0; }
inline bool operator!=(const char* a, const fastring& b) { return b.compare(a) != 0; }
inline bool operator<(const fastring& a, const fastring& b) { return a.compare(b) < 0; }
inline bool operator<(const fastring& a, const char* b) { return a.compare(b) < 0; }
inline bool operator<(const char* a, const fastring& b) { return b.compare(a) > 0; }
inline bool operator>(const fastring& a, const fastring& b) { return a.compare(b) > 0; }
inline bool operator>(const fastring& a, const char* b) { return a.compare(b) > 0; }
inline bool operator>(const char* a, const fastring& b) { return b.compare(a) < 0; }
inline bool operator<=(const fastring& a, const fastring& b) { return a.compare(b) <= 0; }
inline bool operator>=(const fastring& a, const fastring& b) { return a.compare(b) >= 0; }

inline fastring operator+(const char* a, const fastring& b) {
    fastring r(a ? a : ""); r += b; return r;
}

inline std::ostream& operator<<(std::ostream& os, const fastring& s) {
    return os << s.c_str();
}

namespace std {
template <>
struct hash<fastring> {
    size_t operator()(const fastring& s) const {
        return std::hash<std::string>()(s.str());
    }
};
} // namespace std

#endif // CO_FASTRING_H
