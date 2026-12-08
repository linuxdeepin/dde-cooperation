// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "waylandconnection.h"

#include <wayland-client.h>

#include <ext-data-control-client-protocol.h>
#include <security-context-client-protocol.h>
#include <treeland-cooperation-client-protocol.h>
#include <virtual-keyboard-client-protocol.h>
#include <virtual-pointer-client-protocol.h>
#include <xdg-output-client-protocol.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace deskmesh {
namespace wayland {

namespace {

constexpr uint32_t kSeatVersion = 9;
constexpr uint32_t kOutputVersion = 4;

struct SecurityContextRegistryState {
    wp_security_context_manager_v1 *manager = nullptr;
};

void onSecurityContextGlobal(void *data, wl_registry *registry, uint32_t name,
                             const char *interface, uint32_t version)
{
    auto *state = static_cast<SecurityContextRegistryState *>(data);
    if (std::strcmp(interface, wp_security_context_manager_v1_interface.name) == 0) {
        state->manager = static_cast<wp_security_context_manager_v1 *>(
                wl_registry_bind(registry, name, &wp_security_context_manager_v1_interface,
                                 std::min(version, 1u)));
    }
}

void onSecurityContextGlobalRemove(void *, wl_registry *, uint32_t)
{
}

const wl_registry_listener kSecurityContextRegistryListener = {
    onSecurityContextGlobal,
    onSecurityContextGlobalRemove,
};

std::string displayError(const char *prefix)
{
    std::string result(prefix);
    result += ": ";
    result += std::strerror(errno);
    return result;
}

} // namespace

WaylandConnection::WaylandConnection() = default;

WaylandConnection::~WaylandConnection()
{
    disconnect();
}

void WaylandConnection::reset()
{
    if (m_closeFd >= 0) {
        close(m_closeFd);
        m_closeFd = -1;
    }
    if (m_display) {
        wl_display_disconnect(m_display);
        m_display = nullptr;
    }
    m_registry = nullptr;
    m_seat = nullptr;
    m_seatName.clear();
    m_seatCapabilities = 0;
    m_output = nullptr;
    m_outputWidth = 0;
    m_outputHeight = 0;
    m_outputScale = 1;
    m_outputX = 0;
    m_outputY = 0;
    m_outputModeReady = false;
    m_outputDone = false;
    m_virtualKeyboard = nullptr;
    m_virtualPointer = nullptr;
    m_dataControl = nullptr;
    m_xdgOutput = nullptr;
    m_cooperation = nullptr;
}

void WaylandConnection::disconnect()
{
    reset();
}

bool WaylandConnection::connect(std::string *error)
{
    reset();

    m_display = wl_display_connect(nullptr);
    if (!m_display) {
        if (error)
            *error = displayError("cannot connect to the Wayland display");
        return false;
    }

    m_registry = wl_display_get_registry(m_display);
    if (!m_registry) {
        if (error)
            *error = "Wayland registry is unavailable";
        disconnect();
        return false;
    }
    static const wl_registry_listener listener = {
        WaylandConnection::onGlobal,
        WaylandConnection::onGlobalRemove,
    };
    wl_registry_add_listener(m_registry, &listener, this);

    for (int i = 0; i < 4; ++i) {
        if (wl_display_roundtrip(m_display) < 0)
            break;
    }

    if (!m_seat) {
        if (error)
            *error = "wl_seat is missing";
        disconnect();
        return false;
    }
    if (m_seatName.empty())
        m_seatName = "seat0";
    return true;
}

bool WaylandConnection::connectPrivileged(std::string *error)
{
    reset();

    wl_display *managerDisplay = wl_display_connect(nullptr);
    if (!managerDisplay) {
        if (error)
            *error = displayError("cannot connect to the Wayland display");
        return false;
    }

    wl_registry *managerRegistry = wl_display_get_registry(managerDisplay);
    SecurityContextRegistryState state;
    wl_registry_add_listener(managerRegistry, &kSecurityContextRegistryListener, &state);
    if (wl_display_roundtrip(managerDisplay) < 0 || !state.manager) {
        if (error)
            *error = "wp_security_context_manager_v1 is missing";
        wl_display_disconnect(managerDisplay);
        return false;
    }

    // Create an abstract listening socket, pass it to the compositor and
    // connect a new client through it. The close pipe write end stays open so
    // the compositor keeps the security context alive for our lifetime.
    int listenFd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listenFd < 0) {
        if (error)
            *error = displayError("cannot create the security-context socket");
        wl_display_disconnect(managerDisplay);
        return false;
    }

    sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    static unsigned int counter = 0;
    char socketName[64];
    std::snprintf(socketName, sizeof(socketName), "dde-cooperation-%ld-%u",
                  static_cast<long>(getpid()), counter++);
    addr.sun_path[0] = '\0';
    std::memcpy(addr.sun_path + 1, socketName, std::strlen(socketName));
    const socklen_t addrLen = static_cast<socklen_t>(
            offsetof(sockaddr_un, sun_path) + 1 + std::strlen(socketName));

    if (bind(listenFd, reinterpret_cast<sockaddr *>(&addr), addrLen) < 0
        || listen(listenFd, 1) < 0) {
        if (error)
            *error = displayError("cannot bind the security-context socket");
        close(listenFd);
        wl_display_disconnect(managerDisplay);
        return false;
    }

    int closePipe[2] = { -1, -1 };
    if (pipe2(closePipe, O_CLOEXEC) < 0) {
        if (error)
            *error = displayError("cannot create the security-context close pipe");
        close(listenFd);
        wl_display_disconnect(managerDisplay);
        return false;
    }

    auto *context = wp_security_context_manager_v1_create_listener(
            state.manager, listenFd, closePipe[0]);
    wp_security_context_v1_set_app_id(context, "dde-cooperation");
    wp_security_context_v1_commit(context);

    // Wait until the compositor has registered the listener before connecting.
    if (wl_display_roundtrip(managerDisplay) < 0) {
        if (error)
            *error = "security context commit failed";
        close(closePipe[1]);
        close(closePipe[0]);
        close(listenFd);
        wl_display_disconnect(managerDisplay);
        return false;
    }

    int clientFd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (clientFd < 0 || ::connect(clientFd, reinterpret_cast<sockaddr *>(&addr), addrLen) < 0) {
        if (error)
            *error = displayError("cannot connect through the security context");
        if (clientFd >= 0)
            close(clientFd);
        close(closePipe[1]);
        close(closePipe[0]);
        close(listenFd);
        wl_display_disconnect(managerDisplay);
        return false;
    }

    m_display = wl_display_connect_to_fd(clientFd);
    if (!m_display) {
        if (error)
            *error = "cannot create the privileged Wayland display";
        close(clientFd);
        close(closePipe[1]);
        close(closePipe[0]);
        close(listenFd);
        wl_display_disconnect(managerDisplay);
        return false;
    }
    m_closeFd = closePipe[1];

    // The compositor owns its dup of the listening fd; the manager connection
    // is no longer needed and the security context survives it.
    close(closePipe[0]);
    close(listenFd);
    wl_display_disconnect(managerDisplay);

    m_registry = wl_display_get_registry(m_display);
    if (!m_registry) {
        if (error)
            *error = "Wayland registry is unavailable";
        disconnect();
        return false;
    }
    static const wl_registry_listener listener = {
        WaylandConnection::onGlobal,
        WaylandConnection::onGlobalRemove,
    };
    wl_registry_add_listener(m_registry, &listener, this);

    for (int i = 0; i < 4; ++i) {
        if (wl_display_roundtrip(m_display) < 0)
            break;
    }

    if (!m_seat) {
        if (error)
            *error = "wl_seat is missing";
        disconnect();
        return false;
    }
    if (!m_cooperation) {
        if (error)
            *error = "treeland_cooperation_manager_v1 is missing "
                     "(patched treeland required)";
        disconnect();
        return false;
    }
    if (m_seatName.empty())
        m_seatName = "seat0";
    return true;
}

bool WaylandConnection::roundtrip()
{
    return m_display && wl_display_roundtrip(m_display) >= 0;
}

int WaylandConnection::fd() const
{
    return m_display ? wl_display_get_fd(m_display) : -1;
}

