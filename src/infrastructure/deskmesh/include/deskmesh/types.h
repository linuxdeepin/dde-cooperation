// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Platform-neutral value types shared by every deskmesh backend.
// This header must stay free of X11/Wayland/Qt types so that it can be
// consumed by both GPL-3.0 applications (remote assistance, cross-device
// cooperation) without pulling in a platform toolkit.

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// <X11/Xlib.h> unfortunately defines Status as a macro (typedef int Status)
// and the event names below as numeric macros. Undefine them so this public
// type remains usable in translation units that include Xlib first.
// Applications that include Xlib after this header should include their
// platform headers first, or #undef these names themselves.
#ifdef Status
#undef Status
#endif
#ifdef KeyPress
#undef KeyPress
#endif
#ifdef KeyRelease
#undef KeyRelease
#endif
#ifdef ButtonPress
#undef ButtonPress
#endif
#ifdef ButtonRelease
#undef ButtonRelease
#endif

namespace deskmesh {

// Error model used across the ABI. Every fallible operation returns Status;
// exceptions never cross a public interface boundary.
enum class StatusCode {
    Ok = 0,
    NotSupported,      // capability/keysym/MIME not available in this backend
    PermissionDenied,  // e.g. XTest extension missing, input blocked
    InvalidArgument,   // caller supplied a bad coordinate/button/keysym
    Conflict,          // hotkey already grabbed by this or another client
    Disconnected,      // display/portal connection lost or unavailable
    Internal           // allocation, protocol, or unexpected platform error
};

struct Status {
    StatusCode code = StatusCode::Ok;
    std::string message;

    Status() = default;
    Status(StatusCode c, std::string msg = {}) : code(c), message(std::move(msg)) {}

    // true when the operation succeeded.
    explicit operator bool() const noexcept { return code == StatusCode::Ok; }
    bool operator==(StatusCode c) const noexcept { return code == c; }
    bool operator!=(StatusCode c) const noexcept { return code != c; }
};

inline const char *statusCodeName(StatusCode code) noexcept
{
    switch (code) {
    case StatusCode::Ok: return "Ok";
    case StatusCode::NotSupported: return "NotSupported";
    case StatusCode::PermissionDenied: return "PermissionDenied";
    case StatusCode::InvalidArgument: return "InvalidArgument";
    case StatusCode::Conflict: return "Conflict";
    case StatusCode::Disconnected: return "Disconnected";
    case StatusCode::Internal: return "Internal";
    }
    return "Unknown";
}

// Canonical modifier bits shared by every backend and by the wire protocol.
// The low six bits intentionally match barrier's KeyModifierMask so existing
// cross-device code can interoperate. These are *not* X11 modifier masks.
enum ModifierFlag : uint32_t {
    ModifierShift   = 0x0001,
    ModifierControl = 0x0002,
    ModifierAlt     = 0x0004, // macOS Option
    ModifierMeta    = 0x0008,
    ModifierSuper   = 0x0010, // Windows key / macOS Command
    ModifierAltGr   = 0x0020, // right Alt / ISO_Level3_Shift
};

inline const char *modifierFlagName(uint32_t flag) noexcept
{
    switch (flag) {
    case ModifierShift: return "Shift";
    case ModifierControl: return "Control";
    case ModifierAlt: return "Alt";
    case ModifierMeta: return "Meta";
    case ModifierSuper: return "Super";
    case ModifierAltGr: return "AltGr";
    default: return "Unknown";
    }
}

// Lock and keyboard-group state at the time an event was produced.
// `group` is the XKB group on X11, a platform layout index on Windows and a
// stable input-source index on macOS; platforms without a concept report 0.
struct LockState {
    bool capsLock = false;
    bool numLock = false;
    bool scrollLock = false;
    uint32_t group = 0;

