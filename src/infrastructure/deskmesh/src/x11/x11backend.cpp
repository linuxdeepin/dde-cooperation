// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// Xlib must be included before the public headers in this translation unit:
// <X11/Xlib.h> defines Status and the event names as macros, and types.h
// undefines them once. If Xlib came later it would redefine the macros and
// break the public Status/InputEvent types.
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>

#include "x11prelude.h"
#include "x11backend.h"
#include "x11keymap.h"

#include "common/x11util.h"
#include "common/util.h"
#include "deskmesh/log.h"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace deskmesh {
namespace {

class X11Injector final : public IInputInjector, public IInputState {
public:
    X11Injector()
        : guard_(std::make_unique<detail::XErrorGuard>())
    {
    }

    ~X11Injector() override
    {
        std::lock_guard<std::mutex> lock(dpy_.mutex());
        restoreSpareKeycodeLocked();
        keymap_.reset();
        dpy_.close();
    }

    Status init()
    {
        std::lock_guard<std::mutex> lock(dpy_.mutex());
        if (!dpy_.open())
            return Status(StatusCode::Disconnected,
                          "cannot open X display " + detail::getEnv("DISPLAY"));

        int eventBase = 0;
        int errorBase = 0;
        if (!XTestQueryExtension(dpy_.get(), &eventBase, &errorBase,
                                 &xtestEventBase_, &xtestErrorBase_)) {
            logMessage(LogLevel::Warning,
                       "XTest extension is unavailable; input injection is disabled");
            return Status(StatusCode::NotSupported, "XTest extension is unavailable");
        }

        xtest_ = true;

        int xkbOpcode = 0;
        int xkbEventBase = 0;
        int xkbErrorBase = 0;
        int major = 1;
        int minor = 0;
        if (XkbQueryExtension(dpy_.get(), &xkbOpcode, &xkbEventBase, &xkbErrorBase,
                              &major, &minor)) {
            xkb_ = true;
            capsMask_ = XkbKeysymToModifiers(dpy_.get(), XK_Caps_Lock);
            numMask_ = XkbKeysymToModifiers(dpy_.get(), XK_Num_Lock);
            scrollMask_ = XkbKeysymToModifiers(dpy_.get(), XK_Scroll_Lock);
        } else {
            logMessage(LogLevel::Warning,
                       "XKB extension is unavailable; lock-state sync is disabled");
        }

        findSpareKeycodeLocked();
        keymap_ = std::make_unique<x11::Keymap>(dpy_.get());
        return Status();
    }

    Status movePointer(int x, int y) override
    {
        std::lock_guard<std::mutex> lock(dpy_.mutex());
        const Status ready = checkReadyLocked();
        if (!ready)
            return ready;

        if (!XTestFakeMotionEvent(dpy_.get(), DefaultScreen(dpy_.get()), x, y, CurrentTime))
            return Status(StatusCode::Internal, "XTestFakeMotionEvent failed");
        return Status();
    }

    Status button(int buttonNumber, bool pressed) override
    {
        if (buttonNumber <= 0)
            return Status(StatusCode::InvalidArgument, "button must be >= 1");

        std::lock_guard<std::mutex> lock(dpy_.mutex());
        const Status ready = checkReadyLocked();
        if (!ready)
            return ready;

        if (!XTestFakeButtonEvent(dpy_.get(), static_cast<unsigned int>(buttonNumber),
                                  pressed ? True : False, CurrentTime))
            return Status(StatusCode::Internal, "XTestFakeButtonEvent failed");

        if (pressed)
            pressedButtons_.insert(buttonNumber);
        else
            pressedButtons_.erase(buttonNumber);
        return Status();
    }

