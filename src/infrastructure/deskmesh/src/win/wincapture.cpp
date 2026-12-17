// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "winprelude.h"

#include "common/keysym.h"
#include "common/util.h"
#include "deskmesh/input.h"
#include "deskmesh/log.h"
#include "win_keymap.h"
#include "winbackend.h"
#include "winutil.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <utility>

namespace deskmesh {
namespace {

constexpr UINT kDrainCommandsMessage = WM_APP + 21;
constexpr UINT_PTR kGrabWatchdogTimer = 1;
constexpr int kCenterTolerance = 32;

// Cursor for the 1x1 hider window: a fully transparent 1x1 cursor. The shape
// is set per window, so nothing global (like the ShowCursor counter) changes.
HCURSOR blankCursor()
{
    static HCURSOR cursor = []() -> HCURSOR {
        const BYTE andMask[2] = { 0xFF, 0xFF };
        const BYTE xorMask[2] = { 0x00, 0x00 };
        return CreateCursor(GetModuleHandleW(nullptr), 0, 0, 1, 1, andMask, xorMask);
    }();
    return cursor;
}

LRESULT CALLBACK cursorHiderProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_SETCURSOR) {
        if (HCURSOR cursor = blankCursor())
            SetCursor(cursor);
        return TRUE;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}
constexpr int kEdgeSuppressMargin = 2;
// Missing from some MinGW winuser.h revisions (Brazilian ABNT keys).
constexpr UINT kVkAbntC1 = 0xC1;
constexpr UINT kVkAbntC2 = 0xC2;

bool mouseButtonFlags(int buttonNumber, DWORD *downFlag, DWORD *upFlag,
                      DWORD *mouseData)
{
    switch (buttonNumber) {
    case 1:
        *downFlag = MOUSEEVENTF_LEFTDOWN;
        *upFlag = MOUSEEVENTF_LEFTUP;
        *mouseData = 0;
        return true;
    case 2:
        *downFlag = MOUSEEVENTF_MIDDLEDOWN;
        *upFlag = MOUSEEVENTF_MIDDLEUP;
        *mouseData = 0;
        return true;
    case 3:
        *downFlag = MOUSEEVENTF_RIGHTDOWN;
        *upFlag = MOUSEEVENTF_RIGHTUP;
        *mouseData = 0;
        return true;
    case 8:
    case 9:
        *downFlag = MOUSEEVENTF_XDOWN;
        *upFlag = MOUSEEVENTF_XUP;
        *mouseData = buttonNumber == 8 ? XBUTTON1 : XBUTTON2;
        return true;
    default:
        return false;
    }
}

bool isExtendedVirtualKey(UINT vk)
{
    switch (vk) {
    case VK_RMENU:
    case VK_RCONTROL:
    case VK_INSERT:
    case VK_DELETE:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_LEFT:
    case VK_UP:
    case VK_RIGHT:
    case VK_DOWN:
    case VK_NUMLOCK:
    case VK_DIVIDE:
    case VK_RWIN:
    case VK_APPS:
        return true;
    default:
        return false;
    }
}

uint32_t packedKey(UINT vk, bool extended)
{
    return static_cast<uint32_t>(vk) | (extended ? 0x10000u : 0u);
}

class WindowsCapture final : public IInputCapture, public IInputGrabber {
public:
    WindowsCapture();
    ~WindowsCapture() override;

    Status start() override;
    void stop() override;
    void setCallback(std::function<void(const InputEvent &)> callback) override;
    Status setScreenEdge(const ScreenEdgeConfig &config) override;

