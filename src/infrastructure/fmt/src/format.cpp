// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "fmt/format.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace fmt {

// ===========================================================================
// detail::parse_format_spec
// Parse a format-spec substring like "<10.2f" into a format_spec struct.
// Grammar (subset of std::format / fmt spec):
//   [fill][align][sign][#][0][width][.precision][type]
// ===========================================================================

namespace detail {

format_spec parse_format_spec(std::string_view spec)
{
    format_spec fs;
    size_t pos = 0;

    // [fill][align] — fill is any char followed by < > ^
    if (pos + 1 < spec.size() &&
        (spec[pos + 1] == '<' || spec[pos + 1] == '>' || spec[pos + 1] == '^'))
    {
        fs.fill = spec[pos];
        fs.align = spec[pos + 1];
        pos += 2;
    }
    else if (pos < spec.size() &&
             (spec[pos] == '<' || spec[pos] == '>' || spec[pos] == '^'))
    {
        fs.align = spec[pos];
        ++pos;
    }

    // [sign]
    if (pos < spec.size() && (spec[pos] == '+' || spec[pos] == '-' || spec[pos] == ' '))
    {
        fs.sign = spec[pos];
        ++pos;
    }

    // [#]
    if (pos < spec.size() && spec[pos] == '#')
    {
        fs.alt = true;
        ++pos;
    }

    // [0] — zero pad
    if (pos < spec.size() && spec[pos] == '0')
    {
        fs.zero = true;
        ++pos;
        // If no explicit align was set, zero-pad implies right align with '0' fill
        if (fs.align == 0)
            fs.align = '>';
    }

    // [width]
    while (pos < spec.size() && spec[pos] >= '0' && spec[pos] <= '9')
    {
        fs.width = fs.width * 10 + (spec[pos] - '0');
        ++pos;
    }

    // [.precision]
    if (pos < spec.size() && spec[pos] == '.')
    {
        ++pos;
        fs.precision = 0;
        while (pos < spec.size() && spec[pos] >= '0' && spec[pos] <= '9')
        {
            fs.precision = fs.precision * 10 + (spec[pos] - '0');
            ++pos;
        }
    }

    // [type]
    if (pos < spec.size())
    {
        fs.type = spec[pos];
        ++pos;
    }

    return fs;
}

// ===========================================================================
// detail::apply_spec
// Apply width/alignment/precision to a content string.
// Used for string and pointer formatting.
// ===========================================================================

std::string apply_spec(std::string_view content, const format_spec& spec)
{
    // Re-parse the spec string if we received one (callers pass raw spec text)
    // Actually callers pass the format_spec struct directly, so use it as-is.

    std::string s(content);

    // Precision: truncate string to specified length
    if (spec.precision >= 0 && spec.type != 0 && spec.type != 's')
    {
        // precision applies to numeric types, not strings — handled elsewhere
    }
    else if (spec.precision >= 0 && static_cast<int>(s.size()) > spec.precision)
    {
        s = s.substr(0, static_cast<size_t>(spec.precision));
    }

    // Width padding
    if (spec.width > 0 && static_cast<int>(s.size()) < spec.width)
    {
        int pad = spec.width - static_cast<int>(s.size());
        std::string padding(static_cast<size_t>(pad), spec.fill);

        switch (spec.align)
        {
        case '<':
            s = s + padding;
            break;
        case '>':
            s = padding + s;
            break;
        case '^':
        {
            int left = pad / 2;
            int right = pad - left;
            s = std::string(static_cast<size_t>(left), spec.fill) + s +
                std::string(static_cast<size_t>(right), spec.fill);
            break;
        }
        default:
            // Default: right-align for non-strings, left for strings
            s = padding + s;
            break;
        }
    }

    return s;
}

// ===========================================================================
// detail::format_integer
// Format an unsigned integer value with optional negative sign.
// ===========================================================================

std::string format_integer(unsigned long long value, bool negative,
                           std::string_view spec_str)
{
    format_spec spec = parse_format_spec(spec_str);

    // Convert value to string in the requested base
    std::string digits;
    char type = spec.type;

    if (type == 0 || type == 'd')
    {
        // Decimal
        unsigned long long v = value;
        if (v == 0)
        {
            digits = "0";
        }
        else
        {
            while (v > 0)
            {
                digits.insert(digits.begin(), static_cast<char>('0' + (v % 10)));
                v /= 10;
            }
        }
    }
    else if (type == 'x' || type == 'X')
    {
        unsigned long long v = value;
        if (v == 0)
        {
            digits = "0";
        }
        else
        {
            const char* hexchars = (type == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            while (v > 0)
            {
                digits.insert(digits.begin(), hexchars[v & 0xF]);
                v >>= 4;
            }
        }
    }
    else if (type == 'o')
    {
        unsigned long long v = value;
        if (v == 0)
        {
            digits = "0";
        }
        else
        {
            while (v > 0)
            {
                digits.insert(digits.begin(), static_cast<char>('0' + (v & 7)));
                v >>= 3;
            }
        }
    }
    else if (type == 'b')
    {
        unsigned long long v = value;
        if (v == 0)
        {
            digits = "0";
        }
        else
        {
            while (v > 0)
            {
                digits.insert(digits.begin(), static_cast<char>('0' + (v & 1)));
                v >>= 1;
            }
        }
    }
    else if (type == 'c')
    {
        digits = static_cast<char>(value);
    }
    else
    {
        // Default to decimal for unknown types
        unsigned long long v = value;
        if (v == 0)
        {
            digits = "0";
        }
        else
        {
            while (v > 0)
            {
                digits.insert(digits.begin(), static_cast<char>('0' + (v % 10)));
                v /= 10;
            }
        }
    }

    // Build prefix (sign + alt prefix)
    std::string prefix;
    if (negative)
    {
        prefix = "-";
    }
    else if (spec.sign == '+')
    {
        prefix = "+";
    }
    else if (spec.sign == ' ')
    {
        prefix = " ";
    }

    if (spec.alt && value != 0)
    {
        if (type == 'x')
            prefix += "0x";
        else if (type == 'X')
            prefix += "0X";
        else if (type == 'o' && digits[0] != '0')
            prefix += "0";
        else if (type == 'b')
            prefix += "0b";
    }

    // Zero padding (pad between prefix and digits)
    if (spec.zero && spec.width > 0)
    {
        int total_len = static_cast<int>(prefix.size() + digits.size());
        if (total_len < spec.width)
        {
            int pad = spec.width - total_len;
            digits = std::string(static_cast<size_t>(pad), '0') + digits;
        }
        // Return prefix + zero-padded digits, width is satisfied
        return prefix + digits;
    }

    // Width padding with fill char
    std::string result = prefix + digits;
    if (spec.width > 0 && static_cast<int>(result.size()) < spec.width)
    {
        int pad = spec.width - static_cast<int>(result.size());
        std::string padding(static_cast<size_t>(pad), spec.fill);

        switch (spec.align)
        {
        case '<':
            result = result + padding;
            break;
        case '>':
            result = padding + result;
            break;
        case '^':
        {
            int left = pad / 2;
            int right = pad - left;
            result = std::string(static_cast<size_t>(left), spec.fill) + result +
                     std::string(static_cast<size_t>(right), spec.fill);
            break;
        }
        default:
            // Default right-align for numbers
            result = padding + result;
            break;
        }
    }

    return result;
}

// ===========================================================================
// detail::format_double
// Format a double value using snprintf.
// ===========================================================================

std::string format_double(double value, std::string_view spec_str)
{
    format_spec spec = parse_format_spec(spec_str);

    // Handle special values
    if (std::isnan(value))
    {
        std::string s = "nan";
        if (spec.align == 0)
            spec.align = '>'; // numbers default right
        return apply_spec(s, spec);
    }
    if (std::isinf(value))
    {
        std::string s = value < 0 ? "-inf" : "inf";
        return apply_spec(s, spec);
    }

    bool negative = (value < 0);
    if (negative)
        value = -value;

    // Build the snprintf format string
    char fmt_buf[32];
    char* p = fmt_buf;
    *p++ = '%';

    if (spec.alt)
        *p++ = '#';

    if (spec.precision >= 0)
    {
        p += std::snprintf(p, sizeof(fmt_buf) - (p - fmt_buf), ".%d", spec.precision);
    }

    char type = spec.type;
    if (type == 0 || type == 'g')
    {
        *p++ = 'g';
    }
    else if (type == 'G')
    {
        *p++ = 'G';
    }
    else if (type == 'f' || type == 'F')
    {
        *p++ = type;
    }
    else if (type == 'e')
    {
        *p++ = 'e';
    }
    else if (type == 'E')
    {
        *p++ = 'E';
    }
    else
    {
        *p++ = 'g';
    }
    *p = '\0';

    char num_buf[512];
    std::snprintf(num_buf, sizeof(num_buf), fmt_buf, value);

    std::string digits = num_buf;

    // Build sign prefix
    std::string prefix;
    if (negative)
    {
        prefix = "-";
    }
    else if (spec.sign == '+')
    {
        prefix = "+";
    }
    else if (spec.sign == ' ')
    {
        prefix = " ";
    }

    // Zero padding
    if (spec.zero && spec.width > 0)
    {
        int total_len = static_cast<int>(prefix.size() + digits.size());
        if (total_len < spec.width)
        {
            int pad = spec.width - total_len;
            digits = std::string(static_cast<size_t>(pad), '0') + digits;
        }
        return prefix + digits;
    }

    // Width padding
    std::string result = prefix + digits;
    if (spec.width > 0 && static_cast<int>(result.size()) < spec.width)
    {
        int pad = spec.width - static_cast<int>(result.size());
        std::string padding(static_cast<size_t>(pad), spec.fill);

        switch (spec.align)
        {
        case '<':
            result = result + padding;
            break;
        case '>':
            result = padding + result;
            break;
        case '^':
        {
            int left = pad / 2;
            int right = pad - left;
            result = std::string(static_cast<size_t>(left), spec.fill) + result +
                     std::string(static_cast<size_t>(right), spec.fill);
            break;
        }
        default:
            result = padding + result;
            break;
        }
    }

    return result;
}

} // namespace detail

// ===========================================================================
// vformat — parse and format a format string
// ===========================================================================

std::string vformat(string_view fmtstr, format_args args)
{
    std::string result;
    const char* s = fmtstr.data();
    size_t len = fmtstr.size();
    size_t pos = 0;
    size_t auto_index = 0;

    while (pos < len)
    {
        if (s[pos] == '{')
        {
            // Escaped {{ ?
            if (pos + 1 < len && s[pos + 1] == '{')
            {
                result.push_back('{');
                pos += 2;
                continue;
            }
        }
        else if (s[pos] == '}')
        {
            // Escaped }} ?
            if (pos + 1 < len && s[pos + 1] == '}')
            {
                result.push_back('}');
                pos += 2;
                continue;
            }
        }

        if (s[pos] != '{')
        {
            result.push_back(s[pos]);
            ++pos;
            continue;
        }

        // We have a replacement field: { ... }
        ++pos; // skip '{'

        // Parse field: [arg_id][:spec]
        // arg_id can be: empty (auto), number (positional), or name
        std::string arg_id_str;
        std::string spec_str;
        bool has_spec = false;

        // Check for ':' right away (empty arg_id with spec)
        if (pos < len && s[pos] == ':')
        {
            has_spec = true;
            ++pos;
        }
        else
        {
            // Read arg_id until ':' or '}'
            while (pos < len && s[pos] != ':' && s[pos] != '}')
            {
                arg_id_str.push_back(s[pos]);
                ++pos;
            }
            if (pos < len && s[pos] == ':')
            {
                has_spec = true;
                ++pos;
            }
        }

        // Read spec until '}'
        if (has_spec)
        {
            while (pos < len && s[pos] != '}')
            {
                spec_str.push_back(s[pos]);
                ++pos;
            }
        }

        // Skip closing '}'
        if (pos < len && s[pos] == '}')
            ++pos;

        // Resolve the argument
        const basic_format_arg* arg = nullptr;

        if (arg_id_str.empty())
        {
            // Auto-index
            arg = args.get(auto_index);
            ++auto_index;
        }
        else
        {
            // Check if arg_id is numeric (positional) or a name
            bool is_numeric = true;
            for (char c : arg_id_str)
            {
                if (c < '0' || c > '9')
                {
                    is_numeric = false;
                    break;
                }
            }

            if (is_numeric)
            {
                size_t index = 0;
                for (char c : arg_id_str)
                    index = index * 10 + static_cast<size_t>(c - '0');
                arg = args.get(index);
            }
            else
            {
                arg = args.get(arg_id_str.c_str());
            }
        }

        if (arg)
        {
            std::string_view spec_sv = spec_str;
            arg->format(result, spec_sv);
        }
        else
        {
            // Missing argument — leave empty or insert error marker
            result += "{}";
        }
    }

    return result;
}

// ===========================================================================
// vprint — print formatted string to stdout or a stream
// ===========================================================================

void vprint(string_view fmtstr, format_args args)
{
    std::string result = vformat(fmtstr, args);
    std::fwrite(result.data(), 1, result.size(), stdout);
}

void vprint(std::ostream& stream, string_view fmtstr, format_args args)
{
    std::string result = vformat(fmtstr, args);
    stream.write(result.data(), static_cast<std::streamsize>(result.size()));
}

} // namespace fmt
