// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef FMT_OSTREAM_H
#define FMT_OSTREAM_H

#include "fmt/format.h"

#include <sstream>
#include <string>

namespace fmt {

// ---------------------------------------------------------------------------
// ostream_formatter — formats via operator<<(std::ostream&, const T&)
// Used as a base class:  struct fmt::formatter<MyType> : ostream_formatter {};
// ---------------------------------------------------------------------------

struct ostream_formatter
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
        std::ostringstream oss;
        oss << value;
        std::string s = oss.str();
        if (!spec_.empty())
            s = detail::apply_spec(s, spec_);
        auto it = ctx.out();
        for (char c : s)
            *it++ = c;
        return it;
    }
};

} // namespace fmt

#endif // FMT_OSTREAM_H
