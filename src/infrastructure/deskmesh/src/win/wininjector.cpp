// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "winprelude.h"

#include "common/keysym.h"
#include "deskmesh/input.h"
#include "deskmesh/log.h"
#include "win_keymap.h"
#include "winbackend.h"
#include "winutil.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <utility>

namespace deskmesh {
namespace {

class WindowsInjector final : public IInputInjector, public IInputState {
public:
    Status movePointer(int x, int y) override
    {
        const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (vw <= 1 || vh <= 1)
            return Status(StatusCode::Disconnected, "virtual screen geometry is unavailable");

        // SendInput absolute coordinates are normalised to 0..65535 across
        // the virtual desktop; VIRTUALDESK makes that span all monitors.
        LONG nx = static_cast<LONG>(((static_cast<LONG>(x) - vx) * 65535) / (vw - 1));
        LONG ny = static_cast<LONG>(((static_cast<LONG>(y) - vy) * 65535) / (vh - 1));
        nx = std::clamp<LONG>(nx, 0, 65535);
        ny = std::clamp<LONG>(ny, 0, 65535);

        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.dx = nx;
        input.mi.dy = ny;
        input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        return send(&input, 1);
    }

    Status button(int buttonNumber, bool pressed) override
    {
        if (buttonNumber <= 0)
            return Status(StatusCode::InvalidArgument, "button must be >= 1");

        // X11 wheel buttons. Windows has no press/release wheel semantics, so
        // the press produces one detent and the release is ignored.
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

        DWORD downFlag = 0;
        DWORD upFlag = 0;
        DWORD mouseData = 0;
        if (!mouseButtonFlags(buttonNumber, &downFlag, &upFlag, &mouseData)) {
            return Status(StatusCode::NotSupported,
                          "Windows supports mouse buttons 1,2,3,8,9 and wheel 4..7");
        }

        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = pressed ? downFlag : upFlag;
        input.mi.mouseData = mouseData;

        std::lock_guard<std::mutex> lock(mutex_);
        const Status status = sendLocked(&input, 1);
        if (!status)
            return status;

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

        INPUT inputs[2]{};
        UINT count = 0;
        if (deltaY != 0) {
            inputs[count].type = INPUT_MOUSE;
            inputs[count].mi.dwFlags = MOUSEEVENTF_WHEEL;
            inputs[count].mi.mouseData = static_cast<DWORD>(deltaY * WHEEL_DELTA);
            ++count;
        }
        if (deltaX != 0) {
            inputs[count].type = INPUT_MOUSE;
            inputs[count].mi.dwFlags = MOUSEEVENTF_HWHEEL;
            inputs[count].mi.mouseData = static_cast<DWORD>(deltaX * WHEEL_DELTA);
            ++count;
        }
        return send(inputs, count);
    }

    Status key(uint32_t keysym, bool pressed) override
    {
        if (keysym == 0)
            return Status(StatusCode::InvalidArgument, "keysym must not be 0");

        std::lock_guard<std::mutex> lock(mutex_);

        if (pressed && isLockKeysym(keysym))
            ensureLockSnapshotLocked();

        std::vector<INPUT> inputs;
        std::vector<TrackedKey> units;
        const Status built = buildKeyInputs(keysym, pressed, &inputs, &units);
        if (!built)
            return built;

        const Status status = sendLocked(inputs.data(), static_cast<UINT>(inputs.size()));
        if (!status)
            return status;

        if (pressed)
            trackKeyPressLocked(keysym, units);
        else
            trackKeyReleaseLocked(keysym);
        return Status();
    }

    Status flush() override { return Status(); }

    Status releaseAll() override
    {
        std::lock_guard<std::mutex> lock(mutex_);

        std::vector<INPUT> inputs;
        for (const auto &entry : pressedKeys_) {
            for (const TrackedKey &unit : entry.second) {
                INPUT input{};
                input.type = INPUT_KEYBOARD;
                input.ki.wVk = unit.vk;
                input.ki.wScan = unit.scan;
                input.ki.dwFlags = unit.flags | KEYEVENTF_KEYUP;
                inputs.push_back(input);
            }
        }

        for (const int buttonNumber : pressedButtons_) {
            DWORD downFlag = 0;
            DWORD upFlag = 0;
            DWORD mouseData = 0;
            if (!mouseButtonFlags(buttonNumber, &downFlag, &upFlag, &mouseData))
                continue;
            INPUT input{};
            input.type = INPUT_MOUSE;
            input.mi.dwFlags = upFlag;
            input.mi.mouseData = mouseData;
            inputs.push_back(input);
        }

        if (inputs.empty()) {
            pressedKeys_.clear();
            pressedButtons_.clear();
            modifierKeys_.clear();
            trackedModifiers_ = 0;
            return Status();
        }

        const Status status = sendLocked(inputs.data(), static_cast<UINT>(inputs.size()));
        if (!status)
            return status;

        pressedKeys_.clear();
        pressedButtons_.clear();
        modifierKeys_.clear();
        trackedModifiers_ = 0;
        lockStateApplied_ = false;
        return Status();
    }

