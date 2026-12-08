// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "waylandcapture.h"

#include "deskmesh/log.h"

#include <wayland-client.h>

#include <treeland-cooperation-client-protocol.h>

#include <linux/input-event-codes.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>

#include <poll.h>

namespace deskmesh {
namespace wayland {

namespace {

constexpr int kReplyTimeoutMs = 1500;

int x11ButtonForEvdev(uint32_t button)
{
    switch (button) {
    case BTN_LEFT: return 1;
    case BTN_MIDDLE: return 2;
    case BTN_RIGHT: return 3;
    case BTN_SIDE: return 8;
    case BTN_EXTRA: return 9;
    default: return 0;
    }
}

std::string displayFailure(wl_display *display, const char *prefix)
{
    int error = display ? wl_display_get_error(display) : 0;
    if (error == 0)
        error = errno;
    std::string message(prefix);
    if (error != 0) {
        message += ": ";
        message += std::strerror(error);
    }
    return message;
}

} // namespace

WaylandCapture::WaylandCapture() = default;

WaylandCapture::~WaylandCapture()
{
    stopThread();
    if (m_xkbKeymap)
        xkb_keymap_unref(m_xkbKeymap);
    if (m_xkbContext)
        xkb_context_unref(m_xkbContext);
}

Status WaylandCapture::start()
{
    if (m_thread.joinable()) {
        if (m_running)
            return Status();
        stopThread();
    }

    destroyCapture();
    if (m_eventFd >= 0) {
        close(m_eventFd);
        m_eventFd = -1;
    }

    if (!m_xkbContext) {
        m_xkbContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        if (m_xkbContext) {
            const xkb_rule_names names = { "evdev", "pc105", "us", nullptr, nullptr };
            m_xkbKeymap = xkb_keymap_new_from_names(m_xkbContext, &names,
                                                    XKB_KEYMAP_COMPILE_NO_FLAGS);
        }
        if (!m_xkbKeymap) {
            logMessage(LogLevel::Warning,
                       "cannot create the fallback XKB keymap; keysyms must come "
                       "from the compositor");
        }
    }

    std::string reason;
    if (!m_connection.connectPrivileged(&reason))
        return Status(StatusCode::Disconnected, reason);

    if (!m_connection.cooperationManager()) {
        m_connection.disconnect();
        return Status(StatusCode::NotSupported,
                      "treeland_cooperation_manager_v1 is missing "
                      "(patched treeland required)");
    }

    m_capture = treeland_cooperation_manager_v1_create_capture(
            m_connection.cooperationManager(), m_connection.seatName().c_str());
    static const treeland_cooperation_capture_v1_listener listener = {
        WaylandCapture::onEdge,
        WaylandCapture::onMotion,
        WaylandCapture::onButton,
        WaylandCapture::onAxis,
        WaylandCapture::onKey,
        WaylandCapture::onModifiers,
        WaylandCapture::onGrabState,
    };
    treeland_cooperation_capture_v1_add_listener(m_capture, &listener, this);

    if (wl_display_roundtrip(m_connection.display()) < 0) {
        const std::string message =
                displayFailure(m_connection.display(), "cannot create the capture");
        destroyCapture();
        return Status(StatusCode::Disconnected, message);
    }

    applyEdges();
    if (wl_display_flush(m_connection.display()) < 0) {
        const std::string message =
                displayFailure(m_connection.display(), "cannot configure edges");
        destroyCapture();
        return Status(StatusCode::Disconnected, message);
    }

    m_eventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (m_eventFd < 0) {
        destroyCapture();
        return Status(StatusCode::Internal, "eventfd is unavailable");
    }

    m_stop = false;
    m_grabbed = false;
    m_running = true;
    m_thread = std::thread([this] { run(); });
    return Status();
}

void WaylandCapture::stop()
{
    stopThread();
}

void WaylandCapture::stopThread()
{
    if (std::this_thread::get_id() == m_thread.get_id()) {
        // Called from the capture callback: let the loop exit after it returns.
        m_stop = true;
        return;
    }

    if (m_thread.joinable()) {
        Command command;
        command.type = CommandType::Stop;
        post(command);
        m_thread.join();
    }

    destroyCapture();
    if (m_eventFd >= 0) {
        close(m_eventFd);
        m_eventFd = -1;
    }
    m_running = false;
    m_grabbed = false;

    std::shared_ptr<std::promise<Status>> grab;
    std::shared_ptr<std::promise<Status>> ungrab;
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        grab = std::move(m_pendingGrab);
        ungrab = std::move(m_pendingUngrab);
    }
    const Status disconnected(StatusCode::Disconnected, "capture stopped");
    if (grab) {
        try {
            grab->set_value(disconnected);
        } catch (...) {
        }
    }
    if (ungrab) {
        try {
            ungrab->set_value(disconnected);
        } catch (...) {
        }
    }
}

void WaylandCapture::destroyCapture()
{
    if (m_capture) {
        treeland_cooperation_capture_v1_destroy(m_capture);
        m_capture = nullptr;
        if (m_connection.display())
            wl_display_flush(m_connection.display());
    }
    m_connection.disconnect();
}

void WaylandCapture::setCallback(std::function<void(const InputEvent &)> callback)
{
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_callback = std::move(callback);
}

Status WaylandCapture::setScreenEdge(const ScreenEdgeConfig &config)
{
    if (config.thickness < 0)
        return Status(StatusCode::InvalidArgument, "edge thickness must be >= 0");
    if (config.cornerSize < 0)
        return Status(StatusCode::InvalidArgument, "corner size must be >= 0");

    {
        std::lock_guard<std::mutex> lock(m_configMutex);
        m_edgeConfig = config;
    }

    if (m_running) {
        Command command;
        command.type = CommandType::SetEdges;
        post(command);
    }
    return Status();
}

void WaylandCapture::requestEdges()
{
    applyEdges();
}

void WaylandCapture::applyEdges()
{
    if (!m_capture)
        return;

    ScreenEdgeConfig config;
    {
        std::lock_guard<std::mutex> lock(m_configMutex);
        config = m_edgeConfig;
    }

    uint32_t edges = 0;
    if (config.left)
        edges |= 1u;
    if (config.right)
        edges |= 2u;
    if (config.top)
        edges |= 4u;
    if (config.bottom)
        edges |= 8u;

    const int thickness = config.thickness > 0 ? config.thickness : (edges ? 1 : 0);
    treeland_cooperation_capture_v1_set_edges(m_capture, edges, thickness,
                                              config.cornerSize);
}

Status WaylandCapture::grab(const GrabOptions &options)
{
    const Status started = start();
    if (!started)
        return started;
    if (m_grabbed.load())
        return Status();

    auto promise = std::make_shared<std::promise<Status>>();
    auto future = promise->get_future();
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        if (m_pendingGrab)
            return Status(StatusCode::Conflict, "a grab is already pending");
        m_pendingGrab = promise;
    }