    Status wheel(int deltaX, int deltaY) override
    {
        if (deltaX == 0 && deltaY == 0)
            return Status();

        constexpr int kMaxDetentsPerCall = 100;
        if (std::abs(deltaX) > kMaxDetentsPerCall || std::abs(deltaY) > kMaxDetentsPerCall) {
            logMessage(LogLevel::Warning,
                       "wheel delta clamped to " + std::to_string(kMaxDetentsPerCall)
                           + " detents per call");
            deltaX = std::clamp(deltaX, -kMaxDetentsPerCall, kMaxDetentsPerCall);
            deltaY = std::clamp(deltaY, -kMaxDetentsPerCall, kMaxDetentsPerCall);
        }

        std::lock_guard<std::mutex> lock(dpy_.mutex());
        const Status ready = checkReadyLocked();
        if (!ready)
            return ready;

        // X11 maps wheel motion onto buttons 4/5 (vertical) and 6/7
        // (horizontal). Each detent is a press followed by a release.
        auto click = [this](int buttonNumber) {
            XTestFakeButtonEvent(dpy_.get(), static_cast<unsigned int>(buttonNumber),
                                 True, CurrentTime);
            XTestFakeButtonEvent(dpy_.get(), static_cast<unsigned int>(buttonNumber),
                                 False, CurrentTime);
        };

        const int verticalButton = deltaY > 0 ? 4 : 5;
        for (int i = 0; i < std::abs(deltaY); ++i)
            click(verticalButton);

        const int horizontalButton = deltaX > 0 ? 7 : 6;
        for (int i = 0; i < std::abs(deltaX); ++i)
            click(horizontalButton);

        return Status();
    }

    Status key(uint32_t keysym, bool pressed) override
    {
        if (keysym == 0)
            return Status(StatusCode::InvalidArgument, "keysym must not be 0");

        std::lock_guard<std::mutex> lock(dpy_.mutex());
        const Status ready = checkReadyLocked();
        if (!ready)
            return ready;

        const KeyCode keycode = keymap_->keycodeFor(keysym);
        if (keycode == 0
            || XkbKeycodeToKeysym(dpy_.get(), keycode, 0, 0)
                    != static_cast<KeySym>(keysym)) {
            // Unicode, dead keys and shifted-level symbols have no level-0
            // keycode. Remap a spare keycode for the duration of the press.
            return sendSpareKeyLocked(keysym, pressed);
        }

        if (!XTestFakeKeyEvent(dpy_.get(), keycode, pressed ? True : False, CurrentTime))
            return Status(StatusCode::Internal, "XTestFakeKeyEvent failed");

        updateKeyTrackingLocked(keycode, keysym, pressed);
        return Status();
    }

    Status releaseAll() override
    {
        std::lock_guard<std::mutex> lock(dpy_.mutex());
        const Status ready = checkReadyLocked();
        if (!ready)
            return ready;

        for (const KeyCode keycode : pressedKeys_) {
            XTestFakeKeyEvent(dpy_.get(), keycode, False, CurrentTime);
        }
        for (const int buttonNumber : pressedButtons_) {
            XTestFakeButtonEvent(dpy_.get(), static_cast<unsigned int>(buttonNumber),
                                 False, CurrentTime);
        }

        restoreSpareKeycodeLocked();
        pressedKeys_.clear();
        pressedButtons_.clear();
        modifierKeys_.clear();
        trackedModifiers_ = 0;
        XSync(dpy_.get(), False);
        return Status();
    }

