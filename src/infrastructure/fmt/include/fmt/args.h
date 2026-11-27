// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef FMT_ARGS_H
#define FMT_ARGS_H

#include "fmt/core.h"

#include <cstddef>
#include <deque>
#include <memory>
#include <string>
#include <string_view>

namespace fmt {

// ---------------------------------------------------------------------------
// dynamic_format_arg_store — collects type-erased arguments at runtime
// Owns copies of all pushed values and name strings so they outlive any
// format_args temporary created from the store.
// ---------------------------------------------------------------------------

template <typename Context>
class dynamic_format_arg_store
{
public:
    dynamic_format_arg_store() = default;

    dynamic_format_arg_store(const dynamic_format_arg_store&) = delete;
    dynamic_format_arg_store& operator=(const dynamic_format_arg_store&) = delete;

    // --- positional push_back overloads ---

    void push_back(bool value)        { emplace_arg(value); }
    void push_back(char value)         { emplace_arg(value); }
    void push_back(signed char value)  { emplace_arg(value); }
    void push_back(unsigned char value){ emplace_arg(value); }
    void push_back(short value)        { emplace_arg(value); }
    void push_back(unsigned short value){ emplace_arg(value); }
    void push_back(int value)          { emplace_arg(value); }
    void push_back(unsigned value)     { emplace_arg(value); }
    void push_back(long value)         { emplace_arg(value); }
    void push_back(unsigned long value){ emplace_arg(value); }
    void push_back(long long value)    { emplace_arg(value); }
    void push_back(unsigned long long value) { emplace_arg(value); }
    void push_back(float value)        { emplace_arg(value); }
    void push_back(double value)       { emplace_arg(value); }
    void push_back(const char* value)  { emplace_arg(static_cast<const char*>(value)); }
    void push_back(string_view value)  { emplace_arg(value); }
    void push_back(const std::string& value) { emplace_arg(value); }
    void push_back(const void* value)  { emplace_arg(value); }

    // --- named argument push_back ---

    template <typename T>
    void push_back(const detail::named_arg<char, T>& na)
    {
        names_.emplace_back(na.name);
        emplace_arg_named(names_.back().c_str(), na.value);
    }

    // --- implicit conversion to format_args ---

    operator format_args() const
    {
        format_args fa;
        for (const auto& a : args_)
            fa.add(a);
        return fa;
    }

    size_t size() const { return args_.size(); }
    bool empty() const { return args_.empty(); }

private:
    struct value_holder_base
    {
        virtual ~value_holder_base() = default;
    };

    template <typename T>
    struct value_holder : value_holder_base
    {
        T value;
        explicit value_holder(const T& v) : value(v) {}
    };

    std::deque<std::unique_ptr<value_holder_base>> storage_;
    std::deque<std::string> names_;
    std::vector<basic_format_arg> args_;

    template <typename T>
    void emplace_arg(const T& value)
    {
        auto h = std::make_unique<value_holder<T>>(value);
        T* ptr = &h->value;
        storage_.push_back(std::move(h));

        basic_format_arg a;
        a.ptr_ = static_cast<const void*>(ptr);
        a.format_fn_ = &basic_format_arg::format_impl<T>;
        args_.push_back(a);
    }

    template <typename T>
    void emplace_arg_named(const char* name, const T& value)
    {
        auto h = std::make_unique<value_holder<T>>(value);
        T* ptr = &h->value;
        storage_.push_back(std::move(h));

        basic_format_arg a;
        a.ptr_ = static_cast<const void*>(ptr);
        a.format_fn_ = &basic_format_arg::format_impl<T>;
        a.name_ = name;
        args_.push_back(a);
    }

    friend class basic_format_arg;
};

} // namespace fmt

#endif // FMT_ARGS_H