    Status grab(const GrabOptions &options) override;
    Status ungrab(int returnX, int returnY) override;
    bool isGrabbed() const override;
    Status warpPointer(int x, int y) override;
    LockState lockState() const override;
    PointerState pointerState() const override;
    void setGrabCallback(
        std::function<void(GrabState, const Status &)> callback) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct WindowsCapture::Impl {
    static thread_local Impl *current;
    static std::atomic<Impl *> grabOwner;

    struct CommandState {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        Status status{StatusCode::Internal, "capture command was not executed"};
    };

    struct Command {
        std::shared_ptr<CommandState> state;
        std::function<Status()> fn;
    };

    std::atomic<bool> stopThread{false};
    std::atomic<bool> running{false};
    std::atomic<bool> workerExited{false};
    std::atomic<bool> stopping{false};
    std::thread thread;
    std::mutex startMutex;
    std::atomic<DWORD> threadId{0};
    std::atomic<HWND> commandWindow{nullptr};

    std::mutex readyMutex;
    std::condition_variable readyCv;
    bool ready = false;
    Status startStatus{StatusCode::Internal, "capture worker did not start"};

    std::mutex callbackMutex;
    std::function<void(const InputEvent &)> callback;

    std::mutex commandMutex;
    std::deque<Command> commands;

    std::mutex grabCallbackMutex;
    std::function<void(GrabState, const Status &)> grabCallback;

    std::mutex configMutex;
    ScreenEdgeConfig edgeConfig;

    std::atomic<bool> grabbed{false};

    mutable std::mutex stateMutex;
    LockState cachedLockState;
    PointerState cachedPointerState;

    HHOOK keyboardHook = nullptr;
    HHOOK mouseHook = nullptr;

    // Keysym computed on key-down, reused for the matching key-up.
    std::map<uint32_t, uint32_t> downKeysyms;

    // Capture-thread grab state.
    bool cursorClipped = false;
    int cursorHideSteps = 0;
    int centerX = 0;
    int centerY = 0;
    POINT savedCursor{};
    POINT lastPoint{};
    bool haveLastPoint = false;
    bool warpPending = false;
    POINT warpTarget{};
    bool edgeSuppress = false;
    std::set<uint32_t> grabPressedKeys;
    std::set<int> grabPressedButtons;
    std::chrono::steady_clock::time_point lastMotionAt{};
    int desktopFailures = 0;

    // Raw mouse input is independent of the cursor warps used to keep the
    // pointer near the screen center, so its deltas stay correct while the
    // hook's absolute positions jump back and forth.
    POINT rawLastAbsolute{};
    bool rawAbsoluteValid = false;
    bool rawInputRegistered = false;

    // A 1x1 topmost window under the recentered pointer. The cursor shape is
    // owned by the window underneath it, so hiding works only while that
    // window belongs to the thread that calls ShowCursor (Barrier does the
    // same in MSWindowsDesks::deskLeave).
    HWND cursorHider = nullptr;

    // Keyboard layout/group cache (capture thread only).
    HKL cachedLayout = nullptr;
    uint32_t cachedGroup = 0;
    LockState ioLockState;
    uint32_t ioModifiers = 0;
    uint32_t ioButtons = 0;

    int wheelAccumulatorY = 0;
    int wheelAccumulatorX = 0;

    enum class Edge { NoEdge, LeftEdge, RightEdge, TopEdge, BottomEdge };
    Edge lastEdge = Edge::NoEdge;

    Status start();
    void stop();
    void threadMain();
    void finishStart(const Status &status);
    bool onCaptureThread() const;
    Status runOnCaptureThread(std::function<Status()> fn);
    void drainCommands();
    void failPendingCommands(const Status &status);
    void emit(const InputEvent &event);
    void emitGrab(GrabState state, const Status &status);

    Status doGrab(const GrabOptions &options);
    Status doUngrab(int returnX, int returnY, GrabState state,
                    const Status &status);
    Status doWarp(int x, int y, bool suppress);
    void restoreCursor();
    void seedGrabInputState();
    void releaseGrabInput();
    void onWatchdog();
    bool inputDesktopIsDefault();
    uint32_t pointerButtonsMask() const;
    void updateCachedPointer(int x, int y, uint32_t buttons, bool isGrabbed);
    void updateCachedLocks(const LockState &state);

    void handleKey(const KBDLLHOOKSTRUCT &info, bool pressed);
    void handleMouse(WPARAM message, const MSLLHOOKSTRUCT &info);
    void handleMotion(const MSLLHOOKSTRUCT &info);
    void handleRawInput(HRAWINPUT handle);
    void handleWheel(bool horizontal, int delta, const POINT &point,
                     uint64_t timestampUs);
    void handleButton(int button, bool pressed, const POINT &point,
                      uint64_t timestampUs);
    void checkEdges(int x, int y, uint64_t timestampUs);
    uint32_t computeKeysym(const KBDLLHOOKSTRUCT &info, HKL layout);
    void flushDeadKey(HKL layout);
    uint32_t currentModifiers() const;
    static void applyModifierCorrection(uint32_t keysym, bool pressed,
                                        uint32_t *modifiers);
    HKL currentLayout() const;
    uint32_t groupForLayout(HKL layout);
    LockState queryLockState(HKL layout);
    static bool isCharacterKey(UINT vk);
    static LRESULT CALLBACK keyboardProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK mouseProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK commandWndProc(HWND hwnd, UINT message,
                                           WPARAM wParam, LPARAM lParam);
};

thread_local WindowsCapture::Impl *WindowsCapture::Impl::current = nullptr;
std::atomic<WindowsCapture::Impl *> WindowsCapture::Impl::grabOwner{nullptr};

WindowsCapture::WindowsCapture()
    : impl_(std::make_unique<Impl>())
{
}

WindowsCapture::~WindowsCapture()
{
    impl_->stop();
}

Status WindowsCapture::start()
{
    return impl_->start();
}

void WindowsCapture::stop()
{
    impl_->stop();
}

void WindowsCapture::setCallback(std::function<void(const InputEvent &)> callback)
{
    std::lock_guard<std::mutex> lock(impl_->callbackMutex);
    impl_->callback = std::move(callback);
}

Status WindowsCapture::setScreenEdge(const ScreenEdgeConfig &config)
{
    if (config.thickness < 0)
        return Status(StatusCode::InvalidArgument, "edge thickness must be >= 0");
    if (config.cornerSize < 0)
        return Status(StatusCode::InvalidArgument, "corner size must be >= 0");

    std::lock_guard<std::mutex> lock(impl_->configMutex);
    impl_->edgeConfig = config;
    return Status();
}

Status WindowsCapture::grab(const GrabOptions &options)
{
    const Status started = impl_->start();
    if (!started) {
        impl_->emitGrab(GrabState::Failed, started);
        return started;
    }

    const Status status = impl_->runOnCaptureThread(
        [impl = impl_.get(), options] { return impl->doGrab(options); });
    if (!status)
        impl_->emitGrab(GrabState::Failed, status);
    return status;
}

Status WindowsCapture::ungrab(int returnX, int returnY)
{
    if (!impl_->grabbed.load())
        return Status();
    return impl_->runOnCaptureThread([impl = impl_.get(), returnX, returnY] {
        return impl->doUngrab(returnX, returnY, GrabState::Ungrabbed, Status());
    });
}

bool WindowsCapture::isGrabbed() const
{
    return impl_->grabbed.load();
}

Status WindowsCapture::warpPointer(int x, int y)
{
    if (!impl_->thread.joinable() || impl_->threadId.load() == 0) {
        // Outside capture there is no warp sentinel to manage; a plain
        // SetCursorPos is the documented behaviour.
        if (SetCursorPos(x, y))
            return Status();
        return Status(StatusCode::Internal,
                      "SetCursorPos failed: " + win::lastErrorMessage());
    }
    return impl_->runOnCaptureThread([impl = impl_.get(), x, y] {
        return impl->doWarp(x, y, impl->grabbed.load());
    });
}

LockState WindowsCapture::lockState() const
{
    std::lock_guard<std::mutex> lock(impl_->stateMutex);
    return impl_->cachedLockState;
}

PointerState WindowsCapture::pointerState() const
{
    std::lock_guard<std::mutex> lock(impl_->stateMutex);
    return impl_->cachedPointerState;
}

void WindowsCapture::setGrabCallback(
    std::function<void(GrabState, const Status &)> callback)
{
    std::lock_guard<std::mutex> lock(impl_->grabCallbackMutex);
    impl_->grabCallback = std::move(callback);
}

Status WindowsCapture::Impl::start()
{
    std::lock_guard<std::mutex> startLock(startMutex);
    if (stopping.load())
        return Status(StatusCode::Conflict, "capture is stopping");
    if (thread.joinable()) {
        if (running.load())
            return Status();
        if (!workerExited.load() || thread.get_id() == std::this_thread::get_id()) {
            return Status(StatusCode::Disconnected,
                          "capture worker is shutting down");
        }
        thread.join();
    }

    stopThread = false;
    running = false;
    workerExited = false;
    threadId = 0;
    commandWindow = nullptr;
    grabbed = false;
    lastEdge = Edge::NoEdge;
    edgeSuppress = false;
    haveLastPoint = false;
    warpPending = false;
    cursorClipped = false;
    cursorHideSteps = 0;
    ioLockState = LockState();
    ioModifiers = 0;
    ioButtons = 0;
    downKeysyms.clear();
    {
        std::lock_guard<std::mutex> lock(commandMutex);
        commands.clear();
    }
    grabPressedKeys.clear();
    grabPressedButtons.clear();
    wheelAccumulatorY = 0;
    wheelAccumulatorX = 0;
    cachedLayout = nullptr;
    cachedGroup = 0;
    desktopFailures = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        cachedLockState = LockState();
        cachedPointerState = PointerState();
    }
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        ready = false;
        startStatus = Status(StatusCode::Internal, "capture worker did not start");
    }

