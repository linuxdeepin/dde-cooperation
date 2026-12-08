// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "export.h"
#include "types.h"

#include <functional>
#include <vector>

namespace deskmesh {

// Snapshot of the monitor layout in logical pixels.
//
// Windows and macOS report the native global coordinate space: logical
// pixels/points with the origin at the top-left of the virtual desktop.
// Windows coordinates follow the process DPI awareness (GetMonitorInfo /
// SendInput use the same view). macOS coordinates are Quartz global points.
// `ScreenInfo::scale` is the backing-store scale (DPI / 96 on Windows,
// points-to-pixels on macOS) and is informational; coordinates are already
// expressed in the platform's logical space.
//
// Implementations are thread-safe: screens()/screenAt() may be called from any
// thread while the layout-change callback is set. The layout watcher uses its
// own display connection, so queries do not interfere with event delivery.
class DESKMESH_EXPORT IScreenLayout {
public:
    virtual ~IScreenLayout() = default;

    // All active outputs, in the order reported by the platform.
    virtual std::vector<ScreenInfo> screens() const = 0;

    // Output containing the point, or the closest output when the point lies
    // outside every output. Returns a default-constructed ScreenInfo (empty
    // name, zero size) when no outputs are available.
    virtual ScreenInfo screenAt(int x, int y) const = 0;

    // Notify when the output layout changes. The callback runs on the layout
    // watcher thread and must not block.
    virtual Status setCallback(std::function<void()> callback) = 0;
};

} // namespace deskmesh
