// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "winprelude.h"

#include "common/keysym.h"
#include "common/util.h"
#include "deskmesh/hotkey.h"
#include "deskmesh/log.h"
#include "win_keymap.h"
#include "winbackend.h"
#include "winutil.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace deskmesh {
namespace {

constexpr UINT kRegisterMessage = WM_APP + 1;
constexpr UINT kUnregisterMessage = WM_APP + 2;
constexpr UINT kUnregisterAllMessage = WM_APP + 3;

uint64_t comboKey(uint32_t keysym, uint32_t modifiers)
{
    const uint32_t normalized = modifiers & ~(keysym::LockMask | keysym::Mod2Mask);
    return (static_cast<uint64_t>(keysym) << 32) | normalized;
}

class WindowsHotkey final : public IGlobalHotkey {
public:
    WindowsHotkey();
    ~WindowsHotkey() override;

    Status registerHotkey(const Hotkey &hotkey, std::function<void()> callback) override;
    Status unregisterHotkey(const Hotkey &hotkey) override;
    void unregisterAll() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct WindowsHotkey::Impl {
    struct RegisterRequest {
        Hotkey hotkey;
        std::function<void()> callback;
        Status result;
    };

    struct Registration {
        Hotkey hotkey;
        uint32_t winModifiers = 0;
        uint16_t vk = 0;
        std::function<void()> callback;
    };

    std::mutex startMutex;
    std::thread thread;
    std::atomic<bool> stopThread{false};

    std::mutex windowMutex;
    HWND window = nullptr;
    DWORD threadId = 0;

    std::mutex readyMutex;
    std::condition_variable readyCv;
    bool ready = false;
    Status startStatus{StatusCode::Internal, "hotkey worker did not start"};

    std::mutex stateMutex;
    std::map<int, Registration> registrations;
    std::map<uint64_t, int> byCombo;
    int nextId = 1;

    Status start();
    void stop();
    void threadMain();
    void finishStart(const Status &status);
    bool onThread() const;
    void handleHotkey(int id);
    Status registerOnThread(const Hotkey &hotkey, std::function<void()> callback);
    Status unregisterOnThread(const Hotkey &hotkey);
    void unregisterAllOnThread();
};

WindowsHotkey::WindowsHotkey()
    : impl_(std::make_unique<Impl>())
{
    impl_->start();
}

WindowsHotkey::~WindowsHotkey()
{
    impl_->stop();
}

Status WindowsHotkey::Impl::start()
{
    std::lock_guard<std::mutex> startLock(startMutex);
    if (thread.joinable())
        return Status();

    stopThread = false;
    {
        std::lock_guard<std::mutex> lock(windowMutex);
        window = nullptr;
        threadId = 0;
    }
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        ready = false;
        startStatus = Status(StatusCode::Internal, "hotkey worker did not start");
    }

    thread = std::thread([this] { threadMain(); });

    std::unique_lock<std::mutex> lock(readyMutex);
    if (!readyCv.wait_for(lock, std::chrono::seconds(5), [this] { return ready; })) {
        stopThread = true;
        lock.unlock();

        DWORD id = 0;
        {
            std::lock_guard<std::mutex> windowLock(windowMutex);
            id = threadId;
        }
        if (id)
            PostThreadMessageW(id, WM_QUIT, 0, 0);

        if (thread.joinable())
            thread.join();
        return Status(StatusCode::Disconnected, "hotkey worker startup timed out");
    }
    return startStatus;
}

void WindowsHotkey::Impl::stop()
{
    std::lock_guard<std::mutex> startLock(startMutex);
    if (!thread.joinable())
        return;

    stopThread = true;
    HWND current = nullptr;
    DWORD id = 0;
    {
        std::lock_guard<std::mutex> lock(windowMutex);
        current = window;
        id = threadId;
    }

    if (current)
        PostMessageW(current, WM_CLOSE, 0, 0);
    else if (id)
        PostThreadMessageW(id, WM_QUIT, 0, 0);

    if (thread.get_id() != std::this_thread::get_id())
        thread.join();
}

void WindowsHotkey::Impl::finishStart(const Status &status)
{
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        startStatus = status;
        ready = true;
    }
    readyCv.notify_all();
}

bool WindowsHotkey::Impl::onThread() const
{
    return thread.joinable() && thread.get_id() == std::this_thread::get_id();
}

