// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "x11prelude.h"

#include <cstdint>
#include <unordered_map>

namespace deskmesh::x11 {

// Per-display keysym -> keycode cache. Not thread-safe; the injector owns the
// instance and serializes access with its display mutex.
class Keymap {
public:
    explicit Keymap(Display *display) : display_(display) {}

    // Returns 0 when the keysym has no physical keycode on this keymap.
    KeyCode keycodeFor(uint32_t keysym);

    void clear() { cache_.clear(); }

private:
    Display *display_ = nullptr;
    std::unordered_map<uint32_t, KeyCode> cache_;
};

} // namespace deskmesh::x11
