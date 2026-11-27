// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_FS_H
#define CO_FS_H

#include "def.h"
#include "fastring.h"
#include "stl.h"

#include <filesystem>
#include <string>
#include <cstdio>

namespace fs {

namespace fs_std = std::filesystem;
using path = std::filesystem::path;

bool exists(const fastring& p);
bool exists(const char* p);
bool isdir(const fastring& p);
bool isdir(const char* p);
bool isSymlink(const fastring& p);
bool isSymlink(const char* p);
int64 fsize(const fastring& p);
int64 fsize(const char* p);
int64 mtime(const fastring& p);
int64 mtime(const char* p);
bool mkdir(const fastring& p, bool recursive = false);
bool mkdir(const char* p, bool recursive = false);

class file {
  public:
    file() : _fp(nullptr) {}
    file(const fastring& p, char mode) : _fp(nullptr) { open(p, mode); }
    file(const char* p, char mode) : _fp(nullptr) { open(p, mode); }
    ~file() { close(); }

    file(const file&) = delete;
    file& operator=(const file&) = delete;

    bool open(const fastring& p, char mode) { return open(p.c_str(), mode); }
    bool open(const char* path, char mode);
    void close();
    int read(void* buf, int size);
    int write(const void* data, int size);
    void seek(int64 pos);
    bool exists() const;
    fastring path() const { return _path; }

    explicit operator bool() const { return _fp != nullptr; }
    bool operator!() const { return _fp == nullptr; }

  private:
    FILE* _fp;
    fastring _path;
};

class dir {
  public:
    dir() = default;
    explicit dir(const fastring& p) : _path(p) {}
    explicit dir(const char* p) : _path(p ? p : "") {}
    co::vector<fastring> all();
    fastring path() const { return _path; }

  private:
    fastring _path;
};

} // namespace fs

#endif // CO_FS_H
