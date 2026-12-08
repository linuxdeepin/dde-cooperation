// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "deskmesh/filelist.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

#include <utility>

namespace deskmesh {
namespace {

bool decodePercent(const std::string &input, std::string *output, bool plusIsSpace,
                   std::string *error)
{
    output->clear();
    output->reserve(input.size());

    for (size_t i = 0; i < input.size(); ++i) {
        const char c = input[i];
        if (c == '%') {
            if (i + 2 >= input.size()) {
                *error = "truncated percent escape";
                return false;
            }
            const char hi = input[i + 1];
            const char lo = input[i + 2];
            if (!std::isxdigit(static_cast<unsigned char>(hi))
                || !std::isxdigit(static_cast<unsigned char>(lo))) {
                *error = "invalid percent escape";
                return false;
            }
            const int value = std::stoi(std::string{hi, lo}, nullptr, 16);
            if (value == 0) {
                *error = "NUL byte in URI";
                return false;
            }
            output->push_back(static_cast<char>(value));
            i += 2;
        } else if (c == '+' && plusIsSpace) {
            output->push_back(' ');
        } else {
            if (c == '\0') {
                *error = "NUL byte in URI";
                return false;
            }
            output->push_back(c);
        }
    }
    return true;
}

bool windowsDrivePath(const std::string &path)
{
    return path.size() >= 3 && std::isalpha(static_cast<unsigned char>(path[0]))
        && path[1] == ':' && (path[2] == '/' || path[2] == '\\');
}

// Reject ".." components for both '/'- and '\\'-separated paths. This is
// intentionally stricter than the native platform parser so a peer-supplied
// URI list cannot climb out of the directory it names.
bool componentsAreSafe(const std::string &path, std::string *error)
{
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = start;
        while (end < path.size() && path[end] != '/' && path[end] != '\\')
            ++end;
        const std::string component = path.substr(start, end - start);
        if (component == "..") {
            *error = "path traversal component '..' rejected: " + path;
            return false;
        }
        if (end == path.size())
            break;
        start = end + 1;
    }
    return true;
}

bool pathIsSafe(const std::string &path, std::string *error)
{
    if (path.empty()) {
        *error = "empty path";
        return false;
    }

#if defined(_WIN32)
    // UNC/device paths can reach a remote host; reject them like remote file
    // URIs. The \\?\ long-path prefix is not supported for the same reason.
    if (path.size() >= 2
        && ((path[0] == '\\' && path[1] == '\\')
            || (path[0] == '/' && path[1] == '/'))) {
        *error = "UNC/device paths are not allowed: " + path;
        return false;
    }
    // parseUriList() decodes file:///C:/dir to /C:/dir; accept that URI form
    // in addition to the native C:\\dir form.
    const bool uriDrivePath = path.size() >= 4 && path[0] == '/'
        && std::isalpha(static_cast<unsigned char>(path[1])) && path[2] == ':'
        && (path[3] == '/' || path[3] == '\\');
    if (!windowsDrivePath(path) && !uriDrivePath) {
        *error = "path is not absolute: " + path;
        return false;
    }
#else
    if (path.front() != '/') {
        *error = "path is not absolute: " + path;
        return false;
    }
#endif

    return componentsAreSafe(path, error);
}

// Native Windows paths are accepted by makeUriList() on every host so callers
// can serialize a Windows file list before sending it to a peer. On Windows
// the URI path is "/C:/..." (drive letter preserved, separators normalized).
bool windowsPathIsSafe(const std::string &path, std::string *error)
{
    if (!windowsDrivePath(path)) {
        *error = "path is not an absolute Windows path: " + path;
        return false;
    }
    if (!componentsAreSafe(path, error))
        return false;
    return true;
}

void appendPercentEncoded(const std::string &path, std::string *out)
{
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char c : path) {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
            || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_'
            || c == '~' || c == '/' || c == ':';
        if (unreserved) {
            out->push_back(static_cast<char>(c));
        } else {
            out->push_back('%');
            out->push_back(hex[c >> 4]);
            out->push_back(hex[c & 0x0f]);
        }
    }
}

} // namespace

bool parseUriList(const std::vector<uint8_t> &data, std::vector<std::string> *paths,
                  std::string *error)
{
    if (!paths) {
        if (error)
            *error = "null output vector";
        return false;
    }
    paths->clear();

    std::string text(data.begin(), data.end());
    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t newline = text.find('\n', pos);
        const size_t end = newline == std::string::npos ? text.size() : newline;
        std::string line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        pos = newline == std::string::npos ? text.size() + 1 : newline + 1;

        if (line.empty() || line.front() == '#')
            continue;

        const std::string lowered = [&line] {
            std::string value = line;
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return value;
        }();

        if (lowered.rfind("file:", 0) != 0) {
            if (error)
                *error = "only file: URIs are accepted: " + line;
            return false;
        }

        std::string remainder = line.substr(5); // after "file:"
        std::string pathPart;

        if (remainder.rfind("//", 0) == 0) {
            remainder.erase(0, 2);
            const size_t slash = remainder.find('/');
            const std::string host = slash == std::string::npos
                ? remainder
                : remainder.substr(0, slash);
            if (!host.empty() && host != "localhost") {
                if (error)
                    *error = "remote file URI host is not allowed: " + host;
                return false;
            }
            if (slash == std::string::npos) {
                if (error)
                    *error = "file URI has no path: " + line;
                return false;
            }
            pathPart = remainder.substr(slash);
        } else {
            pathPart = remainder;
        }

        std::string decoded;
        std::string decodeError;
        if (!decodePercent(pathPart, &decoded, false, &decodeError)) {
            if (error)
                *error = decodeError + ": " + line;
            return false;
        }

        std::string pathError;
        if (!pathIsSafe(decoded, &pathError)) {
            if (error)
                *error = pathError;
            return false;
        }

#if defined(_WIN32)
        // file:///C:/dir/file decodes to /C:/dir/file; return the native
        // Windows form C:\dir\file.
        if (decoded.size() >= 3 && decoded[0] == '/'
            && std::isalpha(static_cast<unsigned char>(decoded[1]))
            && decoded[2] == ':') {
            decoded.erase(0, 1);
            std::replace(decoded.begin(), decoded.end(), '/', '\\');
        }
#endif

        paths->push_back(std::move(decoded));
    }

    return true;
}

bool makeUriList(const std::vector<std::string> &paths, std::vector<uint8_t> *data,
                 std::string *error)
{
    if (!data) {
        if (error)
            *error = "null output buffer";
        return false;
    }
    data->clear();

    std::string text;
    for (const std::string &path : paths) {
        std::string pathError;
        const bool windowsPath = windowsDrivePath(path);
        if (windowsPath ? !windowsPathIsSafe(path, &pathError)
                        : !pathIsSafe(path, &pathError)) {
            if (error)
                *error = pathError;
            return false;
        }

        std::string uriPath = path;
        if (windowsPath) {
            std::replace(uriPath.begin(), uriPath.end(), '\\', '/');
            uriPath.insert(uriPath.begin(), '/');
        }

        text += "file://";
        appendPercentEncoded(uriPath, &text);
        text += "\r\n";
    }

    data->assign(text.begin(), text.end());
    return true;
}

} // namespace deskmesh
