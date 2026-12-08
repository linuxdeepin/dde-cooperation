// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace deskmesh::mac {

// User-data marker attached to events posted by MacInjector. MacCapture also
// checks kCGEventSourceUnixProcessID, so injected events are never fed back
// into the capture stream even if the user-data field is unavailable.
inline constexpr int64_t kSyntheticEventUserData = 0x4b564d53484b4559LL; // "KVMSHKEY"

} // namespace deskmesh::mac