    Status setModifierState(uint32_t modifiers) override
    {
        constexpr uint32_t kAllModifiers = ModifierShift | ModifierControl | ModifierAlt
            | ModifierMeta | ModifierSuper | ModifierAltGr;
        if ((modifiers & ~kAllModifiers) != 0)
            return Status(StatusCode::InvalidArgument, "unknown modifier bits");
        // Windows has no distinct Meta key. Fail before changing anything so a
        // mixed request never leaves the injector half updated.
        if ((modifiers & ModifierMeta) != 0) {
            return Status(StatusCode::NotSupported,
                          "Windows cannot synthesize a distinct Meta modifier");
        }

        std::lock_guard<std::mutex> lock(mutex_);

        const uint32_t toRelease = trackedModifiers_ & ~modifiers;
        const uint32_t toPress = modifiers & ~trackedModifiers_;
        if (toRelease == 0 && toPress == 0)
            return Status();

        struct Change {
            uint32_t keysym;
            bool pressed;
            std::vector<TrackedKey> units;
        };
        std::vector<Change> changes;

        // Release every tracked key that contributes to a removed bit; this
        // also handles keys pressed through key() before a state sync.
        for (const auto &entry : modifierKeys_) {
            if ((toRelease & entry.second) != 0)
                changes.push_back({entry.first, false, {}});
        }
        for (uint32_t bit = 1; bit <= ModifierAltGr; bit <<= 1) {
            if ((toPress & bit) == 0)
                continue;
            const uint32_t keysym = win::modifierKeysym(bit);
            if (keysym == 0) {
                return Status(StatusCode::NotSupported,
                              "modifier has no Windows virtual key");
            }
            changes.push_back({keysym, true, {}});
        }

        // Build every event before sending so a missing mapping cannot leave a
        // partially applied modifier state.
        std::vector<INPUT> inputs;
        for (Change &change : changes) {
            const Status built = buildKeyInputs(change.keysym, change.pressed,
                                                &inputs, &change.units);
            if (!built)
                return built;
        }

        const Status status = sendLocked(inputs.data(), static_cast<UINT>(inputs.size()));
        if (!status)
            return status;

        for (const Change &change : changes) {
            if (change.pressed)
                trackKeyPressLocked(change.keysym, change.units);
            else
                trackKeyReleaseLocked(change.keysym);
        }
        return Status();
    }

    Status setLockState(const LockState &state) override
    {
        std::lock_guard<std::mutex> lock(mutex_);

        const LockState current = currentLockStateLocked();

        struct Toggle {
            bool desired;
            bool current;
            uint32_t keysym;
        };
        const Toggle toggles[] = {
            {state.capsLock, current.capsLock, keysym::Caps_Lock},
            {state.numLock, current.numLock, keysym::Num_Lock},
            {state.scrollLock, current.scrollLock, keysym::Scroll_Lock},
        };

        std::vector<INPUT> inputs;
        std::vector<TrackedKey> units;
        bool changed = false;
        for (const Toggle &toggle : toggles) {
            if (toggle.desired == toggle.current)
                continue;
            changed = true;
            Status built = buildKeyInputs(toggle.keysym, true, &inputs, &units);
            if (!built)
                return built;
            built = buildKeyInputs(toggle.keysym, false, &inputs, &units);
            if (!built)
                return built;
        }

        if (!changed) {
            // Group is informational on Windows and is only recorded.
            lockStateSnapshot_.group = state.group;
            return Status();
        }

        const Status status = sendLocked(inputs.data(), static_cast<UINT>(inputs.size()));
        if (!status)
            return status;

        lockStateSnapshot_ = state;
        lockStateSnapshot_.group = state.group;
        lockStateApplied_ = true;
        lockStateAppliedAt_ = std::chrono::steady_clock::now();
        return Status();
    }