    try {
        thread = std::thread([this] { threadMain(); });
    } catch (...) {
        return Status(StatusCode::Internal, "cannot start the capture thread");
    }

    std::unique_lock<std::mutex> lock(readyMutex);
    if (!readyCv.wait_for(lock, std::chrono::seconds(5), [this] { return ready; })) {
        stopThread = true;
        lock.unlock();

        const DWORD id = threadId;
        if (id)
            PostThreadMessageW(id, WM_QUIT, 0, 0);

        if (thread.joinable())
            thread.join();
        return Status(StatusCode::Disconnected, "capture worker startup timed out");
    }

    if (!startStatus) {
        const Status status = startStatus;
        lock.unlock();
        if (thread.joinable())
            thread.join();
        return status;
    }
    return Status();
}

void WindowsCapture::Impl::stop()
{
    std::thread worker;
    {
        std::lock_guard<std::mutex> lock(startMutex);
        if (!thread.joinable())
            return;

        stopThread = true;
        if (threadId)
            PostThreadMessageW(threadId, WM_QUIT, 0, 0);

        if (thread.get_id() == std::this_thread::get_id())
            return;

        stopping = true;
        worker = std::move(thread);
    }

    worker.join();
    {
        std::lock_guard<std::mutex> lock(startMutex);
        stopping = false;
    }
}

void WindowsCapture::Impl::finishStart(const Status &status)
{
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        startStatus = status;
        ready = true;
    }
    readyCv.notify_all();
}

bool WindowsCapture::Impl::onCaptureThread() const
{
    return threadId.load() != 0 && GetCurrentThreadId() == threadId.load();
}

Status WindowsCapture::Impl::runOnCaptureThread(std::function<Status()> fn)
{
    if (onCaptureThread()) {
        try {
            return fn();
        } catch (...) {
            return Status(StatusCode::Internal, "capture command threw an exception");
        }
    }

    const HWND window = commandWindow.load();
    if (!window || !thread.joinable())
        return Status(StatusCode::Disconnected, "capture is not started");

    auto state = std::make_shared<CommandState>();
    {
        std::lock_guard<std::mutex> lock(commandMutex);
        if (!running.load())
            return Status(StatusCode::Disconnected, "capture is not running");
        commands.push_back(Command{state, std::move(fn)});
    }

    if (!PostMessageW(window, kDrainCommandsMessage, 0, 0)) {
        failPendingCommands(Status(StatusCode::Disconnected,
                                   "cannot post the capture command"));
        return Status(StatusCode::Disconnected,
                      "cannot post the capture command");
    }

    std::unique_lock<std::mutex> lock(state->mutex);
    if (!state->cv.wait_for(lock, std::chrono::seconds(5),
                            [&state] { return state->done; })) {
        return Status(StatusCode::Disconnected, "capture command timed out");
    }
    return state->status;
}

void WindowsCapture::Impl::drainCommands()
{
    std::deque<Command> pending;
    {
        std::lock_guard<std::mutex> lock(commandMutex);
        pending.swap(commands);
    }

    for (Command &command : pending) {
        Status status(StatusCode::Internal, "capture command threw an exception");
        try {
            if (command.fn)
                status = command.fn();
        } catch (...) {
        }

        {
            std::lock_guard<std::mutex> lock(command.state->mutex);
            command.state->status = status;
            command.state->done = true;
        }
        command.state->cv.notify_all();
    }
}

void WindowsCapture::Impl::failPendingCommands(const Status &status)
{
    std::deque<Command> pending;
    {
        std::lock_guard<std::mutex> lock(commandMutex);
        pending.swap(commands);
    }

    for (Command &command : pending) {
        {
            std::lock_guard<std::mutex> lock(command.state->mutex);
            if (!command.state->done) {
                command.state->status = status;
                command.state->done = true;
            }
        }
        command.state->cv.notify_all();
    }
}

void WindowsCapture::Impl::threadMain()
{
    detail::setThreadName("dskm-capture");
    current = this;

    struct ExitGuard {
        Impl *self;
        ~ExitGuard() { self->workerExited = true; }
    } guard{this};

    static const wchar_t kClassName[] = L"DeskmeshCaptureWindow";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &Impl::commandWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        finishStart(Status(StatusCode::Internal,
                           "cannot register the capture window class: "
                               + win::lastErrorMessage()));
        current = nullptr;
        return;
    }

    HWND window = CreateWindowExW(0, kClassName, L"", 0, 0, 0, 0, 0,
                                  HWND_MESSAGE, nullptr, wc.hInstance, this);
    if (!window) {
        finishStart(Status(StatusCode::Internal,
                           "cannot create the capture command window: "
                               + win::lastErrorMessage()));
        current = nullptr;
        return;
    }
    commandWindow = window;

    // Low-level hooks run in the installing thread, so hMod may be NULL.
    keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, &Impl::keyboardProc, nullptr, 0);
    if (!keyboardHook) {
        const DWORD error = GetLastError();
        DestroyWindow(window);
        commandWindow = nullptr;
        finishStart(Status(error == ERROR_ACCESS_DENIED ? StatusCode::PermissionDenied
                                                        : StatusCode::Internal,
                           "cannot install the keyboard hook: " + win::lastErrorMessage(error)));
        current = nullptr;
        return;
    }

    mouseHook = SetWindowsHookExW(WH_MOUSE_LL, &Impl::mouseProc, nullptr, 0);
    if (!mouseHook) {
        const DWORD error = GetLastError();
        UnhookWindowsHookEx(keyboardHook);
        keyboardHook = nullptr;
        DestroyWindow(window);
        commandWindow = nullptr;
        finishStart(Status(error == ERROR_ACCESS_DENIED ? StatusCode::PermissionDenied
                                                        : StatusCode::Internal,
                           "cannot install the mouse hook: " + win::lastErrorMessage(error)));
        current = nullptr;
        return;
    }

    // Subscribe to raw mouse input for the duration of the capture. The hook
    // coordinates are warped back to the center while grabbed, but raw deltas
    // are not, so they are the only reliable relative motion source.
    RAWINPUTDEVICE rawInput{};
    rawInput.usUsagePage = 0x01;
    rawInput.usUsage = 0x02;
    rawInput.dwFlags = RIDEV_INPUTSINK;
    rawInput.hwndTarget = window;
    rawInputRegistered = RegisterRawInputDevices(&rawInput, 1, sizeof(rawInput));
    if (!rawInputRegistered) {
        logMessage(LogLevel::Warning,
                   "cannot register raw mouse input: " + win::lastErrorMessage());
    }

    // Seed the cached state so the first mouse event already carries the
    // modifiers/locks that were active before capture started.
    ioLockState = queryLockState(currentLayout());
    ioModifiers = currentModifiers();
    ioButtons = pointerButtonsMask();
    updateCachedLocks(ioLockState);
    POINT initialPoint{};
    if (GetCursorPos(&initialPoint)) {
        updateCachedPointer(initialPoint.x, initialPoint.y, ioButtons, false);
    }

    threadId = GetCurrentThreadId();
    running = true;
    finishStart(Status());

    MSG message{};
    while (!stopThread && GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    KillTimer(window, kGrabWatchdogTimer);
    {
        std::lock_guard<std::mutex> lock(commandMutex);
        running = false;
    }
    failPendingCommands(
        Status(StatusCode::Disconnected, "capture worker stopped"));
    if (grabbed.load())
        doUngrab(savedCursor.x, savedCursor.y, GrabState::Ungrabbed, Status());
    restoreCursor();

    if (mouseHook) {
        UnhookWindowsHookEx(mouseHook);
        mouseHook = nullptr;
    }
    if (keyboardHook) {
        UnhookWindowsHookEx(keyboardHook);
        keyboardHook = nullptr;
    }
    if (rawInputRegistered) {
        RAWINPUTDEVICE remove{};
        remove.usUsagePage = 0x01;
        remove.usUsage = 0x02;
        remove.dwFlags = RIDEV_REMOVE;
        remove.hwndTarget = nullptr;
        RegisterRawInputDevices(&remove, 1, sizeof(remove));
        rawInputRegistered = false;
    }

    DestroyWindow(window);
    commandWindow = nullptr;
    threadId = 0;
    running = false;
    current = nullptr;
}

