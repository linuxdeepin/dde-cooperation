// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <ApplicationServices/ApplicationServices.h>

#include "common/keysym.h"
#include "deskmesh/input.h"
#include "deskmesh/log.h"
#include "mac_keymap.h"
#include "macbackend.h"
#include "macsynthetic.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <utility>

namespace deskmesh {
namespace {

bool hasPostAccess()
{
#if defined(__MAC_10_15) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 101500
    if (__builtin_available(macOS 10.15, *))
        return CGPreflightPostEventAccess();
#endif
    return AXIsProcessTrusted();
}

CGEventFlags flagsForModifiers(uint32_t modifiers, bool alphaShift)
{
    CGEventFlags flags = 0;
    if (modifiers & ModifierShift)
        flags |= kCGEventFlagMaskShift;
    if (modifiers & ModifierControl)
        flags |= kCGEventFlagMaskControl;
    if (modifiers & (ModifierAlt | ModifierAltGr))
        flags |= kCGEventFlagMaskAlternate;
    if (modifiers & ModifierSuper)
        flags |= kCGEventFlagMaskCommand;
    if (alphaShift)
        flags |= kCGEventFlagMaskAlphaShift;
    return flags;
}

class MacInjector final : public IInputInjector, public IInputState {
public:
    MacInjector()
        : source_(CGEventSourceCreate(kCGEventSourceStateHIDSystemState))
    {
    }

    ~MacInjector() override
    {
        if (source_)
            CFRelease(source_);
    }

    Status movePointer(int x, int y) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Status ready = checkAccessLocked();
        if (!ready)
            return ready;

        CGEventType type = kCGEventMouseMoved;
        CGMouseButton button = kCGMouseButtonLeft;
        if (buttons_[1]) {
            type = kCGEventLeftMouseDragged;
        } else if (buttons_[3]) {
            type = kCGEventRightMouseDragged;
            button = kCGMouseButtonRight;
        } else if (buttons_[2] || buttons_[8] || buttons_[9]) {
            type = kCGEventOtherMouseDragged;
            button = kCGMouseButtonCenter;
        }

        CGEventRef event = CGEventCreateMouseEvent(source_, type, CGPointMake(x, y), button);
        if (!event)
            return Status(StatusCode::Internal, "CGEventCreateMouseEvent failed");
        postEventLocked(event, flags_);
        return Status();
    }

    Status button(int buttonNumber, bool pressed) override
    {
        if (buttonNumber <= 0)
            return Status(StatusCode::InvalidArgument, "button must be >= 1");

        if (buttonNumber >= 4 && buttonNumber <= 7) {
            if (!pressed)
                return Status();
            switch (buttonNumber) {
            case 4: return wheel(0, 1);
            case 5: return wheel(0, -1);
            case 6: return wheel(-1, 0);
            case 7: return wheel(1, 0);
            default: break;
            }
        }

        std::lock_guard<std::mutex> lock(mutex_);
        const Status ready = checkAccessLocked();
        if (!ready)
            return ready;
        return postButtonLocked(buttonNumber, pressed);
    }

    Status wheel(int deltaX, int deltaY) override
    {
        if (deltaX == 0 && deltaY == 0)
            return Status();

        std::lock_guard<std::mutex> lock(mutex_);
        const Status ready = checkAccessLocked();
        if (!ready)
            return ready;
        return postWheelLocked(deltaX, deltaY);
    }

    Status key(uint32_t keysym, bool pressed) override
    {
        if (keysym == 0)
            return Status(StatusCode::InvalidArgument, "keysym must not be 0");

        std::lock_guard<std::mutex> lock(mutex_);
        const Status ready = checkAccessLocked();
        if (!ready)
            return ready;

        std::vector<KeyChange> changes{{keysym, pressed}};
        return postKeyChangesLocked(changes);
    }

    Status flush() override { return Status(); }

    Status releaseAll() override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Status ready = checkAccessLocked();
        if (!ready)
            return ready;

        std::vector<KeyChange> changes;
        changes.reserve(pressedKeys_.size());
        for (const auto &entry : pressedKeys_)
            changes.push_back({entry.first, false});

        Status result;
        if (!changes.empty())
            result = postKeyChangesLocked(changes);
        if (!result)
            return result;

        for (int buttonNumber = 1; buttonNumber < 10; ++buttonNumber) {
            if (!buttons_[buttonNumber])
                continue;
            const Status status = postButtonLocked(buttonNumber, false);
            if (!status && result)
                result = status;
        }

        pressedKeys_.clear();
        modifierKeys_.clear();
        trackedModifiers_ = 0;
        flags_ = flagsForModifiers(0, alphaShift_);
        for (bool &pressed : buttons_)
            pressed = false;
        return result;
    }

