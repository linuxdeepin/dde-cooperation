// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "waylandscreenlayout.h"

#include "deskmesh/log.h"

#include <wayland-client.h>

#include <xdg-output-client-protocol.h>

#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <limits>

#include <poll.h>

namespace deskmesh {
namespace wayland {

namespace {

constexpr uint32_t kOutputVersion = 4;
constexpr uint32_t kXdgOutputVersion = 3;

int rotationForTransform(int32_t transform)
{
    switch (transform) {
    case WL_OUTPUT_TRANSFORM_90:
    case WL_OUTPUT_TRANSFORM_FLIPPED_90:
        return 90;
    case WL_OUTPUT_TRANSFORM_180:
    case WL_OUTPUT_TRANSFORM_FLIPPED_180:
        return 180;
    case WL_OUTPUT_TRANSFORM_270:
    case WL_OUTPUT_TRANSFORM_FLIPPED_270:
        return 270;
    default:
        return 0;
    }
}

} // namespace

WaylandScreenLayout::WaylandScreenLayout() = default;

WaylandScreenLayout::~WaylandScreenLayout()
{
    stopThread();
}

Status WaylandScreenLayout::start()
{
    if (m_running)
        return Status();
    if (m_thread.joinable())
        stopThread();

    m_initializing = true;
    m_display = wl_display_connect(nullptr);
    if (!m_display) {
        return Status(StatusCode::Disconnected,
                      std::string("cannot connect to the Wayland display: ")
                              + std::strerror(errno));
    }

    m_registry = wl_display_get_registry(m_display);
    if (!m_registry) {
        wl_display_disconnect(m_display);
        m_display = nullptr;
        return Status(StatusCode::Internal, "Wayland registry is unavailable");
    }
    static const wl_registry_listener registryListener = {
        WaylandScreenLayout::onGlobal,
        WaylandScreenLayout::onGlobalRemove,
    };
    wl_registry_add_listener(m_registry, &registryListener, this);

    for (int i = 0; i < 4; ++i) {
        if (wl_display_roundtrip(m_display) < 0)
            break;
    }

    m_eventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (m_eventFd < 0) {
        stopThread();
        return Status(StatusCode::Internal, "eventfd is unavailable");
    }

    m_initializing = false;
    m_stop = false;
    m_running = true;
    m_thread = std::thread([this] { run(); });
    return Status();
}

void WaylandScreenLayout::stop()
{
    stopThread();
}

void WaylandScreenLayout::stopThread()
{
    if (std::this_thread::get_id() == m_thread.get_id()) {
        m_stop = true;
        return;
    }

    if (m_thread.joinable()) {
        m_stop = true;
        if (m_eventFd >= 0) {
            const uint64_t one = 1;
            const ssize_t ignored = write(m_eventFd, &one, sizeof(one));
            (void)ignored;
        }
        m_thread.join();
    }

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        for (auto &entry : m_outputs) {
            OutputState *state = entry.second.get();
            if (state->xdg)
                zxdg_output_v1_destroy(state->xdg);
            if (state->output)
                wl_output_destroy(state->output);
        }
        m_outputs.clear();
    }

    if (m_xdgManager) {
        zxdg_output_manager_v1_destroy(m_xdgManager);
        m_xdgManager = nullptr;
    }
    if (m_registry) {
        wl_registry_destroy(m_registry);
        m_registry = nullptr;
    }
    if (m_display) {
        wl_display_disconnect(m_display);
        m_display = nullptr;
    }
    if (m_eventFd >= 0) {
        close(m_eventFd);
        m_eventFd = -1;
    }
    m_running = false;
}

void WaylandScreenLayout::run()
{
    while (!m_stop.load()) {
        pollfd fds[2] = {
            { wl_display_get_fd(m_display), POLLIN, 0 },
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
            if (wl_display_dispatch(m_display) < 0)
                break;
        }
        if (fds[1].revents & POLLIN)
            drainWakePipe();
    }
    m_running = false;
}

void WaylandScreenLayout::drainWakePipe()
{
    if (m_eventFd < 0)
        return;
    uint64_t value = 0;
    while (read(m_eventFd, &value, sizeof(value)) > 0)
        ;
}

std::vector<ScreenInfo> WaylandScreenLayout::screens() const
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    std::vector<ScreenInfo> result;
    result.reserve(m_outputs.size());

