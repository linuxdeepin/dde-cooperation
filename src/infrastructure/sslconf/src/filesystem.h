// SPDX-FileCopyrightText: 2025-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef SSLCONF_FILESYSTEM_H
#define SSLCONF_FILESYSTEM_H

#include <cstddef>
#include <cstdio>
#include <iosfwd>
#include <ios>
#include <filesystem>
#include <string>

namespace sslconf {

namespace fs = std::filesystem;

void open_utf8_path(std::ifstream& stream, const fs::path& path,
                    std::ios_base::openmode mode = std::ios_base::in);
void open_utf8_path(std::ofstream& stream, const fs::path& path,
                    std::ios_base::openmode mode = std::ios_base::out);
void open_utf8_path(std::fstream& stream, const fs::path& path,
                    std::ios_base::openmode mode = std::ios_base::in | std::ios_base::out);

std::FILE* fopen_utf8_path(const fs::path& path, const std::string& mode);

// Read/write whole files through the UTF-8 aware path helpers above. OpenSSL
// must never receive a FILE* opened by the application on Windows: its stdio
// shim looks up OPENSSL_Applink in the executable, which is not always there.
std::string read_file(const fs::path& path);
void write_file(const fs::path& path, const char* data, std::size_t size);

// Tighten private files/directories to be usable only by the owning user:
// POSIX mode 0600/0700, Windows owner-only protected DACL. Throws on failure.
void enforce_private_file_permissions(const fs::path& path);
void enforce_private_directory_permissions(const fs::path& path);

// Return true when the path is already owner-only (POSIX mode check or
// Windows DACL check).
bool has_owner_only_permissions(const fs::path& path);

} // namespace sslconf

#endif