    Command command;
    command.type = CommandType::Grab;
    command.options = options;
    post(command);

    if (future.wait_for(std::chrono::milliseconds(kReplyTimeoutMs))
        != std::future_status::ready) {
        {
            std::lock_guard<std::mutex> lock(m_pendingMutex);
            if (m_pendingGrab == promise)
                m_pendingGrab.reset();
        }
        // The compositor may still complete the grab; make sure it is released.
        Command ungrabCommand;
        ungrabCommand.type = CommandType::Ungrab;
        post(ungrabCommand);
        return Status(StatusCode::Internal, "grab timed out");
    }
    return future.get();
}

Status WaylandCapture::ungrab(int returnX, int returnY)
{
    if (!m_thread.joinable())
        return Status();
    if (!m_grabbed.load())
        return Status();

    auto promise = std::make_shared<std::promise<Status>>();
    auto future = promise->get_future();
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        if (m_pendingUngrab)
            return Status(StatusCode::Conflict, "an ungrab is already pending");
        m_pendingUngrab = promise;
    }

    Command command;
    command.type = CommandType::Ungrab;
    command.x = returnX;
    command.y = returnY;
    post(command);

    if (future.wait_for(std::chrono::milliseconds(kReplyTimeoutMs))
        != std::future_status::ready) {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        if (m_pendingUngrab == promise)
            m_pendingUngrab.reset();
        return Status(StatusCode::Internal, "ungrab timed out");
    }
    return future.get();
}

bool WaylandCapture::isGrabbed() const
{
    return m_grabbed.load();
}

Status WaylandCapture::warpPointer(int x, int y)
{
    if (!m_running)
        return Status(StatusCode::Disconnected, "capture is not running");

    Command command;
    command.type = CommandType::Warp;
    command.x = x;
    command.y = y;
    post(command);
    return Status();
}

LockState WaylandCapture::lockState() const
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    return m_locks;
}

PointerState WaylandCapture::pointerState() const
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    return m_pointerState;
}

