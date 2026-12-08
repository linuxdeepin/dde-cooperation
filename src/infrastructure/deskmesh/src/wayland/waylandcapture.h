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
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

struct treeland_cooperation_capture_v1;

namespace deskmesh {
namespace wayland {

// Native treeland input capture and grab.
//
// The compositor side lives in treeland's treeland_cooperation_manager_v1.
// The privileged connection is created through wp_security_context_v1 with
// app_id "dde-cooperation"; the compositor refuses to create a capture for
// any other client.
class WaylandCapture final : public IInputCapture, public IInputGrabber
{
public:
    WaylandCapture();
    ~WaylandCapture() override;

    WaylandCapture(const WaylandCapture &) = delete;
    WaylandCapture &operator=(const WaylandCapture &) = delete;

    // IInputCapture
    Status start() override;
    void stop() override;
    void setCallback(std::function<void(const InputEvent &)> callback) override;
    Status setScreenEdge(const ScreenEdgeConfig &config) override;

    // IInputGrabber
    Status grab(const GrabOptions &options = GrabOptions()) override;
    Status ungrab(int returnX, int returnY) override;
    bool isGrabbed() const override;
    Status warpPointer(int x, int y) override;
    LockState lockState() const override;
    PointerState pointerState() const override;
    void setGrabCallback(
        std::function<void(GrabState, const Status &)> callback) override;

private:
    enum class CommandType {
        SetEdges,
        Grab,
        Ungrab,
        Warp,
        Stop,
    };

    struct Command {
        CommandType type { CommandType::SetEdges };
        GrabOptions options;
        int x { 0 };
        int y { 0 };
    };

    void post(const Command &command);
    void run();
    void drainWakePipe();
    void handleCommand(const Command &command);
    void stopThread();
    void destroyCapture();

    void requestEdges();
    void applyEdges();
    void handleEdge(uint32_t edge, int32_t x, int32_t y, uint32_t timeMsec);
    void handleMotion(uint32_t timeMsec, int32_t x, int32_t y, int32_t dx, int32_t dy);
    void handleButton(uint32_t timeMsec, uint32_t button, uint32_t state);
    void handleAxis(uint32_t timeMsec, uint32_t axis, int32_t value);
    void handleKey(uint32_t timeMsec, uint32_t keycode, uint32_t state, uint32_t keysym);
    void handleModifiers(uint32_t modifiers, uint32_t locked, uint32_t group);
    void handleGrabState(uint32_t state);

    void emit(const InputEvent &event);
    void emitGrab(GrabState state, const Status &status);

    uint32_t keysymForEvdev(uint32_t evdevKeycode) const;

    static void onEdge(void *data, treeland_cooperation_capture_v1 *capture,
                       uint32_t edge, int32_t x, int32_t y, uint32_t time);
    static void onMotion(void *data, treeland_cooperation_capture_v1 *capture,
                         uint32_t time, int32_t x, int32_t y, int32_t dx, int32_t dy);
    static void onButton(void *data, treeland_cooperation_capture_v1 *capture,
                         uint32_t time, uint32_t button, uint32_t state);
    static void onAxis(void *data, treeland_cooperation_capture_v1 *capture,
                       uint32_t time, uint32_t axis, int32_t value, int32_t discrete);
    static void onKey(void *data, treeland_cooperation_capture_v1 *capture,
                      uint32_t time, uint32_t keycode, uint32_t state, uint32_t keysym);
    static void onModifiers(void *data, treeland_cooperation_capture_v1 *capture,
                            uint32_t modifiers, uint32_t locked, uint32_t group);
    static void onGrabState(void *data, treeland_cooperation_capture_v1 *capture,
                            uint32_t state);

    WaylandConnection m_connection;
    treeland_cooperation_capture_v1 *m_capture { nullptr };

    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Command> m_queue;
    int m_eventFd { -1 };
    std::atomic<bool> m_running { false };
    std::atomic<bool> m_stop { false };
    std::atomic<bool> m_grabbed { false };

    std::mutex m_callbackMutex;
    std::function<void(const InputEvent &)> m_callback;
    std::mutex m_grabCallbackMutex;
    std::function<void(GrabState, const Status &)> m_grabCallback;

    mutable std::mutex m_configMutex;
    ScreenEdgeConfig m_edgeConfig;

    mutable std::mutex m_stateMutex;
    LockState m_locks;
    PointerState m_pointerState;
    uint32_t m_modifiers { 0 };

    std::mutex m_pendingMutex;
    std::shared_ptr<std::promise<Status>> m_pendingGrab;
    std::shared_ptr<std::promise<Status>> m_pendingUngrab;

    xkb_context *m_xkbContext { nullptr };
    xkb_keymap *m_xkbKeymap { nullptr };

    std::set<uint32_t> m_pressedKeycodes;
    int32_t m_axisRemainderX { 0 };
    int32_t m_axisRemainderY { 0 };
};

} // namespace wayland
} // namespace deskmesh