    Status setModifierState(uint32_t modifiers) override
    {
        constexpr uint32_t kAllModifiers = ModifierShift | ModifierControl | ModifierAlt
            | ModifierMeta | ModifierSuper | ModifierAltGr;
        if ((modifiers & ~kAllModifiers) != 0)
            return Status(StatusCode::InvalidArgument, "unknown modifier bits");

        std::lock_guard<std::mutex> lock(dpy_.mutex());
        const Status ready = checkReadyLocked();
        if (!ready)
            return ready;

        const uint32_t current = trackedModifiers_;
        const uint32_t toRelease = current & ~modifiers;
        const uint32_t toPress = modifiers & ~current;
        if (toRelease == 0 && toPress == 0)
            return Status();

        struct Change {
            uint32_t bit;
            KeyCode keycode;
        };
        // Release every tracked key that contributes to a bit being removed;
        // this handles both left/right variants and keys pressed explicitly by
        // key() before setModifierState() was called.
        std::vector<Change> releases;
        for (const auto &entry : modifierKeys_) {
            if ((toRelease & entry.second) != 0)
                releases.push_back({entry.second, entry.first});
        }

        std::vector<Change> presses;
        auto collectPresses = [this](uint32_t bits, std::vector<Change> *changes) -> Status {
            static const struct {
                uint32_t bit;
                uint32_t keysym;
            } kMap[] = {
                {ModifierShift, XK_Shift_L},
                {ModifierControl, XK_Control_L},
                {ModifierAlt, XK_Alt_L},
                {ModifierMeta, XK_Meta_L},
                {ModifierSuper, XK_Super_L},
                {ModifierAltGr, XK_ISO_Level3_Shift},
            };

            for (const auto &entry : kMap) {
                if ((bits & entry.bit) == 0)
                    continue;
                const KeyCode keycode = keymap_->keycodeFor(entry.keysym);
                if (keycode == 0) {
                    char message[128] = {};
                    std::snprintf(message, sizeof(message),
                                  "no keycode mapped to modifier keysym 0x%x",
                                  entry.keysym);
                    return Status(StatusCode::NotSupported, message);
                }
                changes->push_back({entry.bit, keycode});
            }
            return Status();
        };

        // Validate everything before changing state so a missing keycode
        // cannot leave the injector half-way through a transition.
        const Status status = collectPresses(toPress, &presses);
        if (!status)
            return status;

        for (const Change &change : releases) {
            XTestFakeKeyEvent(dpy_.get(), change.keycode, False, CurrentTime);
            pressedKeys_.erase(change.keycode);
            modifierKeys_.erase(change.keycode);
        }
        for (const Change &change : presses) {
            XTestFakeKeyEvent(dpy_.get(), change.keycode, True, CurrentTime);
            pressedKeys_.insert(change.keycode);
            modifierKeys_[change.keycode] = change.bit;
        }

        trackedModifiers_ = recomputeModifiersLocked();
        XSync(dpy_.get(), False);
        return Status();
    }

    Status setLockState(const LockState &state) override
    {
        std::lock_guard<std::mutex> lock(dpy_.mutex());
        const Status ready = checkReadyLocked();
        if (!ready)
            return ready;
        if (!xkb_)
            return Status(StatusCode::NotSupported, "XKB extension is unavailable");

        XSync(dpy_.get(), False);
        XkbStateRec current{};
        if (XkbGetState(dpy_.get(), XkbUseCoreKbd, &current) != Success)
            return Status(StatusCode::Internal, "XkbGetState failed");

        const bool capsLock = capsMask_ != 0 && (current.locked_mods & capsMask_) != 0;
        const bool numLock = numMask_ != 0 && (current.locked_mods & numMask_) != 0;
        const bool scrollLock = scrollMask_ != 0
            && (current.locked_mods & scrollMask_) != 0;

        struct Toggle {
            bool desired;
            bool current;
            uint32_t keysym;
        };
        const Toggle toggles[] = {
            {state.capsLock, capsLock, XK_Caps_Lock},
            {state.numLock, numLock, XK_Num_Lock},
            {state.scrollLock, scrollLock, XK_Scroll_Lock},
        };

        // Validate keycodes first; group is informational and intentionally
        // not applied with XkbLockGroup.
        for (const Toggle &toggle : toggles) {
            if (toggle.desired == toggle.current)
                continue;
            if (keymap_->keycodeFor(toggle.keysym) == 0) {
                char message[128] = {};
                std::snprintf(message, sizeof(message),
                              "no keycode mapped to lock keysym 0x%x", toggle.keysym);
                return Status(StatusCode::NotSupported, message);
            }
        }

        for (const Toggle &toggle : toggles) {
            if (toggle.desired == toggle.current)
                continue;
            const KeyCode keycode = keymap_->keycodeFor(toggle.keysym);
            XTestFakeKeyEvent(dpy_.get(), keycode, True, CurrentTime);
            XTestFakeKeyEvent(dpy_.get(), keycode, False, CurrentTime);
        }

        XSync(dpy_.get(), False);
        return Status();
    }

    PointerState pointerState() override
    {
        std::lock_guard<std::mutex> lock(dpy_.mutex());
        PointerState state;
        if (!dpy_)
            return state;

        Window rootReturn = 0;
        Window childReturn = 0;
        int rootX = 0;
        int rootY = 0;
        int windowX = 0;
        int windowY = 0;
        unsigned int mask = 0;
        const Window root = DefaultRootWindow(dpy_.get());
        if (!XQueryPointer(dpy_.get(), root, &rootReturn, &childReturn, &rootX, &rootY,
                           &windowX, &windowY, &mask)) {
            return state;
        }

        state.x = rootX;
        state.y = rootY;
        if (mask & Button1Mask) state.buttons |= 1u << 0;
        if (mask & Button2Mask) state.buttons |= 1u << 1;
        if (mask & Button3Mask) state.buttons |= 1u << 2;
        if (mask & Button4Mask) state.buttons |= 1u << 3;
        if (mask & Button5Mask) state.buttons |= 1u << 4;
        for (const int buttonNumber : pressedButtons_) {
            if (buttonNumber > 0 && buttonNumber <= 32)
                state.buttons |= 1u << (buttonNumber - 1);
        }
        return state;
    }

