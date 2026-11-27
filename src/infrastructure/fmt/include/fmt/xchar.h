// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef FMT_XCHAR_H
#define FMT_XCHAR_H

#include "fmt/format.h"

#include <ostream>
#include <string>
#include <string_view>

namespace fmt {

// ---------------------------------------------------------------------------
// Wide-string overloads — convert narrow/wide as needed, delegate to vformat
// ---------------------------------------------------------------------------

template <typename Char, typename... T>
inline std::basic_string<Char> vformat(std::basic_string_view<Char> fmtstr, format_args args)
{
    if constexpr (std::is_same_v<Char, wchar_t>)
    {
        std::string narrow_pattern(fmtstr.begin(), fmtstr.end());
        std::string result = vformat(string_view(narrow_pattern), args);
        return std::wstring(result.begin(), result.end());
    }
    else
    {
        return vformat(string_view(fmtstr), args);
    }
}

template <typename Char, typename... T>
inline void vprint(std::basic_string_view<Char> fmtstr, format_args args)
{
    if constexpr (std::is_same_v<Char, wchar_t>)
    {
        std::string narrow_pattern(fmtstr.begin(), fmtstr.end());
        std::string result = vformat(string_view(narrow_pattern), args);
        std::fwrite(result.data(), 1, result.size(), stdout);
    }
    else
    {
        vprint(string_view(fmtstr), args);
    }
}

template <typename Char, typename Stream, typename... T>
inline void vprint(Stream& stream, std::basic_string_view<Char> fmtstr, format_args args)
{
    if constexpr (std::is_same_v<Char, wchar_t>)
    {
        std::string narrow_pattern(fmtstr.begin(), fmtstr.end());
        std::string result = vformat(string_view(narrow_pattern), args);
        stream.write(result.data(), static_cast<std::streamsize>(result.size()));
    }
    else
    {
        vprint(stream, string_view(fmtstr), args);
    }
}

} // namespace fmt

#endif // FMT_XCHAR_H
