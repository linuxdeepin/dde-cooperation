// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "layout.h"

#include <cmath>
#include <cstdint>

namespace deskmesh::detail {

ScreenInfo nearestScreen(const std::vector<ScreenInfo> &screens, int x, int y)
{
    if (screens.empty())
        return ScreenInfo{};

    for (const ScreenInfo &screen : screens) {
        if (x >= screen.x && x < screen.x + screen.width && y >= screen.y
            && y < screen.y + screen.height) {
            return screen;
        }
    }

    const ScreenInfo *nearest = &screens.front();
    int64_t bestDistance = -1;
    for (const ScreenInfo &screen : screens) {
        const int64_t centerX = static_cast<int64_t>(screen.x) + screen.width / 2;
        const int64_t centerY = static_cast<int64_t>(screen.y) + screen.height / 2;
        const int64_t dx = centerX - x;
        const int64_t dy = centerY - y;
        const int64_t distance = dx * dx + dy * dy;
        if (bestDistance < 0 || distance < bestDistance) {
            bestDistance = distance;
            nearest = &screen;
        }
    }
    return *nearest;
}

bool sameLayout(const std::vector<ScreenInfo> &a, const std::vector<ScreenInfo> &b)
{
    if (a.size() != b.size())
        return false;

    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].name != b[i].name || a[i].x != b[i].x || a[i].y != b[i].y
            || a[i].width != b[i].width || a[i].height != b[i].height
            || a[i].rotation != b[i].rotation || a[i].primary != b[i].primary
            || std::fabs(a[i].scale - b[i].scale) > 0.001)
            return false;
    }
    return true;
}

} // namespace deskmesh::detail