    bool operator==(const LockState &other) const noexcept
    {
        return capsLock == other.capsLock && numLock == other.numLock
            && scrollLock == other.scrollLock && group == other.group;
    }
    bool operator!=(const LockState &other) const noexcept { return !(*this == other); }
};

// Last known pointer state. `buttons` is a bitmask: bit 0 is button 1.
struct PointerState {
    int32_t x = 0;
    int32_t y = 0;
    uint32_t buttons = 0;
    bool grabbed = false;
};

// A single input event.
//
// Coordinate space: absolute root coordinates in logical pixels, matching the
// values reported by IScreenLayout. The origin is the top-left of the virtual
// desktop; multi-monitor layouts may use negative coordinates.
//
// Wheel semantics: deltaX/deltaY are expressed in detents (one notch of a
// conventional wheel), not in Qt angle units. Positive deltaY scrolls up
// (away from the user), positive deltaX scrolls right.
//
// keysym follows the X11 keysym numbering (the canonical platform-neutral
// value used by this ABI on every platform; the Windows and macOS backends
// translate it to/from native virtual keys). Unicode code points may be
// encoded as 0x01000000 | codepoint, per the X11 Unicode keysym convention.
//
// Key events report the *base* keysym (level 0, without Shift/CapsLock
// interpretation) plus the modifier/lock state at the time of the event. The
// receiving side applies the modifier state itself; this avoids baking
// CapsLock into the keysym and keeps the two ends in sync.
struct InputEvent {
    enum class Type {
        KeyPress,
        KeyRelease,
        PointerMotion,
        ButtonPress,
        ButtonRelease,
        Wheel,
        ScreenEdge
    };

    Type type = Type::KeyPress;
    uint32_t keysym = 0;      // platform-neutral keysym
    int32_t x = 0;            // absolute pointer x (root coordinates)
    int32_t y = 0;            // absolute pointer y (root coordinates)
    int32_t button = 0;       // 1=left 2=middle 3=right 8/9=back/forward
    int32_t deltaX = 0;       // wheel/motion delta
    int32_t deltaY = 0;       // wheel/motion delta
    uint64_t timestampUs = 0; // monotonic server timestamp, microseconds

    uint32_t modifiers = 0;   // ModifierFlag bits at event time
    LockState lockState;      // Caps/Num/Scroll and keyboard group
    bool isRepeat = false;    // auto-repeat KeyPress, not a new physical press
};

inline const char *inputEventTypeName(InputEvent::Type type) noexcept
{
    switch (type) {
    case InputEvent::Type::KeyPress: return "KeyPress";
    case InputEvent::Type::KeyRelease: return "KeyRelease";
    case InputEvent::Type::PointerMotion: return "PointerMotion";
    case InputEvent::Type::ButtonPress: return "ButtonPress";
    case InputEvent::Type::ButtonRelease: return "ButtonRelease";
    case InputEvent::Type::Wheel: return "Wheel";
    case InputEvent::Type::ScreenEdge: return "ScreenEdge";
    }
    return "Unknown";
}

// Geometry of one output/monitor in the virtual desktop.
// x/y/width/height are logical pixels/points; rotation is 0/90/180/270
// degrees. On Windows the coordinates use the process's DPI view (the same
// view SendInput uses); on macOS they are Quartz global points.
struct ScreenInfo {
    std::string name;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    double scale = 1.0;
    int rotation = 0;
    bool primary = false;
};

// Global hotkey. `modifiers` uses the X11 modifier mask semantics
// (ShiftMask=1, LockMask=2, ControlMask=4, Mod1Mask=8, ..., Mod4Mask=64).
struct Hotkey {
    uint32_t keysym = 0;
    uint32_t modifiers = 0;

    bool operator==(const Hotkey &other) const noexcept
    {
        return keysym == other.keysym && modifiers == other.modifiers;
    }
};

// Configuration for screen-edge detection on IInputCapture. Edges are
// disabled by default. `thickness` is the trigger band in pixels measured
// from the physical edge; `cornerSize` excludes that many pixels at both
// ends of an edge (0 keeps the full edge active).
struct ScreenEdgeConfig {
    bool left = false;
    bool right = false;
    bool top = false;
    bool bottom = false;
    int thickness = 1;
    int cornerSize = 0;
};

// One MIME payload. Provided for adapters that need to carry a payload plus
// its type through their own queues without losing the association.
struct MimeData {
    std::string mimeType;
    std::vector<uint8_t> data;
};

// Capabilities advertised by a backend. A false flag means the corresponding
// create*() factory returns nullptr and calls on that interface are not
// expected to be made.
struct BackendCapabilities {
    bool inputInject = false;
    bool inputCapture = false;
    bool clipboard = false;
    bool screenLayout = false;
    bool globalHotkey = false;
    bool screenCast = false;
    bool inputGrab = false;        // IInputGrabber is available
    bool inputState = false;       // IInputState is available
    bool clipboardPrimary = false; // IClipboardSelection supports Primary
};

} // namespace deskmesh