void WindowsHotkey::Impl::threadMain()
{
    detail::setThreadName("dskm-hotkey");

    static const wchar_t kClassName[] = L"DeskmeshHotkeyWindow";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = [](HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT {
        auto *self = reinterpret_cast<WindowsHotkey::Impl *>(
            GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (message) {
        case WM_NCCREATE: {
            auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            return TRUE;
        }
        case kRegisterMessage: {
            auto *request = reinterpret_cast<RegisterRequest *>(lParam);
            request->result = self->registerOnThread(std::move(request->hotkey),
                                                     std::move(request->callback));
            return 0;
        }
        case kUnregisterMessage: {
            auto *request = reinterpret_cast<std::pair<Hotkey, Status *> *>(lParam);
            *request->second = self->unregisterOnThread(request->first);
            return 0;
        }
        case kUnregisterAllMessage:
            self->unregisterAllOnThread();
            return 0;
        case WM_HOTKEY:
            if (self)
                self->handleHotkey(static_cast<int>(wParam));
            return 0;
        case WM_CLOSE:
            if (self)
                self->unregisterAllOnThread();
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
                           "cannot register hotkey window class: "
                               + win::lastErrorMessage()));
        return;
    }

    HWND hwnd = CreateWindowExW(0, kClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                nullptr, wc.hInstance, this);
    if (!hwnd) {
        finishStart(Status(StatusCode::Internal,
                           "cannot create hotkey window: " + win::lastErrorMessage()));
        return;
    }

    {
        std::lock_guard<std::mutex> lock(windowMutex);
        window = hwnd;
        threadId = GetCurrentThreadId();
    }

    finishStart(Status());

    MSG message{};
    while (!stopThread && GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    unregisterAllOnThread();

    {
        std::lock_guard<std::mutex> lock(windowMutex);
        window = nullptr;
        threadId = 0;
    }
    if (IsWindow(hwnd))
        DestroyWindow(hwnd);
}

void WindowsHotkey::Impl::handleHotkey(int id)
{
    std::function<void()> callback;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        const auto found = registrations.find(id);
        if (found == registrations.end())
            return;
        callback = found->second.callback;
    }
    if (!callback)
        return;

    try {
        callback();
    } catch (...) {
        logMessage(LogLevel::Error, "hotkey callback threw an exception");
    }
}

Status WindowsHotkey::Impl::registerOnThread(const Hotkey &hotkey,
                                             std::function<void()> callback)
{
    uint32_t winModifiers = 0;
    if (!win::hotkeyModifiers(hotkey.modifiers, &winModifiers))
        return Status(StatusCode::NotSupported,
                      "hotkey modifier has no Windows equivalent");

    win::VkMapping mapping;
    if (!win::keysymToVk(hotkey.keysym, &mapping))
        return Status(StatusCode::NotSupported,
                      "hotkey key has no Windows virtual-key mapping");

    const uint64_t key = comboKey(hotkey.keysym, hotkey.modifiers);

    std::lock_guard<std::mutex> lock(stateMutex);
    if (byCombo.find(key) != byCombo.end())
        return Status(StatusCode::Conflict, "hotkey is already registered by this process");

    const int id = nextId++;
    // MOD_NOREPEAT suppresses auto-repeat while the combination is held.
    if (!RegisterHotKey(window, id, winModifiers | win::ModNoRepeat, mapping.vk)) {
        const DWORD error = GetLastError();
        if (error == ERROR_HOTKEY_ALREADY_REGISTERED)
            return Status(StatusCode::Conflict, "hotkey is already grabbed by another client");
        return Status(StatusCode::Internal,
                      "RegisterHotKey failed: " + win::lastErrorMessage(error));
    }

    Registration registration;
    registration.hotkey = hotkey;
    registration.winModifiers = winModifiers;
    registration.vk = mapping.vk;
    registration.callback = std::move(callback);
    registrations.emplace(id, std::move(registration));
    byCombo.emplace(key, id);
    return Status();
}

Status WindowsHotkey::Impl::unregisterOnThread(const Hotkey &hotkey)
{
    const uint64_t key = comboKey(hotkey.keysym, hotkey.modifiers);

    std::lock_guard<std::mutex> lock(stateMutex);
    const auto combo = byCombo.find(key);
    if (combo == byCombo.end())
        return Status();

    const int id = combo->second;
    if (!UnregisterHotKey(window, id))
        return Status(StatusCode::Internal,
                      "UnregisterHotKey failed: " + win::lastErrorMessage());

    registrations.erase(id);
    byCombo.erase(combo);
    return Status();
}

void WindowsHotkey::Impl::unregisterAllOnThread()
{
    std::lock_guard<std::mutex> lock(stateMutex);
    for (const auto &entry : registrations)
        UnregisterHotKey(window, entry.first);
    registrations.clear();
    byCombo.clear();
}

Status WindowsHotkey::registerHotkey(const Hotkey &hotkey, std::function<void()> callback)
{
    if (hotkey.keysym == 0)
        return Status(StatusCode::InvalidArgument, "hotkey keysym must not be 0");
    if (impl_->onThread())
        return Status(StatusCode::Internal,
                      "registerHotkey must not be called from a hotkey callback");
    if (!impl_->thread.joinable())
        return Status(StatusCode::Disconnected, "hotkey worker is not running");

    HWND window = nullptr;
    {
        std::lock_guard<std::mutex> lock(impl_->windowMutex);
        window = impl_->window;
    }
    if (!window)
        return Status(StatusCode::Disconnected, "hotkey window is not available");

    Impl::RegisterRequest request;
    request.hotkey = hotkey;
    request.callback = std::move(callback);
    SendMessageW(window, kRegisterMessage, 0, reinterpret_cast<LPARAM>(&request));
    return request.result;
}

Status WindowsHotkey::unregisterHotkey(const Hotkey &hotkey)
{
    if (impl_->onThread())
        return Status(StatusCode::Internal,
                      "unregisterHotkey must not be called from a hotkey callback");

    if (!impl_->thread.joinable())
        return Status(StatusCode::Disconnected, "hotkey worker is not running");

    HWND window = nullptr;
    {
        std::lock_guard<std::mutex> lock(impl_->windowMutex);
        window = impl_->window;
    }
    if (!window)
        return Status(StatusCode::Disconnected, "hotkey window is not available");

    Status result(StatusCode::Internal, "unregister request was not executed");
    std::pair<Hotkey, Status *> request{hotkey, &result};
    SendMessageW(window, kUnregisterMessage, 0, reinterpret_cast<LPARAM>(&request));
    return result;
}

void WindowsHotkey::unregisterAll()
{
    if (impl_->onThread()) {
        impl_->unregisterAllOnThread();
        return;
    }

    HWND window = nullptr;
    {
        std::lock_guard<std::mutex> lock(impl_->windowMutex);
        window = impl_->window;
    }
    if (window)
        SendMessageW(window, kUnregisterAllMessage, 0, 0);
}

} // namespace

namespace win {

std::unique_ptr<IGlobalHotkey> createHotkey()
{
    return std::make_unique<WindowsHotkey>();
}

} // namespace win
} // namespace deskmesh