LRESULT CALLBACK WindowsCapture::Impl::commandWndProc(HWND hwnd, UINT message,
                                                      WPARAM wParam, LPARAM lParam)
{
    auto *self = reinterpret_cast<Impl *>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message) {
    case WM_NCCREATE: {
        auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return TRUE;
    }
    case kDrainCommandsMessage:
        if (self)
            self->drainCommands();
        return 0;
    case WM_TIMER:
        if (self && wParam == kGrabWatchdogTimer)
            self->onWatchdog();
        return 0;
    case WM_INPUT:
        if (self)
            self->handleRawInput(reinterpret_cast<HRAWINPUT>(lParam));
        // DefWindowProc performs the cleanup required for WM_INPUT.
        return DefWindowProcW(hwnd, message, wParam, lParam);
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

LRESULT CALLBACK WindowsCapture::Impl::keyboardProc(int code, WPARAM wParam,
                                                    LPARAM lParam)
{
    auto *self = current;
    bool swallow = false;
    if (code == HC_ACTION && self) {
        auto *info = reinterpret_cast<KBDLLHOOKSTRUCT *>(lParam);
        const bool injected = (info->flags & LLKHF_INJECTED) != 0;
        if (!injected) {
            const bool wasGrabbed = self->grabbed.load();
            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)
                self->handleKey(*info, true);
            else if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP)
                self->handleKey(*info, false);
            swallow = wasGrabbed;
        }
    }
    if (swallow)
        return 1;
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK WindowsCapture::Impl::mouseProc(int code, WPARAM wParam,
                                                 LPARAM lParam)
{
    auto *self = current;
    bool swallow = false;
    if (code == HC_ACTION && self) {
        auto *info = reinterpret_cast<MSLLHOOKSTRUCT *>(lParam);
        const bool injected = (info->flags & LLMHF_INJECTED) != 0;
        if (!injected) {
            const bool wasGrabbed = self->grabbed.load();
            self->handleMouse(wParam, *info);
            swallow = wasGrabbed;
        }
    }
    if (swallow)
        return 1;
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

Status WindowsCapture::Impl::doGrab(const GrabOptions &options)
{
    if (grabbed.load())
        return Status();
    if (!commandWindow.load()) {
        return Status(StatusCode::Disconnected, "capture is not running");
    }

    Impl *expected = nullptr;
    if (!grabOwner.compare_exchange_strong(expected, this)) {
        return Status(StatusCode::Conflict,
                      "another capture object already owns the input grab");
    }

    POINT cursor{};
    if (!GetCursorPos(&cursor)) {
        grabOwner.store(nullptr);
        return Status(StatusCode::Internal, "cannot read the cursor position");
    }
    savedCursor = cursor;

    int cx = options.centerX;
    int cy = options.centerY;
    if (cx < 0 || cy < 0) {
        HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info)) {
            grabOwner.store(nullptr);
            return Status(StatusCode::Internal, "cannot query the monitor geometry");
        }
        cx = (info.rcMonitor.left + info.rcMonitor.right) / 2;
        cy = (info.rcMonitor.top + info.rcMonitor.bottom) / 2;
    }

    POINT center{cx, cy};
    HMONITOR monitor = MonitorFromPoint(center, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) {
        grabOwner.store(nullptr);
        return Status(StatusCode::Internal, "cannot query the monitor geometry");
    }
    cx = static_cast<int>(std::clamp<LONG>(
        static_cast<LONG>(cx), info.rcMonitor.left, info.rcMonitor.right - 1));
    cy = static_cast<int>(std::clamp<LONG>(
        static_cast<LONG>(cy), info.rcMonitor.top, info.rcMonitor.bottom - 1));
    if (info.rcMonitor.right <= info.rcMonitor.left
        || info.rcMonitor.bottom <= info.rcMonitor.top) {
        grabOwner.store(nullptr);
        return Status(StatusCode::Internal, "monitor geometry is empty");
    }

    centerX = cx;
    centerY = cy;
    lastEdge = Edge::NoEdge;
    edgeSuppress = false;
    grabbed = true;
    seedGrabInputState();

    if (!ClipCursor(&info.rcMonitor)) {
        grabbed = false;
        grabOwner.store(nullptr);
        return Status(StatusCode::Internal,
                      "ClipCursor failed: " + win::lastErrorMessage());
    }
    cursorClipped = true;

    if (options.hideCursor) {
        // Put a 1x1 topmost window under the pointer so the cursor belongs to
        // this thread; ShowCursor's display counter is per thread, so hiding
        // from here otherwise has no effect on the window that owns the cursor.
        static const wchar_t kCursorHiderClass[] = L"DeskmeshCursorHider";
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = cursorHiderProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = kCursorHiderClass;
        RegisterClassW(&windowClass);
        cursorHider = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                    kCursorHiderClass, L"", WS_POPUP, cx, cy, 1, 1,
                                    nullptr, nullptr, windowClass.hInstance, nullptr);
        if (cursorHider) {
            ShowWindow(cursorHider, SW_SHOWNOACTIVATE);
            if (HCURSOR blank = blankCursor()) {
                SetCursor(blank);
                // SetCursorPos does not always deliver WM_SETCURSOR, so run
                // the normal cursor-resolution path explicitly.
                SendMessageW(cursorHider, WM_SETCURSOR,
                             reinterpret_cast<WPARAM>(cursorHider),
                             MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
            }
        } else {
            logMessage(LogLevel::Warning,
                       "cannot create the cursor hider window: " + win::lastErrorMessage());
        }

        int calls = 0;
        int result = 0;
        do {
            result = ShowCursor(FALSE);
            ++calls;
        } while (result >= 0);
        cursorHideSteps = calls;

        // The cursor shape is owned by the foreground thread's input queue.
        // Attach to it briefly so the blank cursor applies there too; the next
        // WM_SETCURSOR after ungrab restores the normal shape.
        if (HCURSOR blank = blankCursor()) {
            HWND foreground = GetForegroundWindow();
            const DWORD foregroundThread = foreground
                    ? GetWindowThreadProcessId(foreground, nullptr)
                    : 0;
            const DWORD thisThread = GetCurrentThreadId();
            if (foregroundThread && foregroundThread != thisThread
                && AttachThreadInput(thisThread, foregroundThread, TRUE)) {
                SetCursor(blank);
                AttachThreadInput(thisThread, foregroundThread, FALSE);
            }
        }
    }

    warpPending = true;
    warpTarget = center;
    lastPoint = center;
    haveLastPoint = true;
    lastMotionAt = std::chrono::steady_clock::now();
    desktopFailures = 0;
    if (!SetCursorPos(cx, cy)) {
        grabbed = false;
        restoreCursor();
        grabOwner.store(nullptr);
        return Status(StatusCode::Internal,
                      "SetCursorPos failed: " + win::lastErrorMessage());
    }

    ioLockState = queryLockState(currentLayout());
    ioModifiers = currentModifiers();
    ioButtons = pointerButtonsMask();
    updateCachedLocks(ioLockState);
    updateCachedPointer(cx, cy, ioButtons, true);

    if (!SetTimer(commandWindow.load(), kGrabWatchdogTimer, 500, nullptr)) {
        logMessage(LogLevel::Warning, "cannot start the grab watchdog timer");
    }

    emitGrab(GrabState::Grabbed, Status());
    return Status();
}