    Status setModifierState(uint32_t modifiers) override
    {
        constexpr uint32_t kAllModifiers = ModifierShift | ModifierControl | ModifierAlt
            | ModifierMeta | ModifierSuper | ModifierAltGr;
        if ((modifiers & ~kAllModifiers) != 0)
            return Status(StatusCode::InvalidArgument, "unknown modifier bits");
        // macOS has no distinct Meta key.
        if ((modifiers & ModifierMeta) != 0) {
            return Status(StatusCode::NotSupported,
                          "macOS cannot synthesize a distinct Meta modifier");
        }

        std::lock_guard<std::mutex> lock(mutex_);
        const Status ready = checkAccessLocked();
        if (!ready)
            return ready;

        const uint32_t toRelease = trackedModifiers_ & ~modifiers;
        const uint32_t toPress = modifiers & ~trackedModifiers_;
        if (toRelease == 0 && toPress == 0)
            return Status();

        std::vector<KeyChange> changes;
        for (const auto &entry : modifierKeys_) {
            if ((toRelease & entry.second) != 0)
                changes.push_back({entry.first, false});
        }
        for (uint32_t bit = 1; bit <= ModifierAltGr; bit <<= 1) {
            if ((toPress & bit) == 0)
                continue;
            const uint32_t keysym = mac::modifierKeysym(bit);
            uint16_t keycode = 0;
            if (keysym == 0 || !mac::keysymToKeycode(keysym, &keycode)) {
                return Status(StatusCode::NotSupported,
                              "modifier has no macOS virtual keycode");
            }
            changes.push_back({keysym, true});
        }

        return postKeyChangesLocked(changes);
    }

    Status setLockState(const LockState &state) override
    {
        if (state.numLock || state.scrollLock) {
            return Status(StatusCode::NotSupported,
                          "macOS only supports synchronizing CapsLock");
        }

        std::lock_guard<std::mutex> lock(mutex_);
        const Status ready = checkAccessLocked();
        if (!ready)
            return ready;

        const bool current = currentAlphaShiftLocked();
        if (current == state.capsLock)
            return Status();

        std::vector<KeyChange> changes{
            {keysym::Caps_Lock, true},
            {keysym::Caps_Lock, false},
        };
        return postKeyChangesLocked(changes);
    }

    PointerState pointerState() override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        PointerState state;
        const CGPoint point = cursorLocationLocked();
        state.x = static_cast<int32_t>(std::llround(point.x));
        state.y = static_cast<int32_t>(std::llround(point.y));

        if (buttons_[1]
            || CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState,
                                        kCGMouseButtonLeft)) {
            state.buttons |= 1u << 0;
        }
        if (buttons_[2]
            || CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState,
                                        kCGMouseButtonCenter)) {
            state.buttons |= 1u << 1;
        }
        if (buttons_[3]
            || CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState,
                                        kCGMouseButtonRight)) {
            state.buttons |= 1u << 2;
        }
        for (int buttonNumber = 1; buttonNumber < 10; ++buttonNumber) {
            if (buttons_[buttonNumber])
                state.buttons |= 1u << (buttonNumber - 1);
        }
        state.grabbed = false;
        return state;
    }

