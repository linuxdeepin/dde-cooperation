// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>

namespace deskmesh::detail {

std::string toLowerAscii(std::string value);

// Returns the value of `name`, or an empty string when unset.
std::string getEnv(const char *name);

bool envIsSet(const char *name);

// Case-insensitive comparison against an environment variable's value.
bool envEqualsNoCase(const char *name, const char *value);

// Best-effort thread name (truncated to the platform limit). Used to make
// debugger/ps output readable.
void setThreadName(const char *name);

} // namespace deskmesh::detail
