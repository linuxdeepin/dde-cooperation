// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef FMT_FORMAT_H
#define FMT_FORMAT_H

#include "fmt/core.h"

#include <cmath>
#include <cstdio>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace fmt {

// ---------------------------------------------------------------------------
// Forward declarations (defined in format.cpp)
// ---------------------------------------------------------------------------

std::string vformat(string_view fmtstr, format_args args);
void vprint(string_view fmtstr, format_args args);
void vprint(std::ostream& stream, string_view fmtstr, format_args args);

// ---------------------------------------------------------------------------
// memory_buffer — minimal writable buffer (wraps std::string)
// ---------------------------------------------------------------------------

class memory_buffer
{
public:
    using value_type = char;

    memory_buffer() = default;

    void push_back(char c) { buf_.push_back(c); }
    void append(const char* s, size_t n) { buf_.append(s, n); }
    void clear() { buf_.clear(); }
    size_t size() const { return buf_.size(); }
    const char* data() const { return buf_.data(); }
    std::string str() const { return buf_; }

private:
    std::string buf_;
};

// ---------------------------------------------------------------------------
// Internal helpers declared here, defined in format.cpp
// ---------------------------------------------------------------------------

namespace detail {

struct format_spec
{
    char fill = ' ';
    char align = 0;   // '<', '>', '^', 0
    char sign = 0;    // '+', '-', ' ', 0
    bool alt = false; // '#'
    bool zero = false;
    int width = 0;
    int precision = -1;
    char type = 0;
};

format_spec parse_format_spec(std::string_view spec);
std::string apply_spec(std::string_view content, const format_spec& spec);

// Convenience overload for callers that keep the raw format spec string.
inline std::string apply_spec(std::string_view content, std::string_view spec)
{
    return apply_spec(content, parse_format_spec(spec));
}

std::string format_integer(unsigned long long value, bool negative, std::string_view spec);
std::string format_double(double value, std::string_view spec);

template <typename T>
std::string to_fmt_string(const T& value)
{
    using D = std::decay_t<T>;
    if constexpr (std::is_same_v<D, std::string_view>)
    {
        return std::string(value);
    }
    else if constexpr (std::is_same_v<D, std::string>)
    {
        return value;
    }
    else if constexpr (std::is_same_v<D, const char*> || std::is_same_v<D, char*>)
    {
        return value ? value : "";
    }
    else if constexpr (std::is_floating_point_v<D>)
    {
        return format_double(static_cast<double>(value), std::string_view());
    }
    else if constexpr (std::is_integral_v<D>)
    {
        return std::to_string(value);
    }
    else
    {
        return value.string();
    }
}

} // namespace detail

// ---------------------------------------------------------------------------
// formatter<T> — primary template (hard fail: no format method)
// ---------------------------------------------------------------------------

template <typename T, typename Char = char>
struct formatter;

// ---------------------------------------------------------------------------
// formatter<std::string_view> — generic string formatter
// Its template format() accepts any convertible type, which is required
// by consumer specializations that delegate with formatter<string_view>::format(...)
// ---------------------------------------------------------------------------

template <typename Char>
struct formatter<std::string_view, Char>
{
    std::string_view spec_;

    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }

    template <typename T, typename FormatContext>
    auto format(const T& value, FormatContext& ctx) const
    {
        std::string s = detail::to_fmt_string(value);
        if (!spec_.empty())
            s = detail::apply_spec(s, spec_);
        auto it = ctx.out();
        for (char c : s)
            *it++ = c;
        return it;
    }
};

template <typename Char>
struct formatter<std::string, Char> : formatter<std::string_view, Char>
{
};

template <typename Char>
struct formatter<const char*, Char> : formatter<std::string_view, Char>
{
};

template <typename Char>
struct formatter<char*, Char> : formatter<std::string_view, Char>
{
};

// ---------------------------------------------------------------------------
// formatter<bool>
// ---------------------------------------------------------------------------

template <typename Char>
struct formatter<bool, Char>
{
    std::string_view spec_;

    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }

    template <typename FormatContext>
    auto format(bool value, FormatContext& ctx) const
    {
        std::string s;
        char t = spec_.empty() ? 0 : detail::parse_format_spec(spec_).type;
        if (t == 'd' || t == 'x' || t == 'X' || t == 'o' || t == 'b')
            s = detail::format_integer(value ? 1ull : 0ull, false, spec_);
        else
            s = value ? "true" : "false";
        if (!spec_.empty() && t == 0)
            s = detail::apply_spec(s, spec_);
        auto it = ctx.out();
        for (char c : s)
            *it++ = c;
        return it;
    }
};

// ---------------------------------------------------------------------------
// formatter<char>
// ---------------------------------------------------------------------------

template <typename Char>
struct formatter<char, Char>
{
    std::string_view spec_;

    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }

    template <typename FormatContext>
    auto format(char value, FormatContext& ctx) const
    {
        char t = spec_.empty() ? 0 : detail::parse_format_spec(spec_).type;
        std::string s;
        if (t == 'd' || t == 'x' || t == 'X' || t == 'o' || t == 'b')
        {
            unsigned long long uv = static_cast<unsigned char>(value);
            s = detail::format_integer(uv, false, spec_);
        }
        else if (t == 'c' || t == 0)
        {
            s = std::string(1, value);
            if (!spec_.empty())
                s = detail::apply_spec(s, spec_);
        }
        else
        {
            s = std::string(1, value);
            s = detail::apply_spec(s, spec_);
        }
        auto it = ctx.out();
        for (char c : s)
            *it++ = c;
        return it;
    }
};

