// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "x11keymap.h"

#include <X11/keysym.h>

namespace deskmesh::x11 {

KeyCode Keymap::keycodeFor(uint32_t keysym)
{
    const auto cached = cache_.find(keysym);
    if (cached != cache_.end())
        return cached->second;

    KeyCode keycode = XKeysymToKeycode(display_, static_cast<KeySym>(keysym));

    // A Unicode keysym (0x01000000 | codepoint) often has no direct keycode;
    // fall back to the Latin-1 keysym when one exists.
    if (keycode == 0 && (keysym & 0xff000000u) == 0x01000000u) {
        const uint32_t codepoint = keysym & 0x00ffffffu;
        if (codepoint <= 0xff)
            keycode = XKeysymToKeycode(display_, static_cast<KeySym>(codepoint));
    }

    cache_.emplace(keysym, keycode);
    return keycode;
}

} // namespace deskmesh::x11
