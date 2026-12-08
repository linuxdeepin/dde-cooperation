// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>

struct wl_display;
struct wl_registry;
struct wl_seat;
struct wl_output;
struct zwp_virtual_keyboard_manager_v1;
struct zwlr_virtual_pointer_manager_v1;
struct ext_data_control_manager_v1;
struct zxdg_output_manager_v1;
struct treeland_cooperation_manager_v1;

namespace deskmesh {
namespace wayland {

// A single Wayland client connection with the globals used by the deskmesh
// Wayland backend.
//
// Two flavours are supported:
//  - connect(): the ordinary session connection, used for injection,
//    clipboard and screen layout.
//  - connectPrivileged(): a connection created through
//    wp_security_context_v1 with app_id "dde-cooperation". Treeland only
//    exposes treeland_cooperation_manager_v1 to such clients.
class WaylandConnection
{
public:
    WaylandConnection();
    ~WaylandConnection();

    WaylandConnection(const WaylandConnection &) = delete;
    WaylandConnection &operator=(const WaylandConnection &) = delete;

    bool connect(std::string *error);
    bool connectPrivileged(std::string *error);
    void disconnect();

    wl_display *display() const { return m_display; }
    wl_seat *seat() const { return m_seat; }
    const std::string &seatName() const { return m_seatName; }
    uint32_t seatCapabilities() const { return m_seatCapabilities; }

    wl_output *output() const { return m_output; }
    uint32_t outputWidth() const { return m_outputWidth; }
    uint32_t outputHeight() const { return m_outputHeight; }
    uint32_t outputScale() const { return m_outputScale; }
    int32_t outputX() const { return m_outputX; }
    int32_t outputY() const { return m_outputY; }
    bool outputReady() const { return m_outputDone && m_outputModeReady; }

    zwp_virtual_keyboard_manager_v1 *virtualKeyboardManager() const
    {
        return m_virtualKeyboard;
    }
    zwlr_virtual_pointer_manager_v1 *virtualPointerManager() const
    {
        return m_virtualPointer;
    }
    ext_data_control_manager_v1 *dataControlManager() const { return m_dataControl; }
    zxdg_output_manager_v1 *xdgOutputManager() const { return m_xdgOutput; }
    treeland_cooperation_manager_v1 *cooperationManager() const { return m_cooperation; }

    bool roundtrip();
    int fd() const;

private:
    static void onGlobal(void *data, wl_registry *registry, uint32_t name,
                         const char *interface, uint32_t version);
    static void onGlobalRemove(void *data, wl_registry *registry, uint32_t name);

    static void onSeatCapabilities(void *data, wl_seat *seat, uint32_t capabilities);
    static void onSeatName(void *data, wl_seat *seat, const char *name);

    static void onOutputGeometry(void *data, wl_output *output, int32_t x, int32_t y,
                                 int32_t physicalWidth, int32_t physicalHeight,
                                 int32_t subpixel, const char *make, const char *model,
                                 int32_t transform);
    static void onOutputMode(void *data, wl_output *output, uint32_t flags,
                             int32_t width, int32_t height, int32_t refresh);
    static void onOutputScale(void *data, wl_output *output, int32_t factor);
    static void onOutputName(void *data, wl_output *output, const char *name);
    static void onOutputDescription(void *data, wl_output *output, const char *description);
    static void onOutputDone(void *data, wl_output *output);

    void reset();

    wl_display *m_display { nullptr };
    wl_registry *m_registry { nullptr };
    wl_seat *m_seat { nullptr };
    std::string m_seatName;
    uint32_t m_seatCapabilities { 0 };

    wl_output *m_output { nullptr };
    int32_t m_outputWidth { 0 };
    int32_t m_outputHeight { 0 };
    int32_t m_outputScale { 1 };
    int32_t m_outputX { 0 };
    int32_t m_outputY { 0 };
    bool m_outputModeReady { false };
    bool m_outputDone { false };

    zwp_virtual_keyboard_manager_v1 *m_virtualKeyboard { nullptr };
    zwlr_virtual_pointer_manager_v1 *m_virtualPointer { nullptr };
    ext_data_control_manager_v1 *m_dataControl { nullptr };
    zxdg_output_manager_v1 *m_xdgOutput { nullptr };
    treeland_cooperation_manager_v1 *m_cooperation { nullptr };

    // Write end of the pipe passed to wp_security_context_v1 as close_fd. It
    // must stay open for the lifetime of the privileged connection.
    int m_closeFd { -1 };
};

} // namespace wayland
} // namespace deskmesh
