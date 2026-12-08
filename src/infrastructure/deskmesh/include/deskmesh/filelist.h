// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "export.h"

#include <cstdint>
#include <string>
#include <vector>

namespace deskmesh {

// Helpers for the "text/uri-list" clipboard payload (RFC 2483).
//
// Security rules applied when decoding:
//   * only file: URIs are accepted;
//   * every path must be absolute after percent-decoding;
//   * path components equal to ".." are rejected instead of being resolved;
//   * embedded NUL bytes are rejected.
// This keeps a peer-supplied file list from escaping or aliasing paths.
//
// Windows: makeUriList() accepts native drive paths (C:\dir\file) and
// serializes them as file:///C:/dir/file; parseUriList() returns native drive
// paths on Windows. UNC/device paths are rejected because they can reach a
// remote host. On POSIX these functions keep their historical POSIX-only
// semantics.

// Parse a URI list into local absolute paths. Returns false and sets `error`
// when an entry is malformed or violates the rules above. Entries whose first
// bytes are '#' are comments and are ignored. Percent-encoding is decoded.
DESKMESH_EXPORT bool parseUriList(const std::vector<uint8_t> &data, std::vector<std::string> *paths,
                  std::string *error = nullptr);

// Serialize local absolute paths as a CRLF-terminated, percent-encoded
// text/uri-list. Relative paths or paths containing ".." are rejected.
DESKMESH_EXPORT bool makeUriList(const std::vector<std::string> &paths, std::vector<uint8_t> *data,
                 std::string *error = nullptr);

} // namespace deskmesh
