// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "winprelude.h"

#include "common/layout.h"
#include "common/util.h"
#include "deskmesh/log.h"
#include "deskmesh/screenlayout.h"
#include "winbackend.h"
#include "winutil.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <utility>

namespace deskmesh {
namespace {

int rotationDegrees(DWORD orientation)
{
    switch (orientation) {
    case DMDO_90: return 90;
    case DMDO_180: return 180;
    case DMDO_270: return 270;
    default: return 0;
    }
}

BOOL CALLBACK monitorProc(HMONITOR monitor, HDC, LPRECT, LPARAM data)
{
    auto *screens = reinterpret_cast<std::vector<ScreenInfo> *>(data);

    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info))
        return TRUE;

    const int width = info.rcMonitor.right - info.rcMonitor.left;
    const int height = info.rcMonitor.bottom - info.rcMonitor.top;
    if (width <= 0 || height <= 0)
        return TRUE;

    ScreenInfo screen;
    screen.name = win::wideToUtf8(info.szDevice);
    screen.x = info.rcMonitor.left;
    screen.y = info.rcMonitor.top;
    screen.width = width;
    screen.height = height;
    screen.scale = win::monitorScale(monitor);
    screen.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;

    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode))
        screen.rotation = rotationDegrees(mode.dmDisplayOrientation);

    screens->push_back(std::move(screen));
    return TRUE;
}

std::vector<ScreenInfo> queryScreens()
{
    std::vector<ScreenInfo> screens;
    EnumDisplayMonitors(nullptr, nullptr, monitorProc,
                        reinterpret_cast<LPARAM>(&screens));
    return screens;
}

class WindowsScreenLayout final : public IScreenLayout {
public:
    ~WindowsScreenLayout() override;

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

struct WindowsScreenLayout::Impl {
    std::mutex callbackMutex;
    std::function<void()> callback;

    std::thread watcher;
    std::atomic<bool> stopWatcher{false};
    std::mutex startMutex;
    std::mutex windowMutex;
    HWND window = nullptr;

    std::mutex readyMutex;
    std::condition_variable readyCv;
    bool ready = false;
    Status startStatus{StatusCode::Internal, "layout watcher did not start"};

    void finishStart(const Status &status);
    void watcherMain();
    void invokeCallback();
};

WindowsScreenLayout::~WindowsScreenLayout()
{
    impl_->stopWatcher = true;

    HWND window = nullptr;
    {
        std::lock_guard<std::mutex> lock(impl_->windowMutex);
        window = impl_->window;
    }
    if (window)
        PostMessageW(window, WM_CLOSE, 0, 0);

    if (impl_->watcher.joinable()
        && impl_->watcher.get_id() != std::this_thread::get_id()) {
        impl_->watcher.join();
    }
}

Status WindowsScreenLayout::setCallback(std::function<void()> callback)
{
    {
        std::lock_guard<std::mutex> lock(impl_->callbackMutex);
        impl_->callback = std::move(callback);
    }

    if (!callback)
        return Status();

    std::lock_guard<std::mutex> startLock(impl_->startMutex);
    if (impl_->watcher.joinable())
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
        if (impl_->watcher.joinable())
            impl_->watcher.join();
        return Status(StatusCode::Disconnected, "layout watcher startup timed out");
    }

    if (!impl_->startStatus) {
        const Status status = impl_->startStatus;
        readyLock.unlock();
        if (impl_->watcher.joinable())
            impl_->watcher.join();
        return status;
    }
    return Status();
}

void WindowsScreenLayout::Impl::finishStart(const Status &status)
{
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        startStatus = status;
        ready = true;
    }
    readyCv.notify_all();
}

void WindowsScreenLayout::Impl::invokeCallback()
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

void WindowsScreenLayout::Impl::watcherMain()
{
    detail::setThreadName("dskm-layout");

    static const wchar_t kClassName[] = L"DeskmeshLayoutWatcher";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = [](HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT {
        switch (message) {
        case WM_NCCREATE: {
            auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            return TRUE;
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        finishStart(Status(StatusCode::Internal,
                           "cannot register layout window class: "
                               + win::lastErrorMessage()));
        return;
    }

    // A hidden top-level window (not HWND_MESSAGE) is required: broadcast
    // messages such as WM_DISPLAYCHANGE are not delivered to message-only
    // windows.
    HWND watcherWindow = CreateWindowExW(0, kClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                                         nullptr, wc.hInstance, this);
    if (!watcherWindow) {
        finishStart(Status(StatusCode::Internal,
                           "cannot create layout watcher window: "
                               + win::lastErrorMessage()));
        return;
    }

    {
        std::lock_guard<std::mutex> lock(windowMutex);
        this->window = watcherWindow;
    }

    finishStart(Status());

    auto lastPoll = std::chrono::steady_clock::now();
    auto pendingSince = lastPoll;
    bool pending = false;
    std::vector<ScreenInfo> lastScreens = queryScreens();

    MSG message{};
    while (!stopWatcher) {
        const DWORD wait = MsgWaitForMultipleObjectsEx(
            0, nullptr, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);

        if (wait == WAIT_OBJECT_0) {
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) {
                    stopWatcher = true;
                    break;
                }
                if (message.message == WM_DISPLAYCHANGE
                    || message.message == WM_SETTINGCHANGE) {
                    pending = true;
                    pendingSince = std::chrono::steady_clock::now();
                }
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }

        const auto now = std::chrono::steady_clock::now();
        bool refresh = false;
        if (pending
            && now - pendingSince >= std::chrono::milliseconds(150)) {
            pending = false;
            refresh = true;
        }
        if (now - lastPoll >= std::chrono::seconds(2)) {
            lastPoll = now;
            refresh = true;
        }

        if (!refresh)
            continue;

        std::vector<ScreenInfo> screens = queryScreens();
        if (!detail::sameLayout(lastScreens, screens)) {
            lastScreens = std::move(screens);
            invokeCallback();
        }
    }

    {
        std::lock_guard<std::mutex> lock(windowMutex);
        this->window = nullptr;
    }
    if (IsWindow(window))
        DestroyWindow(window);
}

} // namespace

namespace win {

std::unique_ptr<IScreenLayout> createScreenLayout()
{
    return std::make_unique<WindowsScreenLayout>();
}

} // namespace win
} // namespace deskmesh
