// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Internal prelude for X11 translation units.
//
// It must be the first include in every .cpp that uses Xlib. The public
// types.h undefines Xlib's Status/KeyPress/... macros so that the ABI enum
// values can use those names; this header captures the numeric values before
// that happens.

#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>

namespace deskmesh::detail::x11const {

// Event type constants captured before types.h undefines the Xlib macros.
// An "Ev" prefix is required because the macro names themselves cannot be
// reused as C++ identifiers.
constexpr int EvKeyPress = KeyPress;
constexpr int EvKeyRelease = KeyRelease;
constexpr int EvButtonPress = ButtonPress;
constexpr int EvButtonRelease = ButtonRelease;
constexpr int EvMotionNotify = MotionNotify;
constexpr int EvPropertyNotify = PropertyNotify;
constexpr int EvSelectionClear = SelectionClear;
constexpr int EvSelectionNotify = SelectionNotify;
constexpr int EvSelectionRequest = SelectionRequest;
constexpr int EvMappingNotify = MappingNotify;
constexpr int EvClientMessage = ClientMessage;
constexpr int EvCreateNotify = CreateNotify;
constexpr int EvDestroyNotify = DestroyNotify;
constexpr int EvExpose = Expose;
constexpr int EvConfigureNotify = ConfigureNotify;
constexpr int EvReparentNotify = ReparentNotify;
constexpr int EvFocusIn = FocusIn;
constexpr int EvFocusOut = FocusOut;

} // namespace deskmesh::detail::x11const

#include "deskmesh/types.h"
