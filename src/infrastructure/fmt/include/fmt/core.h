// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef FMT_CORE_H
#define FMT_CORE_H

#include "fmt/base.h"

#include <cstring>
#include <iterator>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace fmt {

// ---------------------------------------------------------------------------
// Forward declarations
// ---------------------------------------------------------------------------

class format_parse_context;
class format_context;
class wformat_context;

class basic_format_arg;
class format_args;

template <typename Context>
class dynamic_format_arg_store;

// ---------------------------------------------------------------------------
// format_parse_context — wraps a format-spec substring for formatter::parse()
// ---------------------------------------------------------------------------

class format_parse_context
{
public:
    explicit constexpr format_parse_context(std::string_view spec)
        : begin_(spec.begin()), end_(spec.end()) {}

    constexpr std::string_view::const_iterator begin() const { return begin_; }
    constexpr std::string_view::const_iterator end() const { return end_; }

    void advance_to(std::string_view::const_iterator /*it*/) {}

private:
    std::string_view::const_iterator begin_;
    std::string_view::const_iterator end_;
};

// ---------------------------------------------------------------------------
// format_context — output context passed to formatter::format()
// ---------------------------------------------------------------------------

class format_context
{
public:
    explicit format_context(std::string& buf) : buf_(buf) {}

    std::back_insert_iterator<std::string> out() { return std::back_inserter(buf_); }
    void advance_to(std::back_insert_iterator<std::string>) {}

private:
    std::string& buf_;
};

class wformat_context
{
public:
    explicit wformat_context(std::wstring& buf) : buf_(buf) {}

    std::back_insert_iterator<std::wstring> out() { return std::back_inserter(buf_); }
    void advance_to(std::back_insert_iterator<std::wstring>) {}

private:
    std::wstring& buf_;
};

// ---------------------------------------------------------------------------
// basic_format_arg — type-erased single argument
// ---------------------------------------------------------------------------

class basic_format_arg
{
public:
    basic_format_arg() = default;

    bool is_named() const { return name_ != nullptr; }
    const char* name() const { return name_; }
    explicit operator bool() const { return format_fn_ != nullptr; }

    void format(std::string& out, std::string_view spec) const
    {
        if (format_fn_)
            format_fn_(ptr_, out, spec);
    }

private:
    const void* ptr_ = nullptr;
    void (*format_fn_)(const void*, std::string&, std::string_view) = nullptr;
    const char* name_ = nullptr;

  public:
    // Create a positional arg referencing a value of type T.
    template <typename T>
    static basic_format_arg create(const T& value)
    {
        basic_format_arg a;
        a.ptr_ = static_cast<const void*>(&value);
        a.format_fn_ = &format_impl<T>;
        return a;
    }

    // Create a named arg.
    template <typename T>
    static basic_format_arg create_named(const char* name, const T& value)
    {
        basic_format_arg a = create(value);
        a.name_ = name;
        return a;
    }

    // Type-erased format dispatcher for built-in and custom types.
    template <typename T>
    static void format_impl(const void* p, std::string& out, std::string_view spec);

    friend class format_args;

    template <typename Context>
    friend class dynamic_format_arg_store;

    template <typename... T>
    friend format_args make_format_args(T&&... args);
};

// ---------------------------------------------------------------------------
// format_args — collection of type-erased arguments
// ---------------------------------------------------------------------------

class format_args
{
public:
    format_args() = default;

    void add(basic_format_arg arg)
    {
        if (arg.is_named())
            named_.push_back(arg);
        else
            positional_.push_back(arg);
    }

    const basic_format_arg* get(size_t index) const
    {
        if (index < positional_.size())
            return &positional_[index];
        return nullptr;
    }

    const basic_format_arg* get(const char* name) const
    {
        for (const auto& a : named_)
            if (std::strcmp(a.name(), name) == 0)
                return &a;
        return nullptr;
    }

    size_t positional_size() const { return positional_.size(); }

private:
    std::vector<basic_format_arg> positional_;
    std::vector<basic_format_arg> named_;
};

// ---------------------------------------------------------------------------
// make_format_args — build format_args from a parameter pack
//
// The Context template parameter mirrors the upstream fmt API.  In this
// implementation format_args is context-independent (the context is only
// consumed by vformat/vprint), so Context is accepted but not stored.
// ---------------------------------------------------------------------------

template <typename Context = format_context, typename... T>
inline format_args make_format_args(T&&... args)
{
    format_args fa;
    (fa.add(basic_format_arg::create(args)), ...);
    return fa;
}

// ---------------------------------------------------------------------------
// format_string<T...> — lightweight format-string wrapper
// ---------------------------------------------------------------------------

namespace detail {

template <typename T>
struct type_identity
{
    using type = T;
};

template <typename T>
using type_identity_t = typename type_identity<T>::type;

} // namespace detail

// The arguments are kept in a non-deduced context, matching upstream fmt:
// callers deduce T... from the format arguments, not from the pattern.
template <typename Char, typename... Args>
class basic_format_string
{
public:
    template <typename S,
              typename = std::enable_if_t<
                  std::is_convertible_v<S, std::basic_string_view<Char>>>>
    basic_format_string(const S& s) noexcept : str_(s) {}

    operator std::basic_string_view<Char>() const noexcept { return str_; }
    typename std::basic_string_view<Char>::const_iterator begin() const noexcept { return str_.begin(); }
    typename std::basic_string_view<Char>::const_iterator end() const noexcept { return str_.end(); }

private:
    std::basic_string_view<Char> str_;
};

template <typename... T>
using format_string = basic_format_string<char, detail::type_identity_t<T>...>;

template <typename... T>
using wformat_string = basic_format_string<wchar_t, detail::type_identity_t<T>...>;

} // namespace fmt

#endif // FMT_CORE_H