Status WindowsCapture::Impl::doUngrab(int returnX, int returnY, GrabState state,
                                      const Status &status)
{
    if (!grabbed.load())
        return Status();

    grabbed = false;
    KillTimer(commandWindow.load(), kGrabWatchdogTimer);
    releaseGrabInput();
    if (cursorHider) {
        DestroyWindow(cursorHider);
        cursorHider = nullptr;
    }
    restoreCursor();

    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw > 0 && vh > 0) {
        returnX = std::clamp(returnX, vx, vx + vw - 1);
        returnY = std::clamp(returnY, vy, vy + vh - 1);
    }

    warpPending = true;
    warpTarget = POINT{returnX, returnY};
    lastPoint = warpTarget;
    haveLastPoint = true;
    SetCursorPos(returnX, returnY);

    lastEdge = Edge::NoEdge;
    edgeSuppress = true;
    ioLockState = queryLockState(currentLayout());
    ioModifiers = currentModifiers();
    ioButtons = pointerButtonsMask();
    updateCachedLocks(ioLockState);
    updateCachedPointer(returnX, returnY, ioButtons, false);
    grabOwner.store(nullptr);
    emitGrab(state, status);
    return Status();
}

Status WindowsCapture::Impl::doWarp(int x, int y, bool suppress)
{
    if (!SetCursorPos(x, y))
        return Status(StatusCode::Internal,
                      "SetCursorPos failed: " + win::lastErrorMessage());

    if (suppress) {
        warpPending = true;
        warpTarget = POINT{x, y};
    } else {
        warpPending = false;
    }
    lastPoint = POINT{x, y};
    haveLastPoint = true;
    updateCachedPointer(x, y, ioButtons, grabbed.load());
    return Status();
}

void WindowsCapture::Impl::restoreCursor()
{
    while (cursorHideSteps > 0) {
        ShowCursor(TRUE);
        --cursorHideSteps;
    }
    if (cursorClipped) {
        ClipCursor(nullptr);
        cursorClipped = false;
    }
}

void WindowsCapture::Impl::seedGrabInputState()
{
    grabPressedKeys.clear();
    grabPressedButtons.clear();

    for (int vk = 1; vk < 255; ++vk) {
        if (vk >= VK_LBUTTON && vk <= VK_XBUTTON2)
            continue;
        if ((GetAsyncKeyState(vk) & 0x8000) != 0)
            grabPressedKeys.insert(packedKey(static_cast<UINT>(vk),
                                             isExtendedVirtualKey(static_cast<UINT>(vk))));
    }

    auto addButton = [this](int vk, int button) {
        if ((GetAsyncKeyState(vk) & 0x8000) != 0)
            grabPressedButtons.insert(button);
    };
    addButton(VK_LBUTTON, 1);
    addButton(VK_MBUTTON, 2);
    addButton(VK_RBUTTON, 3);
    addButton(VK_XBUTTON1, 8);
    addButton(VK_XBUTTON2, 9);
}

void WindowsCapture::Impl::releaseGrabInput()
{
    std::vector<INPUT> inputs;
    for (const uint32_t packed : grabPressedKeys) {
        const UINT vk = packed & 0xffffu;
        const bool extended = (packed & 0x10000u) != 0;
        INPUT input{};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = static_cast<WORD>(vk);
        input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
        input.ki.dwFlags = KEYEVENTF_KEYUP;
        if (extended)
            input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        inputs.push_back(input);
    }

    for (const int buttonNumber : grabPressedButtons) {
        DWORD downFlag = 0;
        DWORD upFlag = 0;
        DWORD mouseData = 0;
        if (!mouseButtonFlags(buttonNumber, &downFlag, &upFlag, &mouseData))
            continue;
        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = upFlag;
        input.mi.mouseData = mouseData;
        inputs.push_back(input);
    }

    if (!inputs.empty()) {
        const UINT sent = SendInput(static_cast<UINT>(inputs.size()), inputs.data(),
                                    sizeof(INPUT));
        if (sent != inputs.size()) {
            logMessage(LogLevel::Warning,
                       "cannot release grabbed input: " + win::lastErrorMessage());
        }
    }

    grabPressedKeys.clear();
    grabPressedButtons.clear();
}

void WindowsCapture::Impl::onWatchdog()
{
    if (!grabbed.load()) {
        KillTimer(commandWindow.load(), kGrabWatchdogTimer);
        return;
    }

    if (!inputDesktopIsDefault()) {
        ++desktopFailures;
        if (desktopFailures >= 2) {
            doUngrab(savedCursor.x, savedCursor.y, GrabState::Lost,
                     Status(StatusCode::PermissionDenied,
                            "the input desktop changed (secure desktop or session switch)"));
            return;
        }
    } else {
        desktopFailures = 0;
    }

    POINT point{};
    if (GetCursorPos(&point)) {
        const auto now = std::chrono::steady_clock::now();
        const bool farFromCenter = std::abs(point.x - centerX) > 64
            || std::abs(point.y - centerY) > 64;
        if (farFromCenter
            && now - lastMotionAt > std::chrono::milliseconds(1000)) {
            doUngrab(savedCursor.x, savedCursor.y, GrabState::Lost,
                     Status(StatusCode::Internal,
                            "low-level mouse events stopped; the grab was lost"));
        }
    }
}

