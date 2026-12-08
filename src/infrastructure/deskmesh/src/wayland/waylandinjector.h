// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "deskmesh/input.h"

#include "waylandconnection.h"

#include <xkbcommon/xkbcommon.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>

struct zwp_virtual_keyboard_v1;
struct zwlr_virtual_pointer_v1;

namespace deskmesh {
namespace wayland {

class WaylandInjector final : public IInputInjector, public IInputState
{
public:
    WaylandInjector();
    ~WaylandInjector() override;

    WaylandInjector(const WaylandInjector &) = delete;
    WaylandInjector &operator=(const WaylandInjector &) = delete;

    Status init(std::string *error);

    // IInputInjector
    Status movePointer(int x, int y) override;
    Status button(int button, bool pressed) override;
    Status wheel(int deltaX, int deltaY) override;
    Status key(uint32_t keysym, bool pressed) override;
    Status flush() override;

    // IInputState
    Status releaseAll() override;
    Status setLockState(const LockState &state) override;
    Status setModifierState(uint32_t modifiers) override;
    PointerState pointerState() override;

private:
    enum class EventType {
        Move,
        Button,
        Wheel,
        Key,
        ReleaseAll,
        SetLockState,
        SetModifierState,
        Stop,
    };

    struct Event {
        EventType type { EventType::Move };
        int x { 0 };
        int y { 0 };
        int deltaX { 0 };
        int deltaY { 0 };
        int button { 0 };
        bool pressed { false };
        uint32_t keysym { 0 };
        uint32_t modifiers { 0 };
        LockState lockState;
    };

    void post(const Event &event);
    void run();
    void drainWakePipe();
    void handleEvent(const Event &event);
    void stopThread();

    void sendMove(int x, int y);
    void sendButton(int button, bool pressed);
    void sendWheel(int deltaX, int deltaY);
    void sendKey(uint32_t keysym, bool pressed);
    void sendKeycode(uint32_t xkbKeycode, bool pressed);
    void sendModifiers();
    void sendSpareKeysym(xkb_keysym_t keysym, bool pressed);
    bool injectSpareKeysym(xkb_keysym_t keysym);
    bool uploadKeymap(xkb_keymap *keymap);
    uint32_t findKeycode(uint32_t keysym) const;
    uint32_t semanticModifiers() const;
    LockState semanticLocks() const;

    WaylandConnection m_connection;
    zwp_virtual_keyboard_v1 *m_keyboard { nullptr };
    zwlr_virtual_pointer_v1 *m_pointer { nullptr };

    xkb_context *m_xkbContext { nullptr };
    xkb_keymap *m_xkbKeymap { nullptr };
    xkb_state *m_xkbState { nullptr };
    std::string m_keymapText;

    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Event> m_queue;
    int m_eventFd { -1 };
    std::atomic<bool> m_running { false };
    std::atomic<bool> m_stop { false };
    uint64_t m_posted { 0 };
    uint64_t m_flushed { 0 };
    uint64_t m_dequeued { 0 };

    std::unordered_map<uint32_t, uint32_t> m_keysymToKeycode;
    std::set<uint32_t> m_pressedKeysyms;
    std::set<int> m_pressedButtons;
    std::set<uint32_t> m_spareKeysyms;
    uint32_t m_spareKeycode { 255 };
    std::string m_spareKeyName;

    mutable std::mutex m_stateMutex;
    PointerState m_pointerState;
};

} // namespace wayland
} // namespace deskmesh
