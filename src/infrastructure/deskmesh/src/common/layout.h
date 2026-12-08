// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "deskmesh/types.h"

#include <vector>

namespace deskmesh::detail {

// Screen containing (x, y), or the closest screen when the point lies outside
// every screen. Returns a default-constructed ScreenInfo for an empty list.
ScreenInfo nearestScreen(const std::vector<ScreenInfo> &screens, int x, int y);

// Structural comparison used by polling layout watchers.
bool sameLayout(const std::vector<ScreenInfo> &a, const std::vector<ScreenInfo> &b);

} // namespace deskmesh::detail
