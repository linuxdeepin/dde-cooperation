// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "export.h"
#include "types.h"

#include <functional>

namespace deskmesh {

// Injects synthetic input into the local session.
//
// Implementations are thread-safe: calls may be made from any thread and are
// serialized internally. Calls do not block waiting for the display server;
// use flush() when the caller needs the events to be visible immediately
// (e.g. before handing control to another subsystem).
class DESKMESH_EXPORT IInputInjector {
public:
    virtual ~IInputInjector() = default;

    // Move the pointer to absolute root coordinates (logical pixels).
    virtual Status movePointer(int x, int y) = 0;

    // Press or release a pointer button using X11 numbering:
    // 1=left, 2=middle, 3=right, 8/9=back/forward, 4/5=vertical wheel,
    // 6/7=horizontal wheel. The Windows and macOS backends translate these to
    // XBUTTON1/2 and the extra Quartz buttons respectively.
    virtual Status button(int button, bool pressed) = 0;

    // Scroll by `deltaX`/`deltaY` detents. Positive Y scrolls up, positive X
    // scrolls right. Each unit corresponds to one conventional wheel notch.
    virtual Status wheel(int deltaX, int deltaY) = 0;

    // Press or release the key identified by an X11 keysym (the canonical
    // platform-neutral value). The Windows and macOS backends translate it to
    // a native virtual key / virtual keycode, or inject the Unicode code
    // point directly when no native key exists. Modifier keys are ordinary
    // keys here: the caller is responsible for sending Shift/Control press
    // and release events around the modified key.
    virtual Status key(uint32_t keysym, bool pressed) = 0;

    // Flush queued requests to the display server. Returns Disconnected if the
    // connection is no longer usable.
    virtual Status flush() = 0;
};

// Captures global input. This is only required by cross-device cooperation
// (edge switching / forwarding); remote assistance drives its UI from its own
// window and only needs IInputInjector.
//
// The X11 implementation is marked experimental: it relies on XInput2 raw
// events, which are subject to server/compositor behavior. The Windows
// backend uses low-level hooks (WH_KEYBOARD_LL/WH_MOUSE_LL); the macOS
// backend uses a listen-only CGEventTap and requires the "Input Monitoring"
// privacy permission on macOS 10.15 and later.
class DESKMESH_EXPORT IInputCapture {
public:
    virtual ~IInputCapture() = default;

    virtual Status start() = 0;
    virtual void stop() = 0;

    // The callback is invoked on an internal capture thread. It must not
    // block; hand work off to the application's own queue if needed.
    virtual void setCallback(std::function<void(const InputEvent &)> callback) = 0;

    // Configure screen-edge detection. Events of type InputEvent::ScreenEdge
    // are emitted once each time the pointer enters a configured edge band.
    virtual Status setScreenEdge(const ScreenEdgeConfig &config) = 0;
};

// State of the local grab.
enum class GrabState {
    Grabbed,   // grab() succeeded and events are being taken over
    Ungrabbed, // ungrab()/stop() completed; local input is normal again
    Lost,      // the platform revoked the grab (focus loss, secure input, ...)
    Failed     // grab() could not be established; see the Status argument
};

struct GrabOptions {
    bool preserveFocus = false; // do not take keyboard focus
    bool hideCursor = true;     // hide the local cursor while grabbed
    int centerX = -1;           // recenter point; -1 means the default center
    int centerY = -1;
};

// Optional interface implemented by an IInputCapture object. Discover it with
// asInputGrabber(); the capture object owns the event loop and the grab window.
//
// While grabbed, the platform must stop delivering key/mouse events to local
// applications and report them through IInputCapture's callback instead. The
// motion events carry relative deltas (deltaX/deltaY); consumers must not use
// their absolute x/y as the remote cursor position.
class DESKMESH_EXPORT IInputGrabber {
public:
    virtual ~IInputGrabber() = default;

    // Enter grab mode. IInputCapture::start() is called implicitly if needed.
    // Implementations may retry the platform grab for about one second before
    // returning Conflict (another client owns the grab) or PermissionDenied.
    virtual Status grab(const GrabOptions &options = GrabOptions()) = 0;

    // Leave grab mode: release keys/buttons, restore focus/cursor and move the
    // local pointer to (returnX, returnY). The caller should place the point
    // inside the edge band by at least 2*thickness+1 pixels to avoid an
    // immediate screen-edge retrigger; the implementation also suppresses the
    // edge until the pointer leaves the band.
    virtual Status ungrab(int returnX, int returnY) = 0;

    virtual bool isGrabbed() const = 0;

    // Move the local pointer. While grabbed the warp is filtered by the
    // platform's sentinel mechanism and does not produce a motion event;
    // outside grab mode it is a plain warp and may be captured.
    virtual Status warpPointer(int x, int y) = 0;

    // Last known lock/group state. These do not block or make platform calls.
    virtual LockState lockState() const = 0;
    virtual PointerState pointerState() const = 0;

    // Invoked on the capture thread when the grab state changes. The callback
    // must not block or destroy the object.
    virtual void setGrabCallback(
        std::function<void(GrabState, const Status &)> callback) = 0;
};

// Optional interface implemented by an IInputInjector object. Discover it with
// asInputState(). It lets the receiving side release stuck keys and align
// modifier/lock state with the controlling side.
class DESKMESH_EXPORT IInputState {
public:
    virtual ~IInputState() = default;

    // Release every key/button this injector pressed and is still holding.
    virtual Status releaseAll() = 0;

    // Make the local lock state match `state`. Implementations must be
    // idempotent and must not change the keyboard layout group on X11.
    virtual Status setLockState(const LockState &state) = 0;

    // Make the local modifier state match `modifiers` (ModifierFlag bits) by
    // pressing/releasing the corresponding modifier keys. All-or-nothing: if
    // any required key is unavailable, return NotSupported without changing
    // state.
    virtual Status setModifierState(uint32_t modifiers) = 0;

    // Query the local pointer position and pressed buttons.
    virtual PointerState pointerState() = 0;
};

// Interface discovery helpers. These return nullptr when the object does not
// implement the optional interface (or when the argument is nullptr).
inline IInputGrabber *asInputGrabber(IInputCapture *capture) noexcept
{
    return dynamic_cast<IInputGrabber *>(capture);
}

inline IInputState *asInputState(IInputInjector *injector) noexcept
{
    return dynamic_cast<IInputState *>(injector);
}

} // namespace deskmesh
