// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "deskmesh/screenlayout.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct wl_display;
struct wl_registry;
struct wl_output;
struct zxdg_output_manager_v1;
struct zxdg_output_v1;

namespace deskmesh {
namespace wayland {

// Screen layout from wl_output plus zxdg_output_v1.
//
// The watcher owns its display connection; queries take a snapshot under a
// mutex so they never touch the Wayland connection from the caller's thread.
class WaylandScreenLayout final : public IScreenLayout
{
public:
    WaylandScreenLayout();
    ~WaylandScreenLayout() override;

    WaylandScreenLayout(const WaylandScreenLayout &) = delete;
    WaylandScreenLayout &operator=(const WaylandScreenLayout &) = delete;

    Status start();
    void stop();

    // IScreenLayout
    std::vector<ScreenInfo> screens() const override;
    ScreenInfo screenAt(int x, int y) const override;
    Status setCallback(std::function<void()> callback) override;

private:
    struct OutputState {
        WaylandScreenLayout *self { nullptr };
        uint32_t globalName { 0 };
        wl_output *output { nullptr };
        zxdg_output_v1 *xdg { nullptr };

        int geometryX { 0 };
        int geometryY { 0 };
        int width { 0 };
        int height { 0 };
        int scale { 1 };
        int transform { 0 };

        int logicalX { 0 };
        int logicalY { 0 };
        int logicalWidth { 0 };
        int logicalHeight { 0 };
        bool hasLogical { false };

        std::string name;
        std::string description;
        bool wlDone { false };
        bool xdgDone { false };
    };

    void run();
    void stopThread();
    void drainWakePipe();
    void notifyChanged();

    void addOutput(uint32_t name, uint32_t version);
    void removeOutput(uint32_t name);
    void ensureXdgOutput(OutputState *state);
    void applyGeometry(OutputState *state);

    static void onGlobal(void *data, wl_registry *registry, uint32_t name,
                         const char *interface, uint32_t version);
    static void onGlobalRemove(void *data, wl_registry *registry, uint32_t name);

    static void onOutputGeometry(void *data, wl_output *output, int32_t x, int32_t y,
                                 int32_t physicalWidth, int32_t physicalHeight,
                                 int32_t subpixel, const char *make, const char *model,
                                 int32_t transform);
    static void onOutputMode(void *data, wl_output *output, uint32_t flags,
                             int32_t width, int32_t height, int32_t refresh);
    static void onOutputDone(void *data, wl_output *output);
    static void onOutputScale(void *data, wl_output *output, int32_t factor);
    static void onOutputName(void *data, wl_output *output, const char *name);
    static void onOutputDescription(void *data, wl_output *output,
                                    const char *description);

    static void onXdgLogicalPosition(void *data, zxdg_output_v1 *xdg, int32_t x,
                                     int32_t y);
    static void onXdgLogicalSize(void *data, zxdg_output_v1 *xdg, int32_t width,
                                 int32_t height);
    static void onXdgDone(void *data, zxdg_output_v1 *xdg);
    static void onXdgName(void *data, zxdg_output_v1 *xdg, const char *name);
    static void onXdgDescription(void *data, zxdg_output_v1 *xdg,
                                 const char *description);

    wl_display *m_display { nullptr };
    wl_registry *m_registry { nullptr };
    zxdg_output_manager_v1 *m_xdgManager { nullptr };

    std::thread m_thread;
    std::atomic<bool> m_running { false };
    std::atomic<bool> m_stop { false };
    int m_eventFd { -1 };
    bool m_initializing { true };

    mutable std::mutex m_stateMutex;
    std::map<uint32_t, std::unique_ptr<OutputState>> m_outputs;

    std::mutex m_callbackMutex;
    std::function<void()> m_callback;
};

} // namespace wayland
} // namespace deskmesh
