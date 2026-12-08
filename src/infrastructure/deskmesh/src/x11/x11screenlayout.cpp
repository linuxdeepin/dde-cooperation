// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/extensions/Xrandr.h>

#include <poll.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "x11prelude.h"

#include "common/util.h"
#include "common/x11util.h"
#include "deskmesh/log.h"
#include "deskmesh/screenlayout.h"
#include "x11backend.h"

namespace deskmesh {
namespace {

int rotationDegrees(Rotation rotation)
{
    if (rotation & RR_Rotate_90)
        return 90;
    if (rotation & RR_Rotate_180)
        return 180;
    if (rotation & RR_Rotate_270)
        return 270;
    return 0;
}

double xftScale(Display *display)
{
    const char *resources = XResourceManagerString(display);
    if (!resources || !*resources)
        return 1.0;

    XrmInitialize();
    XrmDatabase database = XrmGetStringDatabase(resources);
    if (!database)
        return 1.0;

    double scale = 1.0;
    char *type = nullptr;
    XrmValue value{};
    if (XrmGetResource(database, "Xft.dpi", "Xft.Dpi", &type, &value) && value.addr) {
        const double dpi = std::atof(value.addr);
        if (dpi >= 48.0 && dpi <= 480.0)
            scale = dpi / 96.0;
    }
    XrmDestroyDatabase(database);
    return scale;
}

class X11ScreenLayout final : public IScreenLayout {
public:
    X11ScreenLayout();
    ~X11ScreenLayout() override;

    Status init();

    std::vector<ScreenInfo> screens() const override;
    ScreenInfo screenAt(int x, int y) const override;
    Status setCallback(std::function<void()> callback) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct X11ScreenLayout::Impl {
    mutable std::mutex queryMutex;
    detail::DisplayHandle display;
    detail::XErrorGuard guard;
    double scale = 1.0;
    bool randrAvailable = false;

    mutable std::mutex callbackMutex;
    std::function<void()> callback;

    std::mutex watcherMutex;
    std::thread watcher;
    std::atomic<bool> stopWatcher{false};
    bool watcherStarted = false;

    std::mutex readyMutex;
    std::condition_variable readyCv;
    bool ready = false;
    Status startStatus{StatusCode::Internal, "layout watcher did not start"};

    bool queryLocked(std::vector<ScreenInfo> *out) const;
    void watcherMain();
    void finishStart(const Status &status);
};

X11ScreenLayout::X11ScreenLayout()
    : impl_(std::make_unique<Impl>())
{
}

X11ScreenLayout::~X11ScreenLayout()
{
    impl_->stopWatcher = true;
    if (impl_->watcher.joinable())
        impl_->watcher.join();
}

Status X11ScreenLayout::init()
{
    std::lock_guard<std::mutex> lock(impl_->queryMutex);
    if (!impl_->display.open())
        return Status(StatusCode::Disconnected,
                      "cannot open X display " + detail::getEnv("DISPLAY"));

    int eventBase = 0;
    int errorBase = 0;
    if (!XRRQueryExtension(impl_->display.get(), &eventBase, &errorBase)) {
        logMessage(LogLevel::Warning, "XRandR extension is unavailable; layout is empty");
        return Status(StatusCode::NotSupported, "XRandR extension is unavailable");
    }

    impl_->randrAvailable = true;
    impl_->scale = xftScale(impl_->display.get());
    return Status();
}

bool X11ScreenLayout::Impl::queryLocked(std::vector<ScreenInfo> *out) const
{
    out->clear();
    if (!display || !randrAvailable)
        return false;

    Display *dpy = display.get();
    Window root = DefaultRootWindow(dpy);

    XRRScreenResources *resources = XRRGetScreenResourcesCurrent(dpy, root);
    if (!resources)
        resources = XRRGetScreenResources(dpy, root);
    if (!resources)
        return false;

    const RROutput primary = XRRGetOutputPrimary(dpy, root);

    for (int i = 0; i < resources->noutput; ++i) {
        const RROutput output = resources->outputs[i];
        XRROutputInfo *outputInfo = XRRGetOutputInfo(dpy, resources, output);
        if (!outputInfo)
            continue;

        if (outputInfo->connection != RR_Connected || outputInfo->crtc == None) {
            XRRFreeOutputInfo(outputInfo);
            continue;
        }

        XRRCrtcInfo *crtcInfo = XRRGetCrtcInfo(dpy, resources, outputInfo->crtc);
        if (!crtcInfo) {
            XRRFreeOutputInfo(outputInfo);
            continue;
        }

        if (crtcInfo->width > 0 && crtcInfo->height > 0) {
            ScreenInfo screen;
            screen.name = outputInfo->name ? outputInfo->name : "";
            screen.x = crtcInfo->x;
            screen.y = crtcInfo->y;
            screen.width = static_cast<int>(crtcInfo->width);
            screen.height = static_cast<int>(crtcInfo->height);
            screen.scale = scale;
            screen.rotation = rotationDegrees(crtcInfo->rotation);
            screen.primary = (output == primary);
            out->push_back(std::move(screen));
        }

        XRRFreeCrtcInfo(crtcInfo);
        XRRFreeOutputInfo(outputInfo);
    }

    XRRFreeScreenResources(resources);
    return true;
}

std::vector<ScreenInfo> X11ScreenLayout::screens() const
{
    std::lock_guard<std::mutex> lock(impl_->queryMutex);
    std::vector<ScreenInfo> result;
    impl_->queryLocked(&result);
    return result;
}

ScreenInfo X11ScreenLayout::screenAt(int x, int y) const
{
    const std::vector<ScreenInfo> all = screens();
    if (all.empty())
        return ScreenInfo{};

    for (const ScreenInfo &screen : all) {
        if (x >= screen.x && x < screen.x + screen.width && y >= screen.y
            && y < screen.y + screen.height) {
            return screen;
        }
    }

    // Outside every output: return the nearest one so callers always have a
    // usable coordinate origin.
    const ScreenInfo *nearest = &all.front();
    long bestDistance = -1;
    for (const ScreenInfo &screen : all) {
        const long centerX = screen.x + screen.width / 2;
        const long centerY = screen.y + screen.height / 2;
        const long dx = centerX - static_cast<long>(x);
        const long dy = centerY - static_cast<long>(y);
        const long distance = dx * dx + dy * dy;
        if (bestDistance < 0 || distance < bestDistance) {
            bestDistance = distance;
            nearest = &screen;
        }
    }
    return *nearest;
}

Status X11ScreenLayout::setCallback(std::function<void()> callback)
{
    {
        std::lock_guard<std::mutex> lock(impl_->callbackMutex);
        impl_->callback = std::move(callback);
    }

    if (!callback)
        return Status();

    std::lock_guard<std::mutex> lock(impl_->watcherMutex);
    if (impl_->watcherStarted)
        return Status();

    impl_->stopWatcher = false;
    {
        std::lock_guard<std::mutex> readyLock(impl_->readyMutex);
        impl_->ready = false;
        impl_->startStatus = Status(StatusCode::Internal, "layout watcher did not start");
    }

    impl_->watcher = std::thread([impl = impl_.get()] { impl->watcherMain(); });

    std::unique_lock<std::mutex> readyLock(impl_->readyMutex);
    if (!impl_->readyCv.wait_for(readyLock, std::chrono::seconds(5),
                                 [this] { return impl_->ready; })) {
        impl_->stopWatcher = true;
        readyLock.unlock();
        impl_->watcher.join();
        return Status(StatusCode::Disconnected, "layout watcher startup timed out");
    }

    if (!impl_->startStatus) {
        readyLock.unlock();
        if (impl_->watcher.joinable())
            impl_->watcher.join();
        return impl_->startStatus;
    }

    impl_->watcherStarted = true;
    return Status();
}

void X11ScreenLayout::Impl::finishStart(const Status &status)
{
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        startStatus = status;
        ready = true;
    }
    readyCv.notify_all();
}

void X11ScreenLayout::Impl::watcherMain()
{
    detail::setThreadName("ishare-layout");
    detail::XErrorGuard watcherGuard;

    Display *dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        finishStart(Status(StatusCode::Disconnected, "layout watcher cannot open display"));
        return;
    }

