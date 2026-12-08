// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "winprelude.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace deskmesh::win {

// Strict UTF-8 -> UTF-16 conversion. Returns false on invalid input.
bool utf8ToWide(const std::string &text, std::wstring *out);

// UTF-16 -> UTF-8 conversion (invalid units become U+FFFD).
std::string wideToUtf8(const std::wstring &text);

// Human-readable text for the current thread's last error.
std::string lastErrorMessage();
std::string lastErrorMessage(DWORD error);

// Decode one Unicode scalar from UTF-16 units. Returns 0 when the units do
// not start with a valid scalar.
uint32_t codePointFromUtf16(const wchar_t *units, size_t count);

// Effective DPI scale of a monitor (1.0 when Shcore.dll is unavailable).
double monitorScale(HMONITOR monitor);

} // namespace deskmesh::win