void WaylandCapture::setGrabCallback(
        std::function<void(GrabState, const Status &)> callback)
{
    std::lock_guard<std::mutex> lock(m_grabCallbackMutex);
    m_grabCallback = std::move(callback);
}

void WaylandCapture::post(const Command &command)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.push_back(command);
    }
    if (m_eventFd >= 0) {
        const uint64_t one = 1;
        const ssize_t ignored = write(m_eventFd, &one, sizeof(one));
        (void)ignored;
    }
}

void WaylandCapture::drainWakePipe()
{
    if (m_eventFd < 0)
        return;
    uint64_t value = 0;
    while (read(m_eventFd, &value, sizeof(value)) > 0)
        ;
}

void WaylandCapture::handleCommand(const Command &command)
{
    switch (command.type) {
    case CommandType::SetEdges:
        if (!m_grabbed.load())
            applyEdges();
        break;
    case CommandType::Grab:
        if (!m_capture)
            break;
        if (m_grabbed.load()) {
            std::shared_ptr<std::promise<Status>> pending;
            {
                std::lock_guard<std::mutex> lock(m_pendingMutex);
                pending = std::move(m_pendingGrab);
            }
            if (pending) {
                try {
                    pending->set_value(Status());
                } catch (...) {
                }
            }
            break;
        }
        treeland_cooperation_capture_v1_grab(
                m_capture, command.options.hideCursor ? 1 : 0,
                command.options.preserveFocus ? 1 : 0, command.options.centerX,
                command.options.centerY);
        break;
    case CommandType::Ungrab:
        if (m_capture)
            treeland_cooperation_capture_v1_ungrab(m_capture, command.x, command.y);
        break;
    case CommandType::Warp:
        if (m_capture)
            treeland_cooperation_capture_v1_warp_pointer(m_capture, command.x, command.y);
        break;
    case CommandType::Stop:
        m_stop = true;
        break;
    }
}

void WaylandCapture::run()
{
    while (!m_stop.load()) {
        pollfd fds[2] = {
            { m_connection.fd(), POLLIN, 0 },
            { m_eventFd, POLLIN, 0 },
        };
        const int result = poll(fds, 2, 100);
        if (result < 0) {
            if (errno == EINTR)
                continue;
            break;
        }

        if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))
            break;
        if (fds[0].revents & POLLIN) {
            if (wl_display_dispatch(m_connection.display()) < 0)
                break;
        }

        if (fds[1].revents & POLLIN) {
            drainWakePipe();
            std::deque<Command> commands;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                commands.swap(m_queue);
            }
            for (const Command &command : commands)
                handleCommand(command);
            if (m_connection.display())
                wl_display_flush(m_connection.display());
        }
    }

    std::shared_ptr<std::promise<Status>> grab;
    std::shared_ptr<std::promise<Status>> ungrab;
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        grab = std::move(m_pendingGrab);
        ungrab = std::move(m_pendingUngrab);
    }
    const Status disconnected(StatusCode::Disconnected, "capture connection closed");
    if (grab) {
        try {
            grab->set_value(disconnected);
        } catch (...) {
        }
    }
    if (ungrab) {
        try {
            ungrab->set_value(disconnected);
        } catch (...) {
        }
    }

    if (m_grabbed.exchange(false))
        emitGrab(GrabState::Lost, disconnected);

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_pointerState.grabbed = false;
    }
    m_running = false;
}

void WaylandCapture::handleEdge(uint32_t edge, int32_t x, int32_t y, uint32_t timeMsec)
{
    if (edge == TREELAND_COOPERATION_CAPTURE_V1_EDGE_NONE)
        return;

    InputEvent input;
    input.type = InputEvent::Type::ScreenEdge;
    input.x = x;
    input.y = y;
    input.timestampUs = static_cast<uint64_t>(timeMsec) * 1000ULL;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        input.modifiers = m_modifiers;
        input.lockState = m_locks;
        m_pointerState.x = x;
        m_pointerState.y = y;
    }
    emit(input);
}

void WaylandCapture::handleMotion(uint32_t timeMsec, int32_t x, int32_t y, int32_t dx,
                                  int32_t dy)
{
    if (dx == 0 && dy == 0)
        return;

    InputEvent input;
    input.type = InputEvent::Type::PointerMotion;
    input.x = x;
    input.y = y;
    input.deltaX = dx;
    input.deltaY = dy;
    input.timestampUs = static_cast<uint64_t>(timeMsec) * 1000ULL;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        input.modifiers = m_modifiers;
        input.lockState = m_locks;
        m_pointerState.x = x;
        m_pointerState.y = y;
        m_pointerState.grabbed = true;
    }
    emit(input);
}