void WaylandConnection::onGlobal(void *data, wl_registry *registry, uint32_t name,
                                 const char *interface, uint32_t version)
{
    auto *self = static_cast<WaylandConnection *>(data);
    if (!self || !interface)
        return;

    if (std::strcmp(interface, wl_seat_interface.name) == 0) {
        if (!self->m_seat) {
            self->m_seat = static_cast<wl_seat *>(
                    wl_registry_bind(registry, name, &wl_seat_interface,
                                     std::min(version, kSeatVersion)));
            static const wl_seat_listener listener = {
                WaylandConnection::onSeatCapabilities,
                WaylandConnection::onSeatName,
            };
            wl_seat_add_listener(self->m_seat, &listener, self);
        }
        return;
    }

    if (std::strcmp(interface, wl_output_interface.name) == 0) {
        if (!self->m_output) {
            self->m_output = static_cast<wl_output *>(
                    wl_registry_bind(registry, name, &wl_output_interface,
                                     std::min(version, kOutputVersion)));
            static const wl_output_listener listener = {
                WaylandConnection::onOutputGeometry,
                WaylandConnection::onOutputMode,
                WaylandConnection::onOutputDone,
                WaylandConnection::onOutputScale,
                WaylandConnection::onOutputName,
                WaylandConnection::onOutputDescription,
            };
            wl_output_add_listener(self->m_output, &listener, self);
        }
        return;
    }

    if (std::strcmp(interface, zwp_virtual_keyboard_manager_v1_interface.name) == 0) {
        if (!self->m_virtualKeyboard) {
            self->m_virtualKeyboard = static_cast<zwp_virtual_keyboard_manager_v1 *>(
                    wl_registry_bind(registry, name,
                                     &zwp_virtual_keyboard_manager_v1_interface, 1));
        }
        return;
    }

    if (std::strcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
        if (!self->m_virtualPointer) {
            self->m_virtualPointer = static_cast<zwlr_virtual_pointer_manager_v1 *>(
                    wl_registry_bind(registry, name,
                                     &zwlr_virtual_pointer_manager_v1_interface,
                                     std::min(version, 2u)));
        }
        return;
    }

    if (std::strcmp(interface, ext_data_control_manager_v1_interface.name) == 0) {
        if (!self->m_dataControl) {
            self->m_dataControl = static_cast<ext_data_control_manager_v1 *>(
                    wl_registry_bind(registry, name,
                                     &ext_data_control_manager_v1_interface, 1));
        }
        return;
    }

    if (std::strcmp(interface, zxdg_output_manager_v1_interface.name) == 0) {
        if (!self->m_xdgOutput) {
            self->m_xdgOutput = static_cast<zxdg_output_manager_v1 *>(
                    wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface,
                                     std::min(version, 3u)));
        }
        return;
    }

    if (std::strcmp(interface, treeland_cooperation_manager_v1_interface.name) == 0) {
        if (!self->m_cooperation) {
            self->m_cooperation = static_cast<treeland_cooperation_manager_v1 *>(
                    wl_registry_bind(registry, name,
                                     &treeland_cooperation_manager_v1_interface, 1));
        }
        return;
    }
}

void WaylandConnection::onGlobalRemove(void *, wl_registry *, uint32_t)
{
}

void WaylandConnection::onSeatCapabilities(void *data, wl_seat *, uint32_t capabilities)
{
    auto *self = static_cast<WaylandConnection *>(data);
    if (self)
        self->m_seatCapabilities = capabilities;
}

void WaylandConnection::onSeatName(void *data, wl_seat *, const char *name)
{
    auto *self = static_cast<WaylandConnection *>(data);
    if (self && name)
        self->m_seatName = name;
}

void WaylandConnection::onOutputGeometry(void *data, wl_output *, int32_t x, int32_t y,
                                         int32_t, int32_t, int32_t, const char *,
                                         const char *, int32_t)
{
    auto *self = static_cast<WaylandConnection *>(data);
    if (!self)
        return;
    self->m_outputX = x;
    self->m_outputY = y;
}

void WaylandConnection::onOutputMode(void *data, wl_output *, uint32_t flags,
                                     int32_t width, int32_t height, int32_t)
{
    auto *self = static_cast<WaylandConnection *>(data);
    if (!self)
        return;
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        self->m_outputWidth = width;
        self->m_outputHeight = height;
        self->m_outputModeReady = width > 0 && height > 0;
    }
}

void WaylandConnection::onOutputScale(void *data, wl_output *, int32_t factor)
{
    auto *self = static_cast<WaylandConnection *>(data);
    if (self && factor > 0)
        self->m_outputScale = factor;
}

void WaylandConnection::onOutputName(void *data, wl_output *, const char *)
{
    auto *self = static_cast<WaylandConnection *>(data);
    if (self)
        self->m_outputDone = self->m_outputDone || self->m_outputModeReady;
}

void WaylandConnection::onOutputDescription(void *, wl_output *, const char *)
{
}

void WaylandConnection::onOutputDone(void *data, wl_output *)
{
    auto *self = static_cast<WaylandConnection *>(data);
    if (!self)
        return;
    self->m_outputDone = true;
    self->m_outputDone = self->m_outputDone && self->m_outputModeReady;
}

} // namespace wayland
} // namespace deskmesh
