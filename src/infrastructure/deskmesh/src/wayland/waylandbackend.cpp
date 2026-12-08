// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "backends.h"

#include "deskmesh/log.h"

#if defined(DESKMESH_HAVE_WAYLAND)

#include "wayland/waylandcapture.h"
#include "wayland/waylandclipboard.h"
#include "wayland/waylandconnection.h"
#include "wayland/waylandinjector.h"
#include "wayland/waylandscreenlayout.h"

#include <string>

namespace deskmesh {
namespace {

struct WaylandProbe {
    bool inject { false };
    bool capture { false };
    bool clipboard { false };
    bool layout { false };
    std::string reason;
};

WaylandProbe probeWayland()
{
    WaylandProbe probe;

    wayland::WaylandConnection connection;
    std::string error;
    if (!connection.connect(&error)) {
        probe.reason = error;
        return probe;
    }

    probe.inject = connection.virtualKeyboardManager()
            && connection.virtualPointerManager() && connection.seat();
    probe.clipboard = connection.dataControlManager() && connection.seat();
    probe.layout = connection.output() || connection.xdgOutputManager();
    connection.disconnect();

    if (probe.inject) {
        wayland::WaylandConnection privileged;
        // The cooperation manager is only advertised to a security-context
        // client with app_id "dde-cooperation". Failing here is normal on a
        // stock treeland; input injection still works.
        if (privileged.connectPrivileged(&error))
            probe.capture = privileged.cooperationManager() != nullptr;
    }

    if (!probe.inject)
        probe.reason = "wl_seat or virtual keyboard/pointer protocols are missing";
    return probe;
}

class WaylandBackend final : public IBackend {
public:
    WaylandBackend()
    {
        const WaylandProbe probe = probeWayland();
        m_caps.inputInject = probe.inject;
        m_caps.inputState = probe.inject;
        m_caps.inputCapture = probe.capture;
        m_caps.inputGrab = probe.capture;
        m_caps.clipboard = probe.clipboard;
        m_caps.screenLayout = probe.layout;
        m_caps.globalHotkey = false;
        m_caps.screenCast = false;
        m_caps.clipboardPrimary = false;
        m_reason = probe.reason;
    }

    std::string name() const override { return "wayland"; }

    BackendCapabilities capabilities() const override { return m_caps; }

    std::unique_ptr<IInputInjector> createInputInjector() override
    {
        if (!m_caps.inputInject)
            return nullptr;

        auto injector = std::make_unique<wayland::WaylandInjector>();
        std::string error;
        const Status status = injector->init(&error);
        if (!status) {
            logMessage(LogLevel::Warning,
                       "Wayland input injection initialisation failed: " + error);
            return nullptr;
        }
        return injector;
    }

    std::unique_ptr<IInputCapture> createInputCapture() override
    {
        if (!m_caps.inputCapture)
            return nullptr;
        return std::make_unique<wayland::WaylandCapture>();
    }

    std::unique_ptr<IClipboard> createClipboard() override
    {
        if (!m_caps.clipboard)
            return nullptr;
        return std::make_unique<wayland::WaylandClipboard>();
    }

    std::unique_ptr<IScreenLayout> createScreenLayout() override
    {
        if (!m_caps.screenLayout)
            return nullptr;

        auto layout = std::make_unique<wayland::WaylandScreenLayout>();
        const Status status = layout->start();
        if (!status) {
            logMessage(LogLevel::Warning,
                       "Wayland screen layout initialisation failed: " + status.message);
        }
        return layout;
    }

    std::unique_ptr<IGlobalHotkey> createGlobalHotkey() override
    {
        return nullptr;
    }

private:
    BackendCapabilities m_caps;
    std::string m_reason;
};

} // namespace

namespace detail {

std::unique_ptr<IBackend> createWaylandBackend()
{
    return std::make_unique<WaylandBackend>();
}

bool waylandBackendAvailable(std::string *reason)
{
    const WaylandProbe probe = probeWayland();
    if (probe.inject) {
        if (reason) {
            *reason = "Wayland session with virtual input";
            if (!probe.capture) {
                *reason += "; native input capture is unavailable "
                           "(patched treeland required)";
            }
        }
        return true;
    }

    if (reason)
        *reason = probe.reason.empty() ? "Wayland backend is not usable" : probe.reason;
    return false;
}

} // namespace detail
} // namespace deskmesh

#else // !DESKMESH_HAVE_WAYLAND

namespace deskmesh {
namespace {

class WaylandBackend final : public IBackend {
public:
    std::string name() const override { return "wayland"; }
    BackendCapabilities capabilities() const override { return {}; }

    std::unique_ptr<IInputInjector> createInputInjector() override { return nullptr; }
    std::unique_ptr<IInputCapture> createInputCapture() override { return nullptr; }
    std::unique_ptr<IClipboard> createClipboard() override { return nullptr; }
    std::unique_ptr<IScreenLayout> createScreenLayout() override { return nullptr; }
    std::unique_ptr<IGlobalHotkey> createGlobalHotkey() override { return nullptr; }
};

} // namespace

namespace detail {

std::unique_ptr<IBackend> createWaylandBackend()
{
    return std::make_unique<WaylandBackend>();
}

bool waylandBackendAvailable(std::string *reason)
{
    if (reason) {
        *reason = "built without wayland-client, wayland-scanner or xkbcommon; "
                  "the native Wayland backend is unavailable";
    }
    return false;
}

} // namespace detail
} // namespace deskmesh

#endif // DESKMESH_HAVE_WAYLAND