    int eventBase = 0;
    int errorBase = 0;
    if (!XRRQueryExtension(dpy, &eventBase, &errorBase)) {
        finishStart(Status(StatusCode::NotSupported, "XRandR extension is unavailable"));
        XCloseDisplay(dpy);
        return;
    }

    Window root = DefaultRootWindow(dpy);
    XRRSelectInput(dpy, root, RRScreenChangeNotifyMask | RRCrtcChangeNotifyMask
                                  | RROutputChangeNotifyMask);
    XFlush(dpy);
    finishStart(Status());

    const int fd = ConnectionNumber(dpy);
    while (!stopWatcher) {
        pollfd descriptor{};
        descriptor.fd = fd;
        descriptor.events = POLLIN;
        (void)::poll(&descriptor, 1, 100);

        bool changed = false;
        while (XPending(dpy) > 0) {
            XEvent event;
            XNextEvent(dpy, &event);

            if (event.type == eventBase + RRScreenChangeNotify) {
                XRRUpdateConfiguration(&event);
                changed = true;
            } else if (event.type == eventBase + RRNotify) {
                changed = true;
            }
        }

        if (!changed)
            continue;

        // Coalesce bursts of CRTC/output notifications (mode switches emit
        // several in a row) before waking the application.
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        while (XPending(dpy) > 0) {
            XEvent event;
            XNextEvent(dpy, &event);
            if (event.type == eventBase + RRScreenChangeNotify)
                XRRUpdateConfiguration(&event);
        }

        std::function<void()> current;
        {
            std::lock_guard<std::mutex> lock(callbackMutex);
            current = callback;
        }
        if (current) {
            try {
                current();
            } catch (...) {
                logMessage(LogLevel::Error, "layout callback threw an exception");
            }
        }
    }

    XCloseDisplay(dpy);
}

} // namespace

namespace x11 {

std::unique_ptr<IScreenLayout> createScreenLayout()
{
    auto layout = std::make_unique<X11ScreenLayout>();
    const Status status = layout->init();
    if (!status) {
        logMessage(LogLevel::Warning,
                   std::string("X11 screen layout initialisation failed: ") + status.message);
    }
    return layout;
}

} // namespace x11
} // namespace deskmesh