private:
    struct TrackedKey {
        uint16_t keycode = 0;
        bool unicode = false;
        std::vector<UniChar> units;
    };

    struct KeyChange {
        uint32_t keysym;
        bool pressed;
    };

    struct BuiltKey {
        uint32_t keysym;
        bool pressed;
        TrackedKey tracked;
        CGEventRef event = nullptr;
        CGEventFlags flags = 0;
    };

    Status checkAccessLocked() const
    {
        // TCC queries are not free; re-check at most once per second so a
        // high-rate pointer stream does not turn into a syscall per event.
        const auto now = std::chrono::steady_clock::now();
        if (now - accessCheckedAt_ < std::chrono::seconds(1)) {
            if (accessGranted_)
                return Status();
        } else {
            accessGranted_ = hasPostAccess();
            accessCheckedAt_ = now;
            if (accessGranted_)
                return Status();
        }

        return Status(StatusCode::PermissionDenied,
                      "Accessibility permission is required to inject input "
                      "(System Settings > Privacy & Security > Accessibility)");
    }

    CGPoint cursorLocationLocked() const
    {
        CGEventRef probe = CGEventCreate(source_);
        if (!probe)
            return CGPointMake(0, 0);
        const CGPoint point = CGEventGetLocation(probe);
        CFRelease(probe);
        return point;
    }

    void postEventLocked(CGEventRef event, CGEventFlags flags)
    {
        CGEventSetFlags(event, flags);
        CGEventSetIntegerValueField(event, kCGEventSourceUserData,
                                    mac::kSyntheticEventUserData);
        CGEventPost(kCGHIDEventTap, event);
        CFRelease(event);
    }

    Status buildKeyEventLocked(uint32_t keysym, bool pressed, CGEventRef *event,
                               TrackedKey *tracked)
    {
        *event = nullptr;
        *tracked = TrackedKey();

        uint16_t keycode = 0;
        if (mac::keysymToKeycode(keysym, &keycode)) {
            *event = CGEventCreateKeyboardEvent(source_, keycode, pressed);
            tracked->keycode = keycode;
        } else {
            const uint32_t codePoint = keysym::toCodePoint(keysym);
            if (codePoint == 0) {
                char message[96] = {};
                std::snprintf(message, sizeof(message),
                              "keysym 0x%x has no macOS virtual keycode", keysym);
                return Status(StatusCode::NotSupported, message);
            }

            *event = CGEventCreateKeyboardEvent(source_, 0, pressed);
            if (!*event)
                return Status(StatusCode::Internal, "CGEventCreateKeyboardEvent failed");

            UniChar units[2] = {};
            UniCharCount count = 0;
            if (codePoint <= 0xffff) {
                units[0] = static_cast<UniChar>(codePoint);
                count = 1;
            } else {
                const uint32_t value = codePoint - 0x10000u;
                units[0] = static_cast<UniChar>(0xd800u + (value >> 10));
                units[1] = static_cast<UniChar>(0xdc00u + (value & 0x3ffu));
                count = 2;
            }
            CGEventKeyboardSetUnicodeString(*event, count, units);
            tracked->unicode = true;
            tracked->units.assign(units, units + count);
        }

        if (!*event)
            return Status(StatusCode::Internal, "CGEventCreateKeyboardEvent failed");
        CGEventSetIntegerValueField(*event, kCGKeyboardEventAutorepeat, 0);
        return Status();
    }

    Status postKeyChangesLocked(const std::vector<KeyChange> &changes)
    {
        if (changes.empty())
            return Status();

        // CapsLock changes must start from a live state, otherwise toggling it
        // could apply the wrong direction.
        for (const KeyChange &change : changes) {
            if (change.keysym == keysym::Caps_Lock && change.pressed)
                ensureAlphaSnapshotLocked();
        }

        uint32_t simulatedModifiers = trackedModifiers_;
        bool simulatedAlpha = alphaShift_;
        std::vector<BuiltKey> built;
        built.reserve(changes.size());

        for (const KeyChange &change : changes) {
            const uint32_t bit = mac::modifierBitForKeysym(change.keysym);
            if (bit != 0) {
                if (change.pressed)
                    simulatedModifiers |= bit;
                else
                    simulatedModifiers &= ~bit;
            } else if (change.keysym == keysym::Caps_Lock && change.pressed) {
                simulatedAlpha = !simulatedAlpha;
            }

            BuiltKey item;
            item.keysym = change.keysym;
            item.pressed = change.pressed;
            item.flags = flagsForModifiers(simulatedModifiers, simulatedAlpha);
            const Status status = buildKeyEventLocked(change.keysym, change.pressed,
                                                      &item.event, &item.tracked);
            if (!status) {
                for (BuiltKey &previous : built) {
                    if (previous.event)
                        CFRelease(previous.event);
                }
                return status;
            }
            built.push_back(std::move(item));
        }

        for (BuiltKey &item : built)
            postEventLocked(item.event, item.flags);

        const auto now = std::chrono::steady_clock::now();
        for (const BuiltKey &item : built) {
            if (item.pressed) {
                pressedKeys_[item.keysym] = item.tracked;
                const uint32_t bit = mac::modifierBitForKeysym(item.keysym);
                if (bit != 0)
                    modifierKeys_[item.keysym] = bit;
                if (item.keysym == keysym::Caps_Lock) {
                    alphaShift_ = !alphaShift_;
                    alphaSnapshotValid_ = true;
                    alphaApplied_ = true;
                    alphaAppliedAt_ = now;
                }
            } else {
                pressedKeys_.erase(item.keysym);
                modifierKeys_.erase(item.keysym);
            }
        }

        trackedModifiers_ = 0;
        for (const auto &entry : modifierKeys_)
            trackedModifiers_ |= entry.second;
        flags_ = flagsForModifiers(trackedModifiers_, alphaShift_);
        return Status();
    }

    Status postButtonLocked(int buttonNumber, bool pressed)
    {
        if (buttonNumber >= 4 && buttonNumber <= 7) {
            if (!pressed)
                return Status();
            switch (buttonNumber) {
            case 4: return postWheelLocked(0, 1);
            case 5: return postWheelLocked(0, -1);
            case 6: return postWheelLocked(-1, 0);
            case 7: return postWheelLocked(1, 0);
            default: break;
            }
        }
        if (buttonNumber <= 0 || buttonNumber > 9) {
            return Status(StatusCode::NotSupported,
                          "macOS supports mouse buttons 1..3, 8, 9 and wheel 4..7");
        }

        CGEventType type = kCGEventOtherMouseDown;
        CGMouseButton quartzButton = kCGMouseButtonCenter;
        switch (buttonNumber) {
        case 1:
            type = pressed ? kCGEventLeftMouseDown : kCGEventLeftMouseUp;
            quartzButton = kCGMouseButtonLeft;
            break;
        case 2:
            type = pressed ? kCGEventOtherMouseDown : kCGEventOtherMouseUp;
            quartzButton = kCGMouseButtonCenter;
            break;
        case 3:
            type = pressed ? kCGEventRightMouseDown : kCGEventRightMouseUp;
            quartzButton = kCGMouseButtonRight;
            break;
        case 8:
            type = pressed ? kCGEventOtherMouseDown : kCGEventOtherMouseUp;
            quartzButton = static_cast<CGMouseButton>(3);
            break;
        case 9:
            type = pressed ? kCGEventOtherMouseDown : kCGEventOtherMouseUp;
            quartzButton = static_cast<CGMouseButton>(4);
            break;
        default:
            return Status(StatusCode::NotSupported,
                          "macOS supports mouse buttons 1..3, 8, 9");
        }

        CGEventRef event = CGEventCreateMouseEvent(
            source_, type, cursorLocationLocked(), quartzButton);
        if (!event)
            return Status(StatusCode::Internal, "CGEventCreateMouseEvent failed");
        postEventLocked(event, flags_);
        buttons_[buttonNumber] = pressed;
        return Status();
    }

    Status postWheelLocked(int deltaX, int deltaY)
    {
        constexpr int kMaxDetentsPerCall = 100;
        deltaX = std::clamp(deltaX, -kMaxDetentsPerCall, kMaxDetentsPerCall);
        deltaY = std::clamp(deltaY, -kMaxDetentsPerCall, kMaxDetentsPerCall);

        CGEventRef event = CGEventCreateScrollWheelEvent(
            source_, kCGScrollEventUnitLine, 2, deltaY, deltaX);
        if (!event)
            return Status(StatusCode::Internal, "CGEventCreateScrollWheelEvent failed");
        CGEventSetLocation(event, cursorLocationLocked());
        postEventLocked(event, flags_);
        return Status();
    }

    void ensureAlphaSnapshotLocked()
    {
        if (alphaSnapshotValid_)
            return;
        const CGEventFlags flags = CGEventSourceFlagsState(
            kCGEventSourceStateCombinedSessionState);
        alphaShift_ = (flags & kCGEventFlagMaskAlphaShift) != 0;
        alphaSnapshotValid_ = true;
        alphaApplied_ = false;
        flags_ = flagsForModifiers(trackedModifiers_, alphaShift_);
    }

    bool currentAlphaShiftLocked()
    {
        const auto now = std::chrono::steady_clock::now();
        if (alphaApplied_
            && now - alphaAppliedAt_ < std::chrono::milliseconds(500)) {
            return alphaShift_;
        }

        // Read the session flag; a synthetic CapsLock event just posted may
        // not be visible here yet, which is why the grace period above exists.
        const CGEventFlags flags = CGEventSourceFlagsState(
            kCGEventSourceStateCombinedSessionState);
        alphaShift_ = (flags & kCGEventFlagMaskAlphaShift) != 0;
        alphaSnapshotValid_ = true;
        alphaApplied_ = false;
        flags_ = flagsForModifiers(trackedModifiers_, alphaShift_);
        return alphaShift_;
    }

    CGEventSourceRef source_ = nullptr;
    CGEventFlags flags_ = 0;
    bool buttons_[10] = {};

    std::map<uint32_t, TrackedKey> pressedKeys_;
    std::map<uint32_t, uint32_t> modifierKeys_;
    uint32_t trackedModifiers_ = 0;

    bool alphaShift_ = false;
    bool alphaSnapshotValid_ = false;
    bool alphaApplied_ = false;
    std::chrono::steady_clock::time_point alphaAppliedAt_{};

    mutable std::mutex mutex_;
    mutable bool accessGranted_ = false;
    mutable std::chrono::steady_clock::time_point accessCheckedAt_{};
};

} // namespace

namespace mac {

std::unique_ptr<IInputInjector> createInjector()
{
    return std::make_unique<MacInjector>();
}

} // namespace mac
} // namespace deskmesh
