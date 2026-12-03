// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "co/fs.h"

#include <sys/stat.h>
#include <cstring>

namespace fs {

bool exists(const fastring& p) { return exists(p.c_str()); }
bool exists(const char* p) {
    if (!p) return false;
    std::error_code ec;
    return fs_std::exists(fs_std::path(p), ec);
}

bool isdir(const fastring& p) { return isdir(p.c_str()); }
bool isdir(const char* p) {
    if (!p) return false;
    std::error_code ec;
    return fs_std::is_directory(fs_std::path(p), ec);
}

bool isSymlink(const fastring& p) { return isSymlink(p.c_str()); }
bool isSymlink(const char* p) {
    if (!p) return false;
    std::error_code ec;
    auto status = fs_std::symlink_status(fs_std::path(p), ec);
    return !ec && fs_std::is_symlink(status);
}

int64 fsize(const fastring& p) { return fsize(p.c_str()); }
int64 fsize(const char* p) {
    if (!p) return -1;
    std::error_code ec;
    auto sz = fs_std::file_size(fs_std::path(p), ec);
    if (ec) return -1;
    return static_cast<int64>(sz);
}

int64 mtime(const fastring& p) { return mtime(p.c_str()); }
int64 mtime(const char* p) {
    if (!p) return -1;
    struct stat st;
    if (::stat(p, &st) != 0) return -1;
    return static_cast<int64>(st.st_mtime);
}

bool mkdir(const fastring& p, bool recursive) { return mkdir(p.c_str(), recursive); }
bool mkdir(const char* p, bool recursive) {
    if (!p) return false;
    std::error_code ec;
    if (recursive)
        return fs_std::create_directories(fs_std::path(p), ec);
    return fs_std::create_directory(fs_std::path(p), ec);
}

bool file::open(const char* path, char mode) {
    close();
    _path = path ? path : "";
    const char* mode_str = nullptr;
    switch (mode) {
        case 'r': mode_str = "rb"; break;
        case 'm': mode_str = "rb+"; break;
        case 'w': mode_str = "wb"; break;
        default: return false;
    }
    if (mode == 'm') {
        // read + write + create
        _fp = std::fopen(path, "rb+");
        if (!_fp) _fp = std::fopen(path, "wb+");
    } else {
        _fp = std::fopen(path, mode_str);
    }
    return _fp != nullptr;
}

void file::close() {
    if (_fp) {
        std::fclose(_fp);
        _fp = nullptr;
    }
}

int file::read(void* buf, int size) {
    if (!_fp) return -1;
    return static_cast<int>(std::fread(buf, 1, static_cast<size_t>(size), _fp));
}

int file::write(const void* data, int size) {
    if (!_fp) return -1;
    return static_cast<int>(std::fwrite(data, 1, static_cast<size_t>(size), _fp));
}

void file::seek(int64 pos) {
    if (!_fp) return;
    std::fseek(_fp, static_cast<long>(pos), SEEK_SET);
}

bool file::exists() const {
    return fs::exists(_path.c_str());
}

co::vector<fastring> dir::all() {
    co::vector<fastring> result;
    std::error_code ec;
    for (auto& entry : fs_std::directory_iterator(fs_std::path(_path.c_str()), ec)) {
        result.push_back(fastring(entry.path().filename().string()));
    }
    return result;
}

} // namespace fs