bool WindowsCapture::Impl::inputDesktopIsDefault()
{
    HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop)
        return false;

    wchar_t name[256] = {};
    DWORD needed = 0;
    const BOOL ok = GetUserObjectInformationW(
        desktop, UOI_NAME, name, sizeof(name), &needed);
    CloseDesktop(desktop);
    if (!ok)
        return false;
    return _wcsicmp(name, L"Default") == 0;
}

uint32_t WindowsCapture::Impl::pointerButtonsMask() const
{
    uint32_t mask = 0;
    auto add = [&mask](int vk, int button) {
        if ((GetAsyncKeyState(vk) & 0x8000) != 0)
            mask |= 1u << (button - 1);
    };
    add(VK_LBUTTON, 1);
    add(VK_MBUTTON, 2);
    add(VK_RBUTTON, 3);
    add(VK_XBUTTON1, 8);
    add(VK_XBUTTON2, 9);
    for (const int buttonNumber : grabPressedButtons) {
        if (buttonNumber > 0 && buttonNumber <= 32)
            mask |= 1u << (buttonNumber - 1);
    }
    return mask;
}

void WindowsCapture::Impl::updateCachedPointer(int x, int y, uint32_t buttons,
                                                bool isGrabbed)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    cachedPointerState.x = x;
    cachedPointerState.y = y;
    cachedPointerState.buttons = buttons;
    cachedPointerState.grabbed = isGrabbed;
}

void WindowsCapture::Impl::updateCachedLocks(const LockState &state)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    cachedLockState = state;
}

bool WindowsCapture::Impl::isCharacterKey(UINT vk)
{
    if (vk >= 'A' && vk <= 'Z')
        return true;
    if (vk >= '0' && vk <= '9')
        return true;
    // Keypad keys are reported as KP_* keysyms (matching X11), so they are
    // deliberately not translated through ToUnicodeEx.
    switch (vk) {
    case VK_SPACE:
    case VK_OEM_1:
    case VK_OEM_PLUS:
    case VK_OEM_COMMA:
    case VK_OEM_MINUS:
    case VK_OEM_PERIOD:
    case VK_OEM_2:
    case VK_OEM_3:
    case VK_OEM_4:
    case VK_OEM_5:
    case VK_OEM_6:
    case VK_OEM_7:
    case VK_OEM_8:
    case VK_OEM_102:
    case kVkAbntC1:
    case kVkAbntC2:
        return true;
    default:
        return false;
    }
}

void WindowsCapture::Impl::flushDeadKey(HKL layout)
{
    // ToUnicodeEx maintains a dead-key state in this thread's keyboard layout
    // state. Consume it with a space so a pending accent cannot be composed
    // into the next captured key. Other threads (including the foreground
    // application) have their own state.
    BYTE state[256] = {};
    wchar_t buffer[8] = {};
    const UINT scan = static_cast<UINT>(MapVirtualKeyW(VK_SPACE, MAPVK_VK_TO_VSC));
    for (int attempt = 0; attempt < 4; ++attempt) {
        const int length = ToUnicodeEx(VK_SPACE, scan, state, buffer,
                                       static_cast<int>(sizeof(buffer) / sizeof(buffer[0])),
                                       0, layout);
        if (length >= 0)
            break;
    }
}

uint32_t WindowsCapture::Impl::computeKeysym(const KBDLLHOOKSTRUCT &info,
                                             HKL layout)
{
    const UINT vk = info.vkCode;
    const bool extended = (info.flags & LLKHF_EXTENDED) != 0;

    if (isCharacterKey(vk)) {
        // Level 0 only: Shift, Control, Alt, AltGr and CapsLock are cleared.
        // Their state is carried in InputEvent::modifiers/lockState instead.
        BYTE state[256] = {};
        wchar_t buffer[8] = {};

        const int length = ToUnicodeEx(
            vk, info.scanCode, state, buffer,
            static_cast<int>(sizeof(buffer) / sizeof(buffer[0])), 0, layout);
        if (length > 0) {
            const uint32_t codePoint = win::codePointFromUtf16(
                buffer, static_cast<size_t>(length));
            const uint32_t keysym = keysym::fromCodePoint(codePoint);
            if (keysym != 0)
                return keysym;
        } else if (length < 0) {
            // Dead key: report the accent character itself, then clear the
            // thread-local dead-key state so the next key is independent.
            const uint32_t codePoint = buffer[0] != 0
                ? win::codePointFromUtf16(buffer, 1)
                : 0;
            flushDeadKey(layout);
            if (codePoint != 0) {
                const uint32_t keysym = keysym::fromCodePoint(codePoint);
                if (keysym != 0)
                    return keysym;
            }
        }
    }

    return win::vkToKeysym(static_cast<uint16_t>(vk), extended);
}

uint32_t WindowsCapture::Impl::currentModifiers() const
{
    auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };

    uint32_t modifiers = 0;
    if (down(VK_LSHIFT) || down(VK_RSHIFT) || down(VK_SHIFT))
        modifiers |= ModifierShift;
    if (down(VK_LCONTROL) || down(VK_RCONTROL))
        modifiers |= ModifierControl;

    const bool altLeft = down(VK_LMENU);
    const bool altRight = down(VK_RMENU);
    if (altLeft)
        modifiers |= ModifierAlt;
    if (altRight)
        modifiers |= ModifierAltGr;
    if (!altLeft && !altRight && down(VK_MENU))
        modifiers |= ModifierAlt;

    if (down(VK_LWIN) || down(VK_RWIN))
        modifiers |= ModifierSuper;
    return modifiers;
}

void WindowsCapture::Impl::applyModifierCorrection(uint32_t keysym, bool pressed,
                                                    uint32_t *modifiers)
{
    const uint32_t bit = win::modifierBitForKeysym(keysym);
    if (bit == 0)
        return;
    if (pressed)
        *modifiers |= bit;
    else
        *modifiers &= ~bit;
}

HKL WindowsCapture::Impl::currentLayout() const
{
    const HWND foreground = GetForegroundWindow();
    if (foreground) {
        const DWORD layoutThreadId = GetWindowThreadProcessId(foreground, nullptr);
        const HKL layout = GetKeyboardLayout(layoutThreadId);
        if (layout)
            return layout;
    }
    return GetKeyboardLayout(0);
}

