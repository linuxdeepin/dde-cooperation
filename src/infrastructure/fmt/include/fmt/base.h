// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef FMT_BASE_H
#define FMT_BASE_H

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

#ifndef FMT_VERSION
#define FMT_VERSION 100200
#endif

#ifndef FMT_USE_NONTYPE_TEMPLATE_ARGS
#define FMT_USE_NONTYPE_TEMPLATE_ARGS 0
#endif

namespace fmt {

using string_view = std::string_view;

class format_error : public std::runtime_error
{
public:
    explicit format_error(const std::string& msg) : std::runtime_error(msg) {}
    explicit format_error(const char* msg) : std::runtime_error(msg) {}
};

namespace detail_exported {

template <typename Char, size_t N>
struct fixed_string
{
    Char data[N];
    constexpr fixed_string(const Char (&s)[N])
    {
        for (size_t i = 0; i < N; ++i)
            data[i] = s[i];
    }
};

} // namespace detail_exported

namespace detail {

template <typename Char, typename T>
struct named_arg
{
    const Char* name;
    const T& value;

    named_arg(const Char* n, const T& v) : name(n), value(v) {}
};

#if FMT_USE_NONTYPE_TEMPLATE_ARGS
template <typename T, typename Char, size_t N, detail_exported::fixed_string<Char, N> Str>
struct statically_named_arg
{
    static constexpr const Char* name = Str.data;
    const T& value;
    statically_named_arg(const T& v) : value(v) {}
};
#endif

} // namespace detail

namespace literals {
// Empty namespace – present so `using namespace fmt::literals;` compiles.
} // namespace literals

} // namespace fmt

#endif // FMT_BASE_H