    PointerState pointerState() override
    {
        std::lock_guard<std::mutex> lock(mutex_);

        PointerState state;
        POINT point{};
        if (GetCursorPos(&point)) {
            state.x = point.x;
            state.y = point.y;
        }

        if (GetAsyncKeyState(VK_LBUTTON) & 0x8000)
            state.buttons |= 1u << 0;
        if (GetAsyncKeyState(VK_MBUTTON) & 0x8000)
            state.buttons |= 1u << 1;
        if (GetAsyncKeyState(VK_RBUTTON) & 0x8000)
            state.buttons |= 1u << 2;
        if (GetAsyncKeyState(VK_XBUTTON1) & 0x8000)
            state.buttons |= 1u << 7;
        if (GetAsyncKeyState(VK_XBUTTON2) & 0x8000)
            state.buttons |= 1u << 8;
        for (const int buttonNumber : pressedButtons_) {
            if (buttonNumber > 0 && buttonNumber <= 32)
                state.buttons |= 1u << (buttonNumber - 1);
        }
        state.grabbed = false;
        return state;
    }

private:
    struct TrackedKey {
        WORD vk = 0;
        WORD scan = 0;
        DWORD flags = 0;
    };

    static bool mouseButtonFlags(int buttonNumber, DWORD *downFlag, DWORD *upFlag,
                                 DWORD *mouseData)
    {
        switch (buttonNumber) {
        case 1:
            *downFlag = MOUSEEVENTF_LEFTDOWN;
            *upFlag = MOUSEEVENTF_LEFTUP;
            *mouseData = 0;
            return true;
        case 2:
            *downFlag = MOUSEEVENTF_MIDDLEDOWN;
            *upFlag = MOUSEEVENTF_MIDDLEUP;
            *mouseData = 0;
            return true;
        case 3:
            *downFlag = MOUSEEVENTF_RIGHTDOWN;
            *upFlag = MOUSEEVENTF_RIGHTUP;
            *mouseData = 0;
            return true;
        case 8:
        case 9:
            *downFlag = MOUSEEVENTF_XDOWN;
            *upFlag = MOUSEEVENTF_XUP;
            *mouseData = buttonNumber == 8 ? XBUTTON1 : XBUTTON2;
            return true;
        default:
            return false;
        }
    }

    Status send(const INPUT *inputs, UINT count)
    {
        if (count == 0)
            return Status();
        std::lock_guard<std::mutex> lock(mutex_);
        return sendLocked(inputs, count);
    }

    Status sendLocked(const INPUT *inputs, UINT count)
    {
        if (count == 0)
            return Status();

        const UINT sent = SendInput(count, const_cast<INPUT *>(inputs), sizeof(INPUT));
        if (sent == count)
            return Status();

        const DWORD error = GetLastError();
        StatusCode code = StatusCode::Internal;
        if (error == ERROR_ACCESS_DENIED)
            code = StatusCode::PermissionDenied;
        return Status(code, win::lastErrorMessage(error));
    }

    Status buildKeyInputs(uint32_t keysym, bool pressed, std::vector<INPUT> *inputs,
                          std::vector<TrackedKey> *units)
    {
        win::VkMapping mapping;
        if (win::keysymToVk(keysym, &mapping)) {
            INPUT input{};
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = mapping.vk;
            input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(mapping.vk, MAPVK_VK_TO_VSC));
            input.ki.dwFlags = mapping.extended ? KEYEVENTF_EXTENDEDKEY : 0;
            if (!pressed)
                input.ki.dwFlags |= KEYEVENTF_KEYUP;
            inputs->push_back(input);
            const DWORD downFlags = mapping.extended
                ? static_cast<DWORD>(KEYEVENTF_EXTENDEDKEY)
                : 0;
            units->push_back({mapping.vk, input.ki.wScan, downFlags});
            return Status();
        }

        // No native virtual key: inject the code point directly so non-ASCII
        // characters and characters from other layouts still arrive intact.
        const uint32_t codePoint = keysym::toCodePoint(keysym);
        if (codePoint == 0) {
            char message[96] = {};
            std::snprintf(message, sizeof(message),
                          "keysym 0x%x has no Windows virtual key", keysym);
            return Status(StatusCode::NotSupported, message);
        }