uint32_t WindowsCapture::Impl::groupForLayout(HKL layout)
{
    if (!layout)
        return 0;
    if (layout == cachedLayout)
        return cachedGroup;

    uint32_t group = 0;
    const int count = GetKeyboardLayoutList(0, nullptr);
    if (count > 0) {
        std::vector<HKL> layouts(static_cast<size_t>(count));
        const int loaded = GetKeyboardLayoutList(count, layouts.data());
        for (int index = 0; index < loaded; ++index) {
            if (layouts[static_cast<size_t>(index)] == layout) {
                group = static_cast<uint32_t>(index);
                break;
            }
        }
    }

    cachedLayout = layout;
    cachedGroup = group;
    return group;
}

LockState WindowsCapture::Impl::queryLockState(HKL layout)
{
    LockState state;
    state.capsLock = (GetKeyState(VK_CAPITAL) & 1) != 0;
    state.numLock = (GetKeyState(VK_NUMLOCK) & 1) != 0;
    state.scrollLock = (GetKeyState(VK_SCROLL) & 1) != 0;
    state.group = groupForLayout(layout);
    return state;
}

void WindowsCapture::Impl::handleKey(const KBDLLHOOKSTRUCT &info, bool pressed)
{
    const uint32_t cacheKey = static_cast<uint32_t>(info.vkCode)
        | (static_cast<uint32_t>(info.scanCode) << 16);
    const bool wasDown = downKeysyms.find(cacheKey) != downKeysyms.end();
    const bool isRepeat = pressed && wasDown;
    const bool extended = (info.flags & LLKHF_EXTENDED) != 0;
    const HKL layout = currentLayout();

    uint32_t keysym = 0;
    if (pressed) {
        keysym = computeKeysym(info, layout);
        downKeysyms[cacheKey] = keysym;
    } else {
        const auto found = downKeysyms.find(cacheKey);
        if (found != downKeysyms.end()) {
            keysym = found->second;
            downKeysyms.erase(found);
        } else {
            keysym = computeKeysym(info, layout);
        }
    }

    if (grabbed.load()) {
        const uint32_t packed = packedKey(info.vkCode, extended);
        if (pressed)
            grabPressedKeys.insert(packed);
        else
            grabPressedKeys.erase(packed);
    }

    ioLockState = queryLockState(layout);
    updateCachedLocks(ioLockState);

    if (keysym == 0) {
        if (pressed)
            logMessage(LogLevel::Warning,
                       "dropping key event for VK " + std::to_string(info.vkCode)
                           + " without a base keysym");
        return;
    }

    ioModifiers = currentModifiers();
    applyModifierCorrection(keysym, pressed, &ioModifiers);

    InputEvent event;
    event.type = pressed ? InputEvent::Type::KeyPress : InputEvent::Type::KeyRelease;
    event.keysym = keysym;
    event.modifiers = ioModifiers;
    event.lockState = ioLockState;
    event.isRepeat = isRepeat;
    event.timestampUs = static_cast<uint64_t>(info.time) * 1000;

    POINT point{};
    if (GetCursorPos(&point)) {
        event.x = point.x;
        event.y = point.y;
        updateCachedPointer(point.x, point.y, ioButtons, grabbed.load());
    }

    emit(event);
}

void WindowsCapture::Impl::handleMouse(WPARAM message, const MSLLHOOKSTRUCT &info)
{
    const uint64_t timestampUs = static_cast<uint64_t>(info.time) * 1000;

    switch (message) {
    case WM_MOUSEMOVE:
        handleMotion(info);
        break;
    case WM_LBUTTONDOWN:
        handleButton(1, true, info.pt, timestampUs);
        break;
    case WM_LBUTTONUP:
        handleButton(1, false, info.pt, timestampUs);
        break;
    case WM_RBUTTONDOWN:
        handleButton(3, true, info.pt, timestampUs);
        break;
    case WM_RBUTTONUP:
        handleButton(3, false, info.pt, timestampUs);
        break;
    case WM_MBUTTONDOWN:
        handleButton(2, true, info.pt, timestampUs);
        break;
    case WM_MBUTTONUP:
        handleButton(2, false, info.pt, timestampUs);
        break;
    case WM_XBUTTONDOWN: {
        const int button = HIWORD(info.mouseData) == XBUTTON1 ? 8 : 9;
        handleButton(button, true, info.pt, timestampUs);
        break;
    }
    case WM_XBUTTONUP: {
        const int button = HIWORD(info.mouseData) == XBUTTON1 ? 8 : 9;
        handleButton(button, false, info.pt, timestampUs);
        break;
    }
    case WM_MOUSEWHEEL: {
        const int delta = static_cast<short>(HIWORD(info.mouseData));
        handleWheel(false, delta, info.pt, timestampUs);
        break;
    }
    case WM_MOUSEHWHEEL: {
        const int delta = static_cast<short>(HIWORD(info.mouseData));
        handleWheel(true, delta, info.pt, timestampUs);
        break;
    }
    default:
        break;
    }
}

void WindowsCapture::Impl::handleMotion(const MSLLHOOKSTRUCT &info)
{
    const bool isGrabbed = grabbed.load();

    if (warpPending) {
        if (info.pt.x == warpTarget.x && info.pt.y == warpTarget.y) {
            warpPending = false;
            lastPoint = info.pt;
            return;
        }
        warpPending = false;
    }

    int deltaX = 0;
    int deltaY = 0;
    if (haveLastPoint) {
        deltaX = info.pt.x - lastPoint.x;
        deltaY = info.pt.y - lastPoint.y;
    }
    lastPoint = info.pt;
    haveLastPoint = true;
    lastMotionAt = std::chrono::steady_clock::now();

    InputEvent event;
    event.type = InputEvent::Type::PointerMotion;
    event.x = info.pt.x;
    event.y = info.pt.y;
    event.deltaX = deltaX;
    event.deltaY = deltaY;
    event.modifiers = ioModifiers;
    event.lockState = ioLockState;
    event.timestampUs = static_cast<uint64_t>(info.time) * 1000;

    if (isGrabbed) {
        bool recentered = false;
        if (std::abs(info.pt.x - centerX) > kCenterTolerance
            || std::abs(info.pt.y - centerY) > kCenterTolerance) {
            warpPending = true;
            warpTarget = POINT{centerX, centerY};
            SetCursorPos(centerX, centerY);
            lastPoint = warpTarget;
            recentered = true;
        }
        updateCachedPointer(recentered ? centerX : info.pt.x,
                            recentered ? centerY : info.pt.y,
                            ioButtons, true);
        // The pointer delta is delivered from raw input. The hook position is
        // warped back to the center, so differences between hook positions are
        // not the real movement and used to make the remote cursor jump.
        return;
    }

    updateCachedPointer(info.pt.x, info.pt.y, ioButtons, false);
    emit(event);
    checkEdges(info.pt.x, info.pt.y, event.timestampUs);
}

