// SPDX-FileCopyrightText: 2025-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "filesystem.h"
#include <filesystem>
#if SYSAPI_WIN32
#include "win32/encodingutilities.h"
#endif
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <cerrno>
#include <cstring>
#if !SYSAPI_WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <io.h>
#include <sys/stat.h>
#endif

namespace sslconf {

namespace {

template<class Stream>
void open_utf8_path_impl(Stream& stream, const fs::path& path, std::ios_base::openmode mode)
{
#if SYSAPI_WIN32
    // on Windows we need to use a non-standard constructor from wchar_t* string
    // which fs::path::native() returns
    stream.open(path.native().c_str(), mode);
#else
    stream.open(path.native().c_str(), mode);
#endif
}

} // namespace

void open_utf8_path(std::ifstream& stream, const fs::path& path, std::ios_base::openmode mode)
{
    open_utf8_path_impl(stream, path, mode);
}

void open_utf8_path(std::ofstream& stream, const fs::path& path, std::ios_base::openmode mode)
{
    open_utf8_path_impl(stream, path, mode);
}

void open_utf8_path(std::fstream& stream, const fs::path& path, std::ios_base::openmode mode)
{
    open_utf8_path_impl(stream, path, mode);
}

std::FILE* fopen_utf8_path(const fs::path& path, const std::string& mode)
{
#if SYSAPI_WIN32
    auto wchar_mode = utf8_to_win_char(mode);
    return _wfopen(path.native().c_str(),
                   reinterpret_cast<wchar_t*>(wchar_mode.data()));
#else
    return std::fopen(path.native().c_str(), mode.c_str());
#endif
}

std::string read_file(const fs::path& path)
{
    std::ifstream stream;
    open_utf8_path(stream, path, std::ios::in | std::ios::binary);
    if (!stream) {
        throw std::runtime_error("could not open file for reading: " + path.u8string());
    }
    return std::string(std::istreambuf_iterator<char>(stream),
                       std::istreambuf_iterator<char>());
}

void write_file(const fs::path& path, const char* data, std::size_t size)
{
#if SYSAPI_WIN32
    std::ofstream stream;
    open_utf8_path(stream, path, std::ios::out | std::ios::binary);
    if (!stream)
        throw std::runtime_error("could not open file for writing: " + path.u8string());
    stream.write(data, static_cast<std::streamsize>(size));
    if (!stream)
        throw std::runtime_error("could not write file: " + path.u8string());
    stream.close();
    _chmod(path.native().c_str(), _S_IREAD | _S_IWRITE);
#else
    const int fd = ::open(path.native().c_str(), O_WRONLY | O_CREAT | O_TRUNC,
                          S_IRUSR | S_IWUSR);
    if (fd < 0)
        throw std::runtime_error("could not open file for writing: " + path.u8string());
    if (::fchmod(fd, S_IRUSR | S_IWUSR) != 0) {
        const int err = errno;
        ::close(fd);
        throw std::runtime_error("could not secure file permissions: " + path.u8string()
                                 + ": " + std::strerror(err));
    }
    const char *cursor = data;
    std::size_t remaining = size;
    while (remaining > 0) {
        const ssize_t written = ::write(fd, cursor, remaining);
        if (written < 0) {
            if (errno == EINTR)
                continue;
            const int err = errno;
            ::close(fd);
            throw std::runtime_error("could not write file: " + path.u8string()
                                     + ": " + std::strerror(err));
        }
        cursor += written;
        remaining -= static_cast<std::size_t>(written);
    }
    if (::close(fd) != 0)
        throw std::runtime_error("could not close file: " + path.u8string());
#endif
}
} // namespace sslconf