void WaylandCapture::handleButton(uint32_t timeMsec, uint32_t button, uint32_t state)
{
    const int x11Button = x11ButtonForEvdev(button);
    if (x11Button == 0)
        return;

    const bool pressed = state != 0;
    InputEvent input;
    input.type = pressed ? InputEvent::Type::ButtonPress
                         : InputEvent::Type::ButtonRelease;
    input.button = x11Button;
    input.timestampUs = static_cast<uint64_t>(timeMsec) * 1000ULL;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        input.modifiers = m_modifiers;
        input.lockState = m_locks;
        input.x = m_pointerState.x;
        input.y = m_pointerState.y;
        if (x11Button <= 32) {
            const uint32_t bit = 1u << (x11Button - 1);
            if (pressed)
                m_pointerState.buttons |= bit;
            else
                m_pointerState.buttons &= ~bit;
        }
    }
    emit(input);
}

void WaylandCapture::handleAxis(uint32_t timeMsec, uint32_t axis, int32_t value)
{
    int32_t deltaX = 0;
    int32_t deltaY = 0;
    if (axis == 0) {
        m_axisRemainderY += value;
        const int32_t detents = m_axisRemainderY / 120;
        m_axisRemainderY -= detents * 120;
        deltaY = -detents; // Wayland positive is down; X11 positive is up.
    } else {
        m_axisRemainderX += value;
        const int32_t detents = m_axisRemainderX / 120;
        m_axisRemainderX -= detents * 120;
        deltaX = detents;
    }
    if (deltaX == 0 && deltaY == 0)
        return;

    InputEvent input;
    input.type = InputEvent::Type::Wheel;
    input.deltaX = deltaX;
    input.deltaY = deltaY;
    input.timestampUs = static_cast<uint64_t>(timeMsec) * 1000ULL;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        input.modifiers = m_modifiers;
        input.lockState = m_locks;
        input.x = m_pointerState.x;
        input.y = m_pointerState.y;
    }
    emit(input);
}

uint32_t WaylandCapture::keysymForEvdev(uint32_t evdevKeycode) const
{
    if (!m_xkbKeymap)
        return 0;

    const xkb_keycode_t keycode = evdevKeycode + 8;
    uint32_t group = 0;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        group = m_locks.group;
    }
    const xkb_layout_index_t layouts =
            xkb_keymap_num_layouts_for_key(m_xkbKeymap, keycode);
    if (layouts > 0 && group >= layouts)
        group = 0;

    const xkb_keysym_t *syms = nullptr;
    const int count = xkb_keymap_key_get_syms_by_level(
            m_xkbKeymap, keycode, static_cast<xkb_layout_index_t>(group), 0, &syms);
    if (count <= 0 || !syms)
        return 0;
    return static_cast<uint32_t>(syms[0]);
}

void WaylandCapture::handleKey(uint32_t timeMsec, uint32_t keycode, uint32_t state,
                               uint32_t keysym)
{
    const bool pressed = state != 0;
    const bool repeat = pressed && m_pressedKeycodes.count(keycode) != 0;
    if (pressed)
        m_pressedKeycodes.insert(keycode);
    else
        m_pressedKeycodes.erase(keycode);

    if (keysym == 0)
        keysym = keysymForEvdev(keycode);
    if (keysym == 0)
        return;

    InputEvent input;
    input.type = pressed ? InputEvent::Type::KeyPress : InputEvent::Type::KeyRelease;
    input.keysym = keysym;
    input.isRepeat = repeat;
    input.timestampUs = static_cast<uint64_t>(timeMsec) * 1000ULL;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        input.modifiers = m_modifiers;
        input.lockState = m_locks;
        input.x = m_pointerState.x;
        input.y = m_pointerState.y;
    }
    emit(input);
}

void WaylandCapture::handleModifiers(uint32_t modifiers, uint32_t locked, uint32_t group)
{
    LockState locks;
    locks.capsLock = (locked & 1u) != 0;
    locks.numLock = (locked & 2u) != 0;
    locks.scrollLock = (locked & 4u) != 0;
    locks.group = group;

    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_modifiers = modifiers;
    m_locks = locks;
}

