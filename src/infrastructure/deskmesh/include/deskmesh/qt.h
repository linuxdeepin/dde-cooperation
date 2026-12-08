// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace deskmesh {

// Adapters between Qt's numeric key/button/modifier constants and the
// platform-neutral values used by this library.
//
// The declarations are Qt-free on purpose: consumers pass Qt enum values as
// int. The implementation is only built when Qt6 Core is available
// (libdeskmesh-qt) so the core library stays Qt-free.

// Qt::Key -> X11 keysym. Shifted ASCII characters are mapped to their base
// key (e.g. Qt::Key_Exclam -> XK_1); the caller sends Shift separately, which
// matches how remote input events are replayed.
uint32_t keysymFromQt(int qtKey);

// X11 keysym -> Qt::Key (Qt::Key_unknown when there is no mapping).
int qtKeyFromKeysym(uint32_t keysym);

// Qt::KeyboardModifiers -> X11 modifier mask (Shift/Control/Mod1/Mod4).
uint32_t x11ModifiersFromQt(int qtModifiers);

// X11 modifier mask -> Qt::KeyboardModifiers.
int qtModifiersFromX11(uint32_t x11Modifiers);

// Qt::MouseButton -> X11 button number (0 when there is no mapping).
int x11ButtonFromQt(int qtButton);

// X11 button number -> Qt::MouseButton (Qt::NoButton when unmapped).
int qtButtonFromX11(int x11Button);

} // namespace deskmesh