    bool first = true;
    for (const auto &entry : m_outputs) {
        const OutputState &state = *entry.second;
        const int rotation = rotationForTransform(state.transform);

        int width = 0;
        int height = 0;
        if (state.hasLogical && state.logicalWidth > 0 && state.logicalHeight > 0) {
            width = state.logicalWidth;
            height = state.logicalHeight;
        } else if (state.width > 0 && state.height > 0) {
            const int scale = state.scale > 0 ? state.scale : 1;
            width = state.width / scale;
            height = state.height / scale;
            if (rotation == 90 || rotation == 270)
                std::swap(width, height);
        }
        if (width <= 0 || height <= 0)
            continue;

        ScreenInfo info;
        info.name = state.name.empty()
                ? "output-" + std::to_string(state.globalName)
                : state.name;
        info.x = state.hasLogical ? state.logicalX : state.geometryX;
        info.y = state.hasLogical ? state.logicalY : state.geometryY;
        info.width = width;
        info.height = height;
        info.scale = state.scale > 0 ? state.scale : 1;
        info.rotation = rotation;
        info.primary = first;
        first = false;
        result.push_back(std::move(info));
    }
    return result;
}

ScreenInfo WaylandScreenLayout::screenAt(int x, int y) const
{
    const std::vector<ScreenInfo> all = screens();
    if (all.empty())
        return {};

    for (const ScreenInfo &screen : all) {
        if (x >= screen.x && x < screen.x + screen.width && y >= screen.y
            && y < screen.y + screen.height) {
            return screen;
        }
    }

    const ScreenInfo *closest = &all.front();
    int64_t bestDistance = std::numeric_limits<int64_t>::max();
    for (const ScreenInfo &screen : all) {
        const int64_t centerX = screen.x + screen.width / 2;
        const int64_t centerY = screen.y + screen.height / 2;
        const int64_t dx = x - centerX;
        const int64_t dy = y - centerY;
        const int64_t distance = dx * dx + dy * dy;
        if (distance < bestDistance) {
            bestDistance = distance;
            closest = &screen;
        }
    }
    return *closest;
}

Status WaylandScreenLayout::setCallback(std::function<void()> callback)
{
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_callback = std::move(callback);
    return Status();
}

void WaylandScreenLayout::notifyChanged()
{
    if (m_initializing)
        return;

    std::function<void()> callback;
    {
        std::lock_guard<std::mutex> lock(m_callbackMutex);
        callback = m_callback;
    }
    if (!callback)
        return;
    try {
        callback();
    } catch (...) {
        logMessage(LogLevel::Error, "screen layout callback threw an exception");
    }
}

void WaylandScreenLayout::applyGeometry(OutputState *)
{
    notifyChanged();
}

void WaylandScreenLayout::ensureXdgOutput(OutputState *state)
{
    if (!state || state->xdg || !m_xdgManager || !state->output)
        return;

    state->xdg = zxdg_output_manager_v1_get_xdg_output(m_xdgManager, state->output);
    static const zxdg_output_v1_listener listener = {
        WaylandScreenLayout::onXdgLogicalPosition,
        WaylandScreenLayout::onXdgLogicalSize,
        WaylandScreenLayout::onXdgDone,
        WaylandScreenLayout::onXdgName,
        WaylandScreenLayout::onXdgDescription,
    };
    zxdg_output_v1_add_listener(state->xdg, &listener, state);
}

void WaylandScreenLayout::addOutput(uint32_t name, uint32_t version)
{
    auto state = std::make_unique<OutputState>();
    state->self = this;
    state->globalName = name;
    state->output = static_cast<wl_output *>(
            wl_registry_bind(m_registry, name, &wl_output_interface,
                             std::min(version, kOutputVersion)));
    if (!state->output)
        return;

    static const wl_output_listener listener = {
        WaylandScreenLayout::onOutputGeometry,
        WaylandScreenLayout::onOutputMode,
        WaylandScreenLayout::onOutputDone,
        WaylandScreenLayout::onOutputScale,
        WaylandScreenLayout::onOutputName,
        WaylandScreenLayout::onOutputDescription,
    };
    wl_output_add_listener(state->output, &listener, state.get());
    ensureXdgOutput(state.get());

    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_outputs.emplace(name, std::move(state));
}

