// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <ApplicationServices/ApplicationServices.h>

#include "common/layout.h"
#include "common/util.h"
#include "deskmesh/log.h"
#include "deskmesh/screenlayout.h"
#include "macbackend.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <utility>

namespace deskmesh {
namespace {

std::vector<ScreenInfo> queryScreens()
{
    uint32_t count = 0;
    if (CGGetActiveDisplayList(0, nullptr, &count) != kCGErrorSuccess || count == 0)
        return {};

    std::vector<CGDirectDisplayID> displays(count);
    if (CGGetActiveDisplayList(count, displays.data(), &count) != kCGErrorSuccess
        || count == 0) {
        return {};
    }

    std::vector<ScreenInfo> screens;
    screens.reserve(count);
    for (uint32_t index = 0; index < count; ++index) {
        const CGDirectDisplayID display = displays[index];
        const CGRect bounds = CGDisplayBounds(display);

        const int width = static_cast<int>(std::llround(bounds.size.width));
        const int height = static_cast<int>(std::llround(bounds.size.height));
        if (width <= 0 || height <= 0)
            continue;

        ScreenInfo screen;
        screen.name = "display-" + std::to_string(display);
        screen.x = static_cast<int>(std::llround(bounds.origin.x));
        screen.y = static_cast<int>(std::llround(bounds.origin.y));
        screen.width = width;
        screen.height = height;
        screen.rotation = static_cast<int>(std::lround(CGDisplayRotation(display)));
        screen.rotation = ((screen.rotation % 360) + 360) % 360;
        screen.primary = CGDisplayIsMain(display) != 0;

        // Quartz reports global coordinates in points; the backing store may
        // be larger (Retina). Report the ratio as the scale.
        const double pixelWidth = static_cast<double>(CGDisplayPixelsWide(display));
        const double pixelHeight = static_cast<double>(CGDisplayPixelsHigh(display));
        const double scaleX = pixelWidth > 0 ? pixelWidth / width : 1.0;
        const double scaleY = pixelHeight > 0 ? pixelHeight / height : 1.0;
        screen.scale = std::max(scaleX, scaleY);
        if (screen.scale <= 0.0)
            screen.scale = 1.0;

        screens.push_back(std::move(screen));
    }
    return screens;
}

class MacScreenLayout final : public IScreenLayout {
public:
    ~MacScreenLayout() override;

    std::vector<ScreenInfo> screens() const override { return queryScreens(); }

    ScreenInfo screenAt(int x, int y) const override
    {
        return detail::nearestScreen(queryScreens(), x, y);
    }

    Status setCallback(std::function<void()> callback) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_ = std::make_unique<Impl>();
};

struct MacScreenLayout::Impl {
    std::mutex callbackMutex;
    std::function<void()> callback;

    std::mutex startMutex;
    std::thread watcher;
    std::atomic<bool> stopWatcher{false};

    std::mutex waitMutex;
    std::condition_variable waitCv;

    void watcherMain();
    void invokeCallback();
};

MacScreenLayout::~MacScreenLayout()
{
    impl_->stopWatcher = true;
    impl_->waitCv.notify_all();
    if (impl_->watcher.joinable()
        && impl_->watcher.get_id() != std::this_thread::get_id()) {
        impl_->watcher.join();
    }
}

Status MacScreenLayout::setCallback(std::function<void()> callback)
{
    {
        std::lock_guard<std::mutex> lock(impl_->callbackMutex);
        impl_->callback = std::move(callback);
    }

    if (!callback)
        return Status();

    std::lock_guard<std::mutex> lock(impl_->startMutex);
    if (impl_->watcher.joinable())
        return Status();

    impl_->stopWatcher = false;
    try {
        impl_->watcher = std::thread([impl = impl_.get()] { impl->watcherMain(); });
    } catch (...) {
        return Status(StatusCode::Internal, "cannot start the layout watcher thread");
    }
    return Status();
}

void MacScreenLayout::Impl::invokeCallback()
{
    std::function<void()> current;
    {
        std::lock_guard<std::mutex> lock(callbackMutex);
        current = callback;
    }
    if (!current)
        return;

    try {
        current();
    } catch (...) {
        logMessage(LogLevel::Error, "layout callback threw an exception");
    }
}

void MacScreenLayout::Impl::watcherMain()
{
    detail::setThreadName("dskm-layout");

    std::vector<ScreenInfo> lastScreens = queryScreens();
    std::unique_lock<std::mutex> lock(waitMutex);

    while (!stopWatcher.load()) {
        if (waitCv.wait_for(lock, std::chrono::seconds(1),
                            [this] { return stopWatcher.load(); })) {
            break;
        }

        lock.unlock();
        std::vector<ScreenInfo> screens = queryScreens();
        if (!detail::sameLayout(lastScreens, screens)) {
            lastScreens = std::move(screens);
            invokeCallback();
        }
        lock.lock();
    }
}

} // namespace

namespace mac {

std::unique_ptr<IScreenLayout> createScreenLayout()
{
    return std::make_unique<MacScreenLayout>();
}

} // namespace mac
} // namespace deskmesh