        auto appendUnit = [inputs, units, pressed](WORD unit) {
            INPUT input{};
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = 0;
            input.ki.wScan = unit;
            input.ki.dwFlags = KEYEVENTF_UNICODE;
            if (!pressed)
                input.ki.dwFlags |= KEYEVENTF_KEYUP;
            inputs->push_back(input);
            units->push_back({0, unit, KEYEVENTF_UNICODE});
        };

        if (codePoint <= 0xffff) {
            appendUnit(static_cast<WORD>(codePoint));
        } else {
            const uint32_t value = codePoint - 0x10000u;
            appendUnit(static_cast<WORD>(0xd800u + (value >> 10)));
            appendUnit(static_cast<WORD>(0xdc00u + (value & 0x3ffu)));
        }
        return Status();
    }

    void trackKeyPressLocked(uint32_t keysym, const std::vector<TrackedKey> &units)
    {
        pressedKeys_[keysym] = units;

        const uint32_t bit = win::modifierBitForKeysym(keysym);
        if (bit != 0) {
            modifierKeys_[keysym] = bit;
            recomputeModifiersLocked();
        }

        if (keysym == keysym::Caps_Lock || keysym == keysym::Num_Lock
            || keysym == keysym::Scroll_Lock) {
            // The keypress toggled the system lock state. Track the result
            // immediately; GetKeyState in this thread may still return the
            // pre-toggle value until its message queue catches up.
            ensureLockSnapshotLocked();
            if (keysym == keysym::Caps_Lock)
                lockStateSnapshot_.capsLock = !lockStateSnapshot_.capsLock;
            else if (keysym == keysym::Num_Lock)
                lockStateSnapshot_.numLock = !lockStateSnapshot_.numLock;
            else
                lockStateSnapshot_.scrollLock = !lockStateSnapshot_.scrollLock;
            lockStateApplied_ = true;
            lockStateAppliedAt_ = std::chrono::steady_clock::now();
        }
    }

    void trackKeyReleaseLocked(uint32_t keysym)
    {
        pressedKeys_.erase(keysym);
        if (modifierKeys_.erase(keysym) != 0)
            recomputeModifiersLocked();
    }

    void recomputeModifiersLocked()
    {
        uint32_t modifiers = 0;
        for (const auto &entry : modifierKeys_)
            modifiers |= entry.second;
        trackedModifiers_ = modifiers;
    }

    LockState currentLockStateLocked()
    {
        // SendInput updates the system lock state asynchronously. Shortly
        // after applying a toggle, GetKeyState in this thread can still report
        // the previous value, so trust the value we just applied for a short
        // grace period. Afterwards query the live state so local changes made
        // by the user (or another application) are picked up again.
        const auto now = std::chrono::steady_clock::now();
        if (lockStateApplied_
            && now - lockStateAppliedAt_ < std::chrono::milliseconds(500)) {
            return lockStateSnapshot_;
        }
        return queryLiveLockStateLocked();
    }

    void ensureLockSnapshotLocked()
    {
        if (!lockStateSnapshotValid_)
            queryLiveLockStateLocked();
    }

    LockState queryLiveLockStateLocked()
    {
        LockState current = lockStateSnapshot_;
        current.capsLock = (GetKeyState(VK_CAPITAL) & 1) != 0;
        current.numLock = (GetKeyState(VK_NUMLOCK) & 1) != 0;
        current.scrollLock = (GetKeyState(VK_SCROLL) & 1) != 0;
        lockStateSnapshot_ = current;
        lockStateSnapshotValid_ = true;
        lockStateApplied_ = false;
        return current;
    }

    static bool isLockKeysym(uint32_t keysym)
    {
        return keysym == keysym::Caps_Lock || keysym == keysym::Num_Lock
            || keysym == keysym::Scroll_Lock;
    }

    std::mutex mutex_;
    std::map<uint32_t, std::vector<TrackedKey>> pressedKeys_;
    std::set<int> pressedButtons_;
    std::map<uint32_t, uint32_t> modifierKeys_;
    uint32_t trackedModifiers_ = 0;

    LockState lockStateSnapshot_;
    bool lockStateSnapshotValid_ = false;
    bool lockStateApplied_ = false;
    std::chrono::steady_clock::time_point lockStateAppliedAt_{};
};

} // namespace

namespace win {

std::unique_ptr<IInputInjector> createInjector()
{
    return std::make_unique<WindowsInjector>();
}

} // namespace win
} // namespace deskmesh