void WaylandScreenLayout::removeOutput(uint32_t name)
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    const auto it = m_outputs.find(name);
    if (it == m_outputs.end())
        return;

    OutputState *state = it->second.get();
    if (state->xdg)
        zxdg_output_v1_destroy(state->xdg);
    if (state->output)
        wl_output_destroy(state->output);
    m_outputs.erase(it);
}

void WaylandScreenLayout::onGlobal(void *data, wl_registry *registry, uint32_t name,
                                   const char *interface, uint32_t version)
{
    auto *self = static_cast<WaylandScreenLayout *>(data);
    if (!self || !interface)
        return;

    if (std::strcmp(interface, wl_output_interface.name) == 0) {
        self->addOutput(name, version);
        return;
    }

    if (std::strcmp(interface, zxdg_output_manager_v1_interface.name) == 0) {
        if (!self->m_xdgManager) {
            self->m_xdgManager = static_cast<zxdg_output_manager_v1 *>(
                    wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface,
                                     std::min(version, kXdgOutputVersion)));
            std::lock_guard<std::mutex> lock(self->m_stateMutex);
            for (auto &entry : self->m_outputs)
                self->ensureXdgOutput(entry.second.get());
        }
    }
}

void WaylandScreenLayout::onGlobalRemove(void *data, wl_registry *, uint32_t name)
{
    auto *self = static_cast<WaylandScreenLayout *>(data);
    if (!self)
        return;
    self->removeOutput(name);
    self->notifyChanged();
}

void WaylandScreenLayout::onOutputGeometry(void *data, wl_output *, int32_t x,
                                           int32_t y, int32_t, int32_t, int32_t,
                                           const char *, const char *, int32_t transform)
{
    auto *state = static_cast<OutputState *>(data);
    if (!state)
        return;
    state->geometryX = x;
    state->geometryY = y;
    state->transform = transform;
}

void WaylandScreenLayout::onOutputMode(void *data, wl_output *, uint32_t flags,
                                       int32_t width, int32_t height, int32_t)
{
    auto *state = static_cast<OutputState *>(data);
    if (!state)
        return;
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        state->width = width;
        state->height = height;
    }
}

void WaylandScreenLayout::onOutputDone(void *data, wl_output *)
{
    auto *state = static_cast<OutputState *>(data);
    if (!state)
        return;
    state->wlDone = true;
    if (state->self)
        state->self->applyGeometry(state);
}

void WaylandScreenLayout::onOutputScale(void *data, wl_output *, int32_t factor)
{
    auto *state = static_cast<OutputState *>(data);
    if (state && factor > 0)
        state->scale = factor;
}

void WaylandScreenLayout::onOutputName(void *data, wl_output *, const char *name)
{
    auto *state = static_cast<OutputState *>(data);
    if (state && name)
        state->name = name;
}

void WaylandScreenLayout::onOutputDescription(void *data, wl_output *,
                                              const char *description)
{
    auto *state = static_cast<OutputState *>(data);
    if (state && description)
        state->description = description;
}

void WaylandScreenLayout::onXdgLogicalPosition(void *data, zxdg_output_v1 *, int32_t x,
                                               int32_t y)
{
    auto *state = static_cast<OutputState *>(data);
    if (!state)
        return;
    state->logicalX = x;
    state->logicalY = y;
    state->hasLogical = true;
}

void WaylandScreenLayout::onXdgLogicalSize(void *data, zxdg_output_v1 *, int32_t width,
                                           int32_t height)
{
    auto *state = static_cast<OutputState *>(data);
    if (!state)
        return;
    state->logicalWidth = width;
    state->logicalHeight = height;
    state->hasLogical = true;
}

void WaylandScreenLayout::onXdgDone(void *data, zxdg_output_v1 *)
{
    auto *state = static_cast<OutputState *>(data);
    if (!state)
        return;
    state->xdgDone = true;
    if (state->self)
        state->self->applyGeometry(state);
}

void WaylandScreenLayout::onXdgName(void *data, zxdg_output_v1 *, const char *name)
{
    auto *state = static_cast<OutputState *>(data);
    if (state && name && *name)
        state->name = name;
}

void WaylandScreenLayout::onXdgDescription(void *data, zxdg_output_v1 *,
                                           const char *description)
{
    auto *state = static_cast<OutputState *>(data);
    if (state && description)
        state->description = description;
}

} // namespace wayland
} // namespace deskmesh