void WaylandCapture::handleGrabState(uint32_t state)
{
    if (state == TREELAND_COOPERATION_CAPTURE_V1_GRAB_STATE_GRABBED) {
        m_grabbed = true;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_pointerState.grabbed = true;
        }

        std::shared_ptr<std::promise<Status>> pending;
        {
            std::lock_guard<std::mutex> lock(m_pendingMutex);
            pending = std::move(m_pendingGrab);
        }
        if (pending) {
            try {
                pending->set_value(Status());
            } catch (...) {
            }
        }
        emitGrab(GrabState::Grabbed, Status());
        return;
    }

    if (state != TREELAND_COOPERATION_CAPTURE_V1_GRAB_STATE_UNGRABBED
        && state != TREELAND_COOPERATION_CAPTURE_V1_GRAB_STATE_LOST) {
        return;
    }

    const bool wasGrabbed = m_grabbed.exchange(false);
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_pointerState.grabbed = false;
    }

    std::shared_ptr<std::promise<Status>> grab;
    std::shared_ptr<std::promise<Status>> ungrab;
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        grab = std::move(m_pendingGrab);
        ungrab = std::move(m_pendingUngrab);
    }
    if (grab) {
        try {
            grab->set_value(Status(StatusCode::Conflict, "grab was cancelled"));
        } catch (...) {
        }
    }
    if (ungrab) {
        try {
            ungrab->set_value(Status());
        } catch (...) {
        }
    }

    // set_edges is a protocol error while grabbed; apply the latest
    // configuration now that the compositor accepts it again.
    applyEdges();

    if (wasGrabbed || state == TREELAND_COOPERATION_CAPTURE_V1_GRAB_STATE_LOST) {
        emitGrab(state == TREELAND_COOPERATION_CAPTURE_V1_GRAB_STATE_LOST
                         ? GrabState::Lost
                         : GrabState::Ungrabbed,
                 Status());
    }
}

void WaylandCapture::emit(const InputEvent &event)
{
    std::function<void(const InputEvent &)> callback;
    {
        std::lock_guard<std::mutex> lock(m_callbackMutex);
        callback = m_callback;
    }
    if (!callback)
        return;

    try {
        callback(event);
    } catch (...) {
        logMessage(LogLevel::Error, "input capture callback threw an exception");
    }
}

void WaylandCapture::emitGrab(GrabState state, const Status &status)
{
    std::function<void(GrabState, const Status &)> callback;
    {
        std::lock_guard<std::mutex> lock(m_grabCallbackMutex);
        callback = m_grabCallback;
    }
    if (!callback)
        return;

    try {
        callback(state, status);
    } catch (...) {
        logMessage(LogLevel::Error, "grab callback threw an exception");
    }
}

void WaylandCapture::onEdge(void *data, treeland_cooperation_capture_v1 *, uint32_t edge,
                            int32_t x, int32_t y, uint32_t time)
{
    static_cast<WaylandCapture *>(data)->handleEdge(edge, x, y, time);
}

void WaylandCapture::onMotion(void *data, treeland_cooperation_capture_v1 *, uint32_t time,
                              int32_t x, int32_t y, int32_t dx, int32_t dy)
{
    static_cast<WaylandCapture *>(data)->handleMotion(time, x, y, dx, dy);
}

void WaylandCapture::onButton(void *data, treeland_cooperation_capture_v1 *, uint32_t time,
                              uint32_t button, uint32_t state)
{
    static_cast<WaylandCapture *>(data)->handleButton(time, button, state);
}

void WaylandCapture::onAxis(void *data, treeland_cooperation_capture_v1 *, uint32_t time,
                            uint32_t axis, int32_t value, int32_t)
{
    static_cast<WaylandCapture *>(data)->handleAxis(time, axis, value);
}

void WaylandCapture::onKey(void *data, treeland_cooperation_capture_v1 *, uint32_t time,
                           uint32_t keycode, uint32_t state, uint32_t keysym)
{
    static_cast<WaylandCapture *>(data)->handleKey(time, keycode, state, keysym);
}

void WaylandCapture::onModifiers(void *data, treeland_cooperation_capture_v1 *,
                                 uint32_t modifiers, uint32_t locked, uint32_t group)
{
    static_cast<WaylandCapture *>(data)->handleModifiers(modifiers, locked, group);
}

void WaylandCapture::onGrabState(void *data, treeland_cooperation_capture_v1 *,
                                 uint32_t state)
{
    static_cast<WaylandCapture *>(data)->handleGrabState(state);
}

} // namespace wayland
} // namespace deskmesh
