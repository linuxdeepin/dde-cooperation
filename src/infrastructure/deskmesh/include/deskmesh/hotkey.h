// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "export.h"
#include "types.h"

#include <functional>

namespace deskmesh {

// Process-global hotkey registration.
//
// Callbacks run on the backend's hotkey thread; they must not block. On macOS
// the Carbon event target may deliver them on the host application's main
// thread, so callers should not depend on a specific thread. A hotkey fires
// once per physical press even when the server emits auto-repeat KeyPress
// events.
class DESKMESH_EXPORT IGlobalHotkey {
public:
    virtual ~IGlobalHotkey() = default;

    // Register a hotkey. Returns Conflict if this process already registered
    // the same combination or another client holds the grab. Modifier
    // semantics are X11 masks on every platform: Shift/Control map directly,
    // Mod1 maps to Alt/Option and Mod4 maps to Super/Windows/Command.
    // CapsLock/NumLock combinations are handled internally so the hotkey
    // fires regardless of their state.
    virtual Status registerHotkey(const Hotkey &hotkey, std::function<void()> callback) = 0;

    // Returns Ok when the hotkey was registered or was not registered at all
    // (idempotent), Internal when the underlying ungrab failed.
    virtual Status unregisterHotkey(const Hotkey &hotkey) = 0;

    virtual void unregisterAll() = 0;
};

} // namespace deskmesh