    Status flush() override
    {
        std::lock_guard<std::mutex> lock(dpy_.mutex());
        if (!dpy_)
            return Status(StatusCode::Disconnected, "display is closed");
        XSync(dpy_.get(), False);
        return Status();
    }

private:
    void findSpareKeycodeLocked()
    {
        int minKeycode = 0;
        int maxKeycode = 0;
        XDisplayKeycodes(dpy_.get(), &minKeycode, &maxKeycode);
        if (maxKeycode < minKeycode)
            return;

        int keysymsPerKeycode = 0;
        KeySym *mapping = XGetKeyboardMapping(dpy_.get(), minKeycode,
                                              maxKeycode - minKeycode + 1,
                                              &keysymsPerKeycode);
        if (!mapping || keysymsPerKeycode <= 0) {
            if (mapping)
                XFree(mapping);
            return;
        }

        for (int keycode = minKeycode; keycode <= maxKeycode; ++keycode) {
            bool unused = true;
            for (int level = 0; level < keysymsPerKeycode; ++level) {
                if (mapping[(keycode - minKeycode) * keysymsPerKeycode + level]
                    != NoSymbol) {
                    unused = false;
                    break;
                }
            }
            if (unused) {
                spareKeycode_ = static_cast<KeyCode>(keycode);
                break;
            }
        }
        XFree(mapping);
    }

    void restoreSpareKeycodeLocked()
    {
        if (spareKeycode_ == 0 || spareKeysyms_.empty())
            return;
        KeySym none = NoSymbol;
        XChangeKeyboardMapping(dpy_.get(), spareKeycode_, 1, &none, 1);
        XSync(dpy_.get(), False);
        spareKeysyms_.clear();
    }

    Status sendSpareKeyLocked(uint32_t keysym, bool pressed)
    {
        if (spareKeycode_ == 0)
            return Status(StatusCode::NotSupported,
                          "no spare keycode is available for this keysym");

        if (!pressed) {
            if (spareKeysyms_.erase(keysym) == 0)
                return Status();
            XTestFakeKeyEvent(dpy_.get(), spareKeycode_, False, CurrentTime);
            updateKeyTrackingLocked(spareKeycode_, keysym, false);
            if (spareKeysyms_.empty()) {
                KeySym none = NoSymbol;
                XChangeKeyboardMapping(dpy_.get(), spareKeycode_, 1, &none, 1);
                XSync(dpy_.get(), False);
            }
            return Status();
        }

        // Only one temporary keycode mapping exists at a time.
        if (!spareKeysyms_.empty()) {
            for (const uint32_t old : spareKeysyms_) {
                XTestFakeKeyEvent(dpy_.get(), spareKeycode_, False, CurrentTime);
                updateKeyTrackingLocked(spareKeycode_, old, false);
            }
            spareKeysyms_.clear();
            KeySym none = NoSymbol;
            XChangeKeyboardMapping(dpy_.get(), spareKeycode_, 1, &none, 1);
            XSync(dpy_.get(), False);
        }

        KeySym symbol = static_cast<KeySym>(keysym);
        XChangeKeyboardMapping(dpy_.get(), spareKeycode_, 1, &symbol, 1);
        XSync(dpy_.get(), False);
        if (!XTestFakeKeyEvent(dpy_.get(), spareKeycode_, True, CurrentTime))
            return Status(StatusCode::Internal, "XTestFakeKeyEvent failed");

        spareKeysyms_.insert(keysym);
        updateKeyTrackingLocked(spareKeycode_, keysym, true);
        return Status();
    }

    Status checkReadyLocked() const
    {
        if (!dpy_)
            return Status(StatusCode::Disconnected, "display is closed");
        if (!xtest_)
            return Status(StatusCode::NotSupported, "XTest extension is unavailable");
        return Status();
    }