// ---------------------------------------------------------------------------
// formatter<signed integral types>
// ---------------------------------------------------------------------------

template <typename Char>
struct formatter<signed char, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(signed char value, FormatContext& ctx) const
    {
        long long v = value;
        unsigned long long uv = v < 0 ? static_cast<unsigned long long>(-(v + 1)) + 1 : static_cast<unsigned long long>(v);
        std::string s = detail::format_integer(uv, v < 0, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

template <typename Char>
struct formatter<short, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(short value, FormatContext& ctx) const
    {
        long long v = value;
        unsigned long long uv = v < 0 ? static_cast<unsigned long long>(-(v + 1)) + 1 : static_cast<unsigned long long>(v);
        std::string s = detail::format_integer(uv, v < 0, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

template <typename Char>
struct formatter<int, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(int value, FormatContext& ctx) const
    {
        long long v = value;
        unsigned long long uv = v < 0 ? static_cast<unsigned long long>(-(v + 1)) + 1 : static_cast<unsigned long long>(v);
        std::string s = detail::format_integer(uv, v < 0, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

template <typename Char>
struct formatter<long, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(long value, FormatContext& ctx) const
    {
        long long v = value;
        unsigned long long uv = v < 0 ? static_cast<unsigned long long>(-(v + 1)) + 1 : static_cast<unsigned long long>(v);
        std::string s = detail::format_integer(uv, v < 0, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

template <typename Char>
struct formatter<long long, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(long long value, FormatContext& ctx) const
    {
        unsigned long long uv = value < 0 ? static_cast<unsigned long long>(-(value + 1)) + 1 : static_cast<unsigned long long>(value);
        std::string s = detail::format_integer(uv, value < 0, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

// ---------------------------------------------------------------------------
// formatter<unsigned integral types>
// ---------------------------------------------------------------------------

template <typename Char>
struct formatter<unsigned char, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(unsigned char value, FormatContext& ctx) const
    {
        std::string s = detail::format_integer(static_cast<unsigned long long>(value), false, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

template <typename Char>
struct formatter<unsigned short, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(unsigned short value, FormatContext& ctx) const
    {
        std::string s = detail::format_integer(static_cast<unsigned long long>(value), false, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

template <typename Char>
struct formatter<unsigned, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(unsigned value, FormatContext& ctx) const
    {
        std::string s = detail::format_integer(static_cast<unsigned long long>(value), false, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

template <typename Char>
struct formatter<unsigned long, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(unsigned long value, FormatContext& ctx) const
    {
        std::string s = detail::format_integer(static_cast<unsigned long long>(value), false, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

template <typename Char>
struct formatter<unsigned long long, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(unsigned long long value, FormatContext& ctx) const
    {
        std::string s = detail::format_integer(value, false, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

// ---------------------------------------------------------------------------
// formatter<float / double>
// ---------------------------------------------------------------------------

template <typename Char>
struct formatter<float, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(float value, FormatContext& ctx) const
    {
        std::string s = detail::format_double(static_cast<double>(value), spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

template <typename Char>
struct formatter<double, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(double value, FormatContext& ctx) const
    {
        std::string s = detail::format_double(value, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

// ---------------------------------------------------------------------------
// formatter<const void*> / formatter<void*>
// ---------------------------------------------------------------------------

template <typename Char>
struct formatter<const void*, Char>
{
    std::string_view spec_;
    constexpr auto parse(format_parse_context& ctx)
    {
        spec_ = std::string_view(&*ctx.begin(), static_cast<size_t>(ctx.end() - ctx.begin()));
        return ctx.end();
    }
    template <typename FormatContext>
    auto format(const void* value, FormatContext& ctx) const
    {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(value)));
        std::string s = buf;
        if (!spec_.empty())
            s = detail::apply_spec(s, spec_);
        auto it = ctx.out();
        for (char c : s) *it++ = c;
        return it;
    }
};

template <typename Char>
struct formatter<void*, Char> : formatter<const void*, Char>
{
};

// ---------------------------------------------------------------------------
// format() convenience wrapper
// ---------------------------------------------------------------------------

template <typename... T>
inline std::string format(format_string<T...> fmtstr, T&&... args)
{
    return vformat(fmtstr, make_format_args(args...));
}

template <typename... T>
inline void print(format_string<T...> fmtstr, T&&... args)
{
    vprint(fmtstr, make_format_args(args...));
}

// ---------------------------------------------------------------------------
// basic_format_arg::format_impl<T> — delegates to formatter<T>
// Must be defined after all formatter specializations above.
// ---------------------------------------------------------------------------

template <typename T>
inline void basic_format_arg::format_impl(const void* p, std::string& out, std::string_view spec)
{
    const T& value = *static_cast<const T*>(p);
    format_parse_context parse_ctx(spec);
    format_context ctx(out);
    formatter<T> f;
    parse_ctx.advance_to(f.parse(parse_ctx));
    ctx.advance_to(f.format(value, ctx));
}

} // namespace fmt

#endif // FMT_FORMAT_H