void WindowsCapture::Impl::handleRawInput(HRAWINPUT handle)
{
    if (!handle || !grabbed.load())
        return;

    UINT size = 0;
    if (GetRawInputData(handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0
        || size == 0 || size > sizeof(RAWINPUT)) {
        return;
    }

    RAWINPUT raw{};
    if (GetRawInputData(handle, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) != size)
        return;
    if (raw.header.dwType != RIM_TYPEMOUSE)
        return;

    const RAWMOUSE &mouse = raw.data.mouse;
    int deltaX = 0;
    int deltaY = 0;
    if ((mouse.usFlags & MOUSE_MOVE_ABSOLUTE) != 0) {
        // Tablets and remote sessions report absolute positions. Emit their
        // difference and keep the first sample as the reference.
        if (rawAbsoluteValid) {
            deltaX = mouse.lLastX - rawLastAbsolute.x;
            deltaY = mouse.lLastY - rawLastAbsolute.y;
        }
        rawLastAbsolute = POINT{ mouse.lLastX, mouse.lLastY };
        rawAbsoluteValid = true;
    } else {
        rawAbsoluteValid = false;
        deltaX = mouse.lLastX;
        deltaY = mouse.lLastY;
    }
    if (deltaX == 0 && deltaY == 0)
        return;

    InputEvent event;
    event.type = InputEvent::Type::PointerMotion;
    POINT point{};
    if (GetCursorPos(&point)) {
        event.x = point.x;
        event.y = point.y;
    }
    event.deltaX = deltaX;
    event.deltaY = deltaY;
    event.modifiers = ioModifiers;
    event.lockState = ioLockState;
    event.timestampUs = static_cast<uint64_t>(GetTickCount64()) * 1000;
    emit(event);
}

void WindowsCapture::Impl::handleWheel(bool horizontal, int delta,
                                       const POINT &point, uint64_t timestampUs)
{
    int *accumulator = horizontal ? &wheelAccumulatorX : &wheelAccumulatorY;
    *accumulator += delta;

    const int detents = *accumulator / WHEEL_DELTA;
    if (detents == 0)
        return;
    *accumulator -= detents * WHEEL_DELTA;

    ioLockState = queryLockState(currentLayout());
    updateCachedLocks(ioLockState);

    InputEvent event;
    event.type = InputEvent::Type::Wheel;
    event.x = point.x;
    event.y = point.y;
    if (horizontal)
        event.deltaX = detents;
    else
        event.deltaY = detents;
    event.modifiers = ioModifiers;
    event.lockState = ioLockState;
    event.timestampUs = timestampUs;
    updateCachedPointer(point.x, point.y, ioButtons, grabbed.load());
    emit(event);
}

void WindowsCapture::Impl::handleButton(int button, bool pressed, const POINT &point,
                                        uint64_t timestampUs)
{
    if (grabbed.load()) {
        if (pressed)
            grabPressedButtons.insert(button);
        else
            grabPressedButtons.erase(button);
    }

    if (pressed)
        ioButtons |= 1u << (button - 1);
    else
        ioButtons &= ~(1u << (button - 1));

    ioLockState = queryLockState(currentLayout());
    updateCachedLocks(ioLockState);

    InputEvent event;
    event.type = pressed ? InputEvent::Type::ButtonPress
                         : InputEvent::Type::ButtonRelease;
    event.button = button;
    event.x = point.x;
    event.y = point.y;
    event.modifiers = ioModifiers;
    event.lockState = ioLockState;
    event.timestampUs = timestampUs;
    updateCachedPointer(point.x, point.y, ioButtons, grabbed.load());
    emit(event);
}

void WindowsCapture::Impl::checkEdges(int x, int y, uint64_t timestampUs)
{
    if (grabbed.load())
        return;

    ScreenEdgeConfig config;
    {
        std::lock_guard<std::mutex> lock(configMutex);
        config = edgeConfig;
    }

    if (!config.left && !config.right && !config.top && !config.bottom) {
        lastEdge = Edge::NoEdge;
        edgeSuppress = false;
        return;
    }

    const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    const int originX = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int originY = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int thickness = config.thickness > 0 ? config.thickness : 1;

    if (edgeSuppress) {
        const int margin = thickness + kEdgeSuppressMargin;
        const bool clearlyOutside = x >= originX + margin
            && x < originX + width - margin
            && y >= originY + margin
            && y < originY + height - margin;
        if (!clearlyOutside)
            return;
        edgeSuppress = false;
    }

    const bool cornerExcludedHorizontal = config.cornerSize > 0
        && (y < originY + config.cornerSize || y >= originY + height - config.cornerSize);
    const bool cornerExcludedVertical = config.cornerSize > 0
        && (x < originX + config.cornerSize || x >= originX + width - config.cornerSize);

    Edge edge = Edge::NoEdge;
    if (config.left && x < originX + thickness && !cornerExcludedHorizontal)
        edge = Edge::LeftEdge;
    else if (config.right && x >= originX + width - thickness && !cornerExcludedHorizontal)
        edge = Edge::RightEdge;
    else if (config.top && y < originY + thickness && !cornerExcludedVertical)
        edge = Edge::TopEdge;
    else if (config.bottom && y >= originY + height - thickness && !cornerExcludedVertical)
        edge = Edge::BottomEdge;

    if (edge == lastEdge)
        return;

    lastEdge = edge;
    if (edge == Edge::NoEdge)
        return;

    InputEvent event;
    event.type = InputEvent::Type::ScreenEdge;
    event.x = x;
    event.y = y;
    event.modifiers = ioModifiers;
    event.lockState = ioLockState;
    event.timestampUs = timestampUs;
    emit(event);
}

void WindowsCapture::Impl::emit(const InputEvent &event)
{
    std::function<void(const InputEvent &)> currentCallback;
    {
        std::lock_guard<std::mutex> lock(callbackMutex);
        currentCallback = callback;
    }
    if (!currentCallback)
        return;

    try {
        currentCallback(event);
    } catch (...) {
        logMessage(LogLevel::Error, "input capture callback threw an exception");
    }
}

void WindowsCapture::Impl::emitGrab(GrabState state, const Status &status)
{
    std::function<void(GrabState, const Status &)> currentCallback;
    {
        std::lock_guard<std::mutex> lock(grabCallbackMutex);
        currentCallback = grabCallback;
    }
    if (!currentCallback)
        return;

    try {
        currentCallback(state, status);
    } catch (...) {
        logMessage(LogLevel::Error, "grab callback threw an exception");
    }
}

} // namespace

namespace win {

std::unique_ptr<IInputCapture> createCapture()
{
    return std::make_unique<WindowsCapture>();
}

} // namespace win
} // namespace deskmesh