    static uint32_t modifierBitForKeysym(uint32_t keysym) noexcept
    {
        switch (keysym) {
        case XK_Shift_L:
        case XK_Shift_R: return ModifierShift;
        case XK_Control_L:
        case XK_Control_R: return ModifierControl;
        case XK_Alt_L:
        case XK_Alt_R: return ModifierAlt;
        case XK_Meta_L:
        case XK_Meta_R: return ModifierMeta;
        case XK_Super_L:
        case XK_Super_R: return ModifierSuper;
        case XK_ISO_Level3_Shift: return ModifierAltGr;
        default: return 0;
        }
    }

    uint32_t recomputeModifiersLocked() const
    {
        uint32_t modifiers = 0;
        for (const auto &entry : modifierKeys_)
            modifiers |= entry.second;
        return modifiers;
    }

    void updateKeyTrackingLocked(KeyCode keycode, uint32_t keysym, bool pressed)
    {
        const uint32_t bit = modifierBitForKeysym(keysym);
        if (pressed) {
            pressedKeys_.insert(keycode);
            if (bit != 0) {
                modifierKeys_[keycode] = bit;
                trackedModifiers_ = recomputeModifiersLocked();
            }
        } else {
            pressedKeys_.erase(keycode);
            if (bit != 0) {
                modifierKeys_.erase(keycode);
                trackedModifiers_ = recomputeModifiersLocked();
            }
        }
    }

    std::unique_ptr<detail::XErrorGuard> guard_;
    detail::DisplayHandle dpy_;
    bool xtest_ = false;
    int xtestEventBase_ = 0;
    int xtestErrorBase_ = 0;
    bool xkb_ = false;
    unsigned int capsMask_ = 0;
    unsigned int numMask_ = 0;
    unsigned int scrollMask_ = 0;
    std::unique_ptr<x11::Keymap> keymap_;
    KeyCode spareKeycode_ = 0;
    std::unordered_set<uint32_t> spareKeysyms_;
    std::unordered_set<KeyCode> pressedKeys_;
    std::unordered_set<int> pressedButtons_;
    std::unordered_map<KeyCode, uint32_t> modifierKeys_;
    uint32_t trackedModifiers_ = 0;
};

class X11Backend final : public IBackend {
public:
    std::string name() const override { return "x11"; }

    BackendCapabilities capabilities() const override
    {
        BackendCapabilities caps;
        caps.inputInject = true;
        caps.inputCapture = true; // experimental (XInput2 raw events)
        caps.clipboard = true;
        caps.screenLayout = true;
        caps.globalHotkey = true;
        caps.screenCast = false;
        caps.inputGrab = true;
        caps.inputState = true;
        caps.clipboardPrimary = true;
        return caps;
    }

    std::unique_ptr<IInputInjector> createInputInjector() override
    {
        auto injector = std::make_unique<X11Injector>();
        const Status status = injector->init();
        if (!status) {
            logMessage(LogLevel::Warning,
                       std::string("X11 injector initialisation failed: ") + status.message);
        }
        return injector;
    }

    std::unique_ptr<IInputCapture> createInputCapture() override
    {
        return x11::createCapture();
    }

    std::unique_ptr<IClipboard> createClipboard() override
    {
        return x11::createClipboard();
    }

    std::unique_ptr<IScreenLayout> createScreenLayout() override
    {
        return x11::createScreenLayout();
    }

    std::unique_ptr<IGlobalHotkey> createGlobalHotkey() override
    {
        return x11::createHotkey();
    }
};

} // namespace

namespace detail {

std::unique_ptr<IBackend> createX11Backend()
{
    return std::make_unique<X11Backend>();
}

bool x11DisplayAvailable(std::string *reason)
{
    const std::string display = getEnv("DISPLAY");
    if (display.empty()) {
        if (reason)
            *reason = "DISPLAY is not set";
        return false;
    }

    ensureXlibThreads();
    Display *connection = XOpenDisplay(nullptr);
    if (!connection) {
        if (reason)
            *reason = "cannot open X display " + display;
        return false;
    }

    XCloseDisplay(connection);
    if (reason)
        reason->clear();
    return true;
}

} // namespace detail
} // namespace deskmesh
