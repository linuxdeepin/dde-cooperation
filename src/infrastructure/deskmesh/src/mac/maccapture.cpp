// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <ApplicationServices/ApplicationServices.h>
#include <Carbon/Carbon.h>

#include "common/keysym.h"
#include "common/util.h"
#include "deskmesh/input.h"
#include "deskmesh/log.h"
#include "mac_keymap.h"
#include "macbackend.h"
#include "macsynthetic.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

#include <utility>

namespace deskmesh {
namespace {

bool hasListenAccess()
{
#if defined(__MAC_10_15) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 101500
    if (__builtin_available(macOS 10.15, *))
        return CGPreflightListenEventAccess();
#endif
    return true;
}

bool hasPostAccess()
{
#if defined(__MAC_10_15) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 101500
    if (__builtin_available(macOS 10.15, *))
        return CGPreflightPostEventAccess();
#endif
    return AXIsProcessTrusted();
}

// X11 special keysyms and XF86 keysyms are reported verbatim by the keycode
// table. Everything else is a physical key whose level-0 character comes from
// the active keyboard layout.
bool isSpecialKeysym(uint32_t keysym)
{
    return keysym >= 0xff00u || (keysym & 0xffff0000u) == 0x10080000u;
}

int buttonForQuartz(int64_t quartzButton)
{
    switch (quartzButton) {
    case 0: return 1;  // left
    case 1: return 3;  // right
    case 2: return 2;  // middle
    case 3: return 8;  // back
    case 4: return 9;  // forward
    default:
        // Quartz numbers extra buttons 5,6,...; keep them clear of the
        // X11 wheel buttons 4..7.
        if (quartzButton >= 5 && quartzButton < 27)
            return static_cast<int>(quartzButton) + 5;
        return 0;
    }
}

int quartzForButton(int button)
{
    switch (button) {
    case 1: return 0;
    case 3: return 1;
    case 2: return 2;
    case 8: return 3;
    case 9: return 4;
    default:
        if (button >= 10 && button < 32)
            return button - 5;
        return -1;
    }
}

uint32_t buttonBit(int button)
{
    if (button <= 0 || button > 32)
        return 0;
    return 1u << (button - 1);
}

CGEventType mouseDownType(int button)
{
    switch (button) {
    case 1: return kCGEventLeftMouseDown;
    case 3: return kCGEventRightMouseDown;
    default: return kCGEventOtherMouseDown;
    }
}

CGEventType mouseUpType(int button)
{
    switch (button) {
    case 1: return kCGEventLeftMouseUp;
    case 3: return kCGEventRightMouseUp;
    default: return kCGEventOtherMouseUp;
    }
}

class MacCapture final : public IInputCapture, public IInputGrabber {
public:
    MacCapture();
    ~MacCapture() override;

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

struct MacCapture::Impl {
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

    Impl();
    ~Impl();

    std::atomic<bool> stopThread{false};
    std::atomic<bool> running{false};
    std::atomic<bool> workerExited{false};
    std::atomic<bool> stopping{false};
    std::atomic<bool> grabbed{false};

    std::thread thread;
    std::mutex startMutex;

    std::mutex loopMutex;
    CFMachPortRef tap = nullptr;
    CFRunLoopSourceRef source = nullptr;
    CFRunLoopSourceRef commandSource = nullptr;
    CFRunLoopRef loop = nullptr;
    bool activeTapMode = false;

    std::mutex readyMutex;
    std::condition_variable readyCv;
    bool ready = false;
    Status startStatus{StatusCode::Internal, "capture worker did not start"};

    std::mutex callbackMutex;
    std::function<void(const InputEvent &)> callback;

    std::mutex grabCallbackMutex;
    std::function<void(GrabState, const Status &)> grabCallback;

    std::mutex commandMutex;
    std::deque<Command> commands;

    std::mutex configMutex;
    ScreenEdgeConfig edgeConfig;

    // Input state. Only the capture thread mutates these; the atomics are
    // read by lockState()/pointerState() from any thread.
    std::map<uint16_t, uint32_t> downKeysyms;
    std::set<uint16_t> pressedKeycodes;
    std::set<int> pressedButtons;
    uint32_t buttonsMask = 0;
    bool leftOptionDown = false;
    bool rightOptionDown = false;
    std::atomic<bool> capsLock{false};
    std::atomic<uint32_t> groupIndex{0};
    std::atomic<int32_t> pointerX{0};
    std::atomic<int32_t> pointerY{0};
    std::atomic<uint32_t> cachedButtons{0};

    double scrollRemainderX = 0.0;
    double scrollRemainderY = 0.0;

    std::chrono::steady_clock::time_point lastBoundsUpdate;
    CGRect cachedBounds{};
    bool haveCachedBounds = false;

    enum class Edge { NoEdge, LeftEdge, RightEdge, TopEdge, BottomEdge };
    Edge lastEdge = Edge::NoEdge;
    bool edgeSuppress = false;

    // Grab state.
    int centerX = 0;
    int centerY = 0;
    CGPoint savedCursor{0, 0};
    std::vector<CGDirectDisplayID> hiddenDisplays;
    bool mouseAssociated = true;
    bool warpPending = false;
    CGPoint warpTarget{0, 0};
    std::chrono::steady_clock::time_point warpPendingUntil{};
    int tapDisableCount = 0;

    // Layout state (TIS/UCKeyTranslate). Used only on the capture thread.
    CGEventSourceRef eventSource = nullptr;
    TISInputSourceRef layoutSource = nullptr;
    CFDataRef layoutData = nullptr;
    UInt32 keyboardType = 0;
    std::chrono::steady_clock::time_point layoutCheckedAt{};

    static thread_local Impl *currentImpl;
    static std::atomic<Impl *> grabOwner;

    Status start();
    void stop();
    void wakeLoop();
    void threadMain();
    void finishStart(const Status &status);

    void drainCommands();
    Status runOnCaptureThread(std::function<Status()> fn);
    void failPendingCommands(const Status &status);
    static void commandSourcePerform(void *info);

    void handleEvent(CGEventType type, CGEventRef event);
    void handleKey(CGEventRef event, bool pressed);
    void handleFlagsChanged(CGEventRef event);
    void handleMouse(CGEventType type, CGEventRef event);
    void handleScroll(CGEventRef event);
    void handleTapDisabled(CGEventType type);
    bool isInjectedEvent(CGEventRef event) const;

    void emit(const InputEvent &event);
    void emitGrab(GrabState state, const Status &status);

    Status doGrab(const GrabOptions &options);
    Status doUngrab(int returnX, int returnY, GrabState state,
                    const Status &status);
    Status doWarp(int x, int y, bool suppress);
    void seedGrabInputState();
    void releaseGrabInput();

    void hideCursorOnDisplays();
    void showCursorOnDisplays();
    CGDirectDisplayID displayAt(CGPoint point) const;

    void refreshLayout(bool force);
    uint32_t computeGroupIndex(TISInputSourceRef source) const;
    uint32_t baseKeysym(uint16_t keycode);
    uint32_t keysymForKeycode(uint16_t keycode);
    uint32_t currentModifiers(CGEventFlags flags) const;
    LockState currentLockState(CGEventFlags flags) const;
    void updateLockState(CGEventFlags flags);
    void updatePointer(int x, int y, uint32_t buttons);
    void updatePointerForEvent(int x, int y);

    CGRect virtualDesktopBounds();
    void checkEdges(int x, int y, uint64_t timestampUs);

    static CGEventRef tapCallback(CGEventTapProxy proxy, CGEventType type,
                                  CGEventRef event, void *refcon);
};

thread_local MacCapture::Impl *MacCapture::Impl::currentImpl = nullptr;
std::atomic<MacCapture::Impl *> MacCapture::Impl::grabOwner{nullptr};

MacCapture::MacCapture()
    : impl_(std::make_unique<Impl>())
{
}

MacCapture::~MacCapture()
{
    impl_->stop();
}

Status MacCapture::start()
{
    return impl_->start();
}

void MacCapture::stop()
{
    impl_->stop();
}

void MacCapture::setCallback(std::function<void(const InputEvent &)> callback)
{
    std::lock_guard<std::mutex> lock(impl_->callbackMutex);
    impl_->callback = std::move(callback);
}

Status MacCapture::setScreenEdge(const ScreenEdgeConfig &config)
{
    if (config.thickness < 0)
        return Status(StatusCode::InvalidArgument, "edge thickness must be >= 0");
    if (config.cornerSize < 0)
        return Status(StatusCode::InvalidArgument, "corner size must be >= 0");

    std::lock_guard<std::mutex> lock(impl_->configMutex);
    impl_->edgeConfig = config;
    return Status();
}

Status MacCapture::grab(const GrabOptions &options)
{
    Impl *impl = impl_.get();
    if (!impl->thread.joinable() || !impl->running.load()) {
        const Status started = impl->start();
        if (!started) {
            impl->emitGrab(GrabState::Failed, started);
            return started;
        }
    }

    const Status status = impl->runOnCaptureThread(
        [impl, options] { return impl->doGrab(options); });
    if (!status)
        impl->emitGrab(GrabState::Failed, status);
    return status;
}

Status MacCapture::ungrab(int returnX, int returnY)
{
    Impl *impl = impl_.get();
    if (!impl->thread.joinable())
        return Status();

    return impl->runOnCaptureThread([impl, returnX, returnY] {
        return impl->doUngrab(returnX, returnY, GrabState::Ungrabbed, Status());
    });
}

bool MacCapture::isGrabbed() const
{
    return impl_->grabbed.load();
}

Status MacCapture::warpPointer(int x, int y)
{
    Impl *impl = impl_.get();
    if (!impl->thread.joinable())
        return impl->doWarp(x, y, false);
    if (!impl->running.load()) {
        return Status(StatusCode::Disconnected, "capture is not running");
    }

    return impl->runOnCaptureThread([impl, x, y] {
        return impl->doWarp(x, y, impl->grabbed.load());
    });
}

LockState MacCapture::lockState() const
{
    LockState state;
    state.capsLock = impl_->capsLock.load();
    state.numLock = false;
    state.scrollLock = false;
    state.group = impl_->groupIndex.load();
    return state;
}

PointerState MacCapture::pointerState() const
{
    PointerState state;
    state.x = impl_->pointerX.load();
    state.y = impl_->pointerY.load();
    state.buttons = impl_->cachedButtons.load();
    state.grabbed = impl_->grabbed.load();
    return state;
}

void MacCapture::setGrabCallback(
    std::function<void(GrabState, const Status &)> callback)
{
    std::lock_guard<std::mutex> lock(impl_->grabCallbackMutex);
    impl_->grabCallback = std::move(callback);
}

MacCapture::Impl::Impl()
    : eventSource(CGEventSourceCreate(kCGEventSourceStateHIDSystemState))
{
}

MacCapture::Impl::~Impl()
{
    stop();
    if (layoutData)
        CFRelease(layoutData);
    if (layoutSource)
        CFRelease(layoutSource);
    if (eventSource)
        CFRelease(eventSource);
}

Status MacCapture::Impl::start()
{
    std::lock_guard<std::mutex> startLock(startMutex);
    if (stopping.load())
        return Status(StatusCode::Conflict, "capture is stopping");

    if (thread.joinable()) {
        if (running.load())
            return Status();
        if (!workerExited.load()) {
            return Status(StatusCode::Disconnected,
                          "capture worker is shutting down");
        }
        if (thread.get_id() == std::this_thread::get_id()) {
            return Status(StatusCode::Internal,
                          "cannot restart capture from the capture thread");
        }
        thread.join();
    }

    stopThread = false;
    workerExited = false;
    downKeysyms.clear();
    pressedKeycodes.clear();
    pressedButtons.clear();
    buttonsMask = 0;
    leftOptionDown = false;
    rightOptionDown = false;
    tapDisableCount = 0;
    edgeSuppress = false;
    lastEdge = Edge::NoEdge;
    scrollRemainderX = 0.0;
    scrollRemainderY = 0.0;
    warpPending = false;
    haveCachedBounds = false;
    {
        std::lock_guard<std::mutex> lock(commandMutex);
        commands.clear();
    }
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        ready = false;
        startStatus = Status(StatusCode::Internal, "capture worker did not start");
    }

    thread = std::thread([this] { threadMain(); });

    std::unique_lock<std::mutex> lock(readyMutex);
    if (!readyCv.wait_for(lock, std::chrono::seconds(5), [this] { return ready; })) {
        stopThread = true;
        lock.unlock();
        wakeLoop();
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

void MacCapture::Impl::stop()
{
    std::thread worker;
    {
        std::lock_guard<std::mutex> lock(startMutex);
        if (!thread.joinable())
            return;

        stopThread = true;
        wakeLoop();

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

void MacCapture::Impl::wakeLoop()
{
    std::lock_guard<std::mutex> lock(loopMutex);
    if (loop) {
        CFRunLoopStop(loop);
        CFRunLoopWakeUp(loop);
    }
}

void MacCapture::Impl::threadMain()
{
    detail::setThreadName("dskm-capture");
    currentImpl = this;
    workerExited = false;

    struct ExitGuard {
        Impl *self;
        ~ExitGuard()
        {
            self->running = false;
            self->currentImpl = nullptr;
            self->workerExited = true;
        }
    } guard{this};

    if (!eventSource)
        eventSource = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);

    // Recover from a previous grab whose cleanup could not reattach the
    // cursor or show it again.
    if (!mouseAssociated
        && CGAssociateMouseAndMouseCursorPosition(true) == kCGErrorSuccess) {
        mouseAssociated = true;
    }
    if (!hiddenDisplays.empty())
        showCursorOnDisplays();

    const bool postAccess = hasPostAccess();
    const bool listenAccess = hasListenAccess();
    if (!postAccess && !listenAccess) {
        finishStart(Status(
            StatusCode::PermissionDenied,
            "Input Monitoring or Accessibility permission is required to capture "
            "input (System Settings > Privacy & Security)"));
        return;
    }

    const CGEventFlags initialFlags = CGEventSourceFlagsState(
        kCGEventSourceStateCombinedSessionState);
    capsLock = (initialFlags & kCGEventFlagMaskAlphaShift) != 0;
    leftOptionDown = CGEventSourceKeyState(
        kCGEventSourceStateCombinedSessionState, kVK_Option);
    rightOptionDown = CGEventSourceKeyState(
        kCGEventSourceStateCombinedSessionState, kVK_RightOption);

    CGEventRef initialProbe = CGEventCreate(eventSource);
    CGPoint initialPoint = CGPointMake(0, 0);
    if (initialProbe) {
        initialPoint = CGEventGetLocation(initialProbe);
        CFRelease(initialProbe);
    }
    uint32_t initialButtons = 0;
    for (int quartzButton = 0; quartzButton < 10; ++quartzButton) {
        if (CGEventSourceButtonState(
                kCGEventSourceStateCombinedSessionState,
                static_cast<CGMouseButton>(quartzButton))) {
            initialButtons |= buttonBit(buttonForQuartz(quartzButton));
        }
    }
    buttonsMask = initialButtons;
    updatePointer(static_cast<int>(std::llround(initialPoint.x)),
                  static_cast<int>(std::llround(initialPoint.y)),
                  initialButtons);
    refreshLayout(true);
    updateLockState(initialFlags);

    const CGEventMask mask = CGEventMaskBit(kCGEventKeyDown)
        | CGEventMaskBit(kCGEventKeyUp)
        | CGEventMaskBit(kCGEventFlagsChanged)
        | CGEventMaskBit(kCGEventMouseMoved)
        | CGEventMaskBit(kCGEventLeftMouseDragged)
        | CGEventMaskBit(kCGEventRightMouseDragged)
        | CGEventMaskBit(kCGEventOtherMouseDragged)
        | CGEventMaskBit(kCGEventLeftMouseDown)
        | CGEventMaskBit(kCGEventLeftMouseUp)
        | CGEventMaskBit(kCGEventRightMouseDown)
        | CGEventMaskBit(kCGEventRightMouseUp)
        | CGEventMaskBit(kCGEventOtherMouseDown)
        | CGEventMaskBit(kCGEventOtherMouseUp)
        | CGEventMaskBit(kCGEventScrollWheel);

    bool active = false;
    CFMachPortRef tap = nullptr;
    if (postAccess) {
        tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap,
                               kCGEventTapOptionDefault, mask,
                               &Impl::tapCallback, this);
        if (tap) {
            active = true;
        } else if (listenAccess) {
            // Accessibility may have been granted without the active tap being
            // allowed in this session. Fall back to a passive tap so ordinary
            // capture keeps working; grab() will report PermissionDenied.
            logMessage(LogLevel::Warning,
                       "active event tap unavailable; falling back to listen-only "
                       "capture (input grab will be unavailable)");
        }
    }
    if (!tap && listenAccess) {
        tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap,
                               kCGEventTapOptionListenOnly, mask,
                               &Impl::tapCallback, this);
    }
    if (!tap) {
        finishStart(Status(
            StatusCode::PermissionDenied,
            active
                ? "CGEventTapCreate failed"
                : "CGEventTapCreate failed; grant Input Monitoring and/or "
                  "Accessibility permission to this application"));
        return;
    }

    CFRunLoopSourceRef source = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
    if (!source) {
        CFRelease(tap);
        finishStart(Status(StatusCode::Internal,
                           "cannot create the event tap run-loop source"));
        return;
    }

    CFRunLoopRef loop = CFRunLoopGetCurrent();
    CFRetain(loop);

    CFRunLoopSourceContext context{};
    context.info = this;
    context.perform = &Impl::commandSourcePerform;
    CFRunLoopSourceRef commandSource = CFRunLoopSourceCreate(
        kCFAllocatorDefault, 0, &context);
    if (!commandSource) {
        CFRelease(source);
        CFRelease(tap);
        CFRelease(loop);
        finishStart(Status(StatusCode::Internal,
                           "cannot create the capture command source"));
        return;
    }

    {
        std::lock_guard<std::mutex> lock(loopMutex);
        this->tap = tap;
        this->source = source;
        this->commandSource = commandSource;
        this->loop = loop;
        this->activeTapMode = active;
    }

    CFRunLoopAddSource(loop, source, kCFRunLoopCommonModes);
    CFRunLoopAddSource(loop, commandSource, kCFRunLoopCommonModes);
    CGEventTapEnable(tap, true);

    {
        std::lock_guard<std::mutex> lock(commandMutex);
        running = true;
    }
    finishStart(Status());

    // If stop() raced with startup, skip the blocking run altogether.
    if (!stopThread)
        CFRunLoopRun();

    if (grabbed.load()) {
        doUngrab(static_cast<int>(savedCursor.x),
                 static_cast<int>(savedCursor.y), GrabState::Ungrabbed, Status());
    }

    {
        std::lock_guard<std::mutex> lock(commandMutex);
        running = false;
    }
    failPendingCommands(
        Status(StatusCode::Disconnected, "capture worker stopped"));

    CFMachPortRef localTap = nullptr;
    CFRunLoopSourceRef localSource = nullptr;
    CFRunLoopSourceRef localCommand = nullptr;
    CFRunLoopRef localLoop = nullptr;
    {
        std::lock_guard<std::mutex> lock(loopMutex);
        localTap = tap;
        localSource = source;
        localCommand = commandSource;
        localLoop = loop;
        tap = nullptr;
        source = nullptr;
        commandSource = nullptr;
        loop = nullptr;
        activeTapMode = false;
    }

    // Remove the command source last: runOnCaptureThread signals under
    // loopMutex, so no signal can race with the release below.
    if (localLoop && localCommand) {
        CFRunLoopRemoveSource(localLoop, localCommand, kCFRunLoopCommonModes);
        CFRelease(localCommand);
    }
    CGEventTapEnable(localTap, false);
    if (localLoop && localSource)
        CFRunLoopRemoveSource(localLoop, localSource, kCFRunLoopCommonModes);
    if (localSource)
        CFRelease(localSource);
    if (localTap)
        CFRelease(localTap);
    if (localLoop)
        CFRelease(localLoop);
}

void MacCapture::Impl::finishStart(const Status &status)
{
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        startStatus = status;
        ready = true;
    }
    readyCv.notify_all();
}

void MacCapture::Impl::commandSourcePerform(void *info)
{
    if (auto *self = static_cast<Impl *>(info))
        self->drainCommands();
}

void MacCapture::Impl::drainCommands()
{
    std::deque<Command> pending;
    {
        std::lock_guard<std::mutex> lock(commandMutex);
        pending.swap(commands);
    }

    for (Command &command : pending) {
        Status status(StatusCode::Internal, "capture command failed");
        try {
            if (command.fn)
                status = command.fn();
        } catch (...) {
            status = Status(StatusCode::Internal,
                            "capture command threw an exception");
        }

        {
            std::lock_guard<std::mutex> lock(command.state->mutex);
            command.state->status = status;
            command.state->done = true;
        }
        command.state->cv.notify_all();
    }
}

void MacCapture::Impl::failPendingCommands(const Status &status)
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

Status MacCapture::Impl::runOnCaptureThread(std::function<Status()> fn)
{
    if (currentImpl == this) {
        try {
            return fn ? fn() : Status();
        } catch (...) {
            return Status(StatusCode::Internal,
                          "capture command threw an exception");
        }
    }

    auto state = std::make_shared<CommandState>();
    {
        std::lock_guard<std::mutex> lock(commandMutex);
        if (!running.load())
            return Status(StatusCode::Disconnected, "capture is not running");
        commands.push_back(Command{state, std::move(fn)});
    }

    {
        // Keep loopMutex held while signalling so threadMain cannot release
        // the command source between our pointer load and CFRunLoopSourceSignal.
        std::lock_guard<std::mutex> lock(loopMutex);
        if (commandSource && loop) {
            CFRunLoopSourceSignal(commandSource);
            CFRunLoopWakeUp(loop);
        }
    }

    std::unique_lock<std::mutex> lock(state->mutex);
    if (!state->cv.wait_for(lock, std::chrono::seconds(5),
                            [&state] { return state->done; })) {
        return Status(StatusCode::Disconnected,
                      "capture worker did not process the command");
    }
    return state->status;
}

CGEventRef MacCapture::Impl::tapCallback(CGEventTapProxy, CGEventType type,
                                         CGEventRef event, void *refcon)
{
    auto *self = static_cast<Impl *>(refcon);
    if (!self)
        return event;

    if (type == kCGEventTapDisabledByTimeout
        || type == kCGEventTapDisabledByUserInput) {
        self->handleTapDisabled(type);
        return event;
    }

    // Do not feed our own injections back into the capture stream. Injected
    // events are also never swallowed while grabbed, mirroring the Windows
    // low-level hooks.
    if (event && self->isInjectedEvent(event))
        return event;

    // Any normal event breaks a run of tap-disable notifications.
    self->tapDisableCount = 0;

    const bool swallow = self->grabbed.load();
    self->handleEvent(type, event);
    if (swallow)
        return nullptr;
    return event;
}

bool MacCapture::Impl::isInjectedEvent(CGEventRef event) const
{
    const int64_t sourcePid = CGEventGetIntegerValueField(
        event, kCGEventSourceUnixProcessID);
    if (sourcePid == static_cast<int64_t>(getpid()))
        return true;

    const int64_t marker = CGEventGetIntegerValueField(
        event, kCGEventSourceUserData);
    return marker == mac::kSyntheticEventUserData;
}

void MacCapture::Impl::handleTapDisabled(CGEventType type)
{
    CFMachPortRef tapRef = nullptr;
    {
        std::lock_guard<std::mutex> lock(loopMutex);
        tapRef = tap;
    }
    if (!tapRef)
        return;

    CGEventTapEnable(tapRef, true);

    if (!grabbed.load())
        return;

    ++tapDisableCount;
    if (type == kCGEventTapDisabledByUserInput || tapDisableCount >= 2) {
        const Status status(
            StatusCode::Internal,
            type == kCGEventTapDisabledByUserInput
                ? "the event tap was disabled by secure input"
                : "the event tap was disabled repeatedly");
        doUngrab(static_cast<int>(savedCursor.x),
                 static_cast<int>(savedCursor.y), GrabState::Lost, status);
    }
}

void MacCapture::Impl::handleEvent(CGEventType type, CGEventRef event)
{
    switch (type) {
    case kCGEventKeyDown:
        handleKey(event, true);
        break;
    case kCGEventKeyUp:
        handleKey(event, false);
        break;
    case kCGEventFlagsChanged:
        handleFlagsChanged(event);
        break;
    case kCGEventMouseMoved:
    case kCGEventLeftMouseDragged:
    case kCGEventRightMouseDragged:
    case kCGEventOtherMouseDragged:
    case kCGEventLeftMouseDown:
    case kCGEventLeftMouseUp:
    case kCGEventRightMouseDown:
    case kCGEventRightMouseUp:
    case kCGEventOtherMouseDown:
    case kCGEventOtherMouseUp:
        handleMouse(type, event);
        break;
    case kCGEventScrollWheel:
        handleScroll(event);
        break;
    default:
        break;
    }
}

uint32_t MacCapture::Impl::keysymForKeycode(uint16_t keycode)
{
    const uint32_t mapped = mac::keycodeToKeysym(keycode);
    if (isSpecialKeysym(mapped))
        return mapped;

    refreshLayout(false);
    const uint32_t base = baseKeysym(keycode);
    if (base != 0)
        return base;
    return mapped;
}

void MacCapture::Impl::handleKey(CGEventRef event, bool pressed)
{
    const auto keycode = static_cast<uint16_t>(
        CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode));
    const CGEventFlags flags = CGEventGetFlags(event);
    const uint64_t timestampUs =
        static_cast<uint64_t>(CGEventGetTimestamp(event)) / 1000;
    const CGPoint point = CGEventGetLocation(event);
    const int x = static_cast<int>(std::llround(point.x));
    const int y = static_cast<int>(std::llround(point.y));

    uint32_t keysym = 0;
    if (pressed) {
        keysym = keysymForKeycode(keycode);
        downKeysyms[keycode] = keysym;
        pressedKeycodes.insert(keycode);
    } else {
        const auto found = downKeysyms.find(keycode);
        if (found != downKeysyms.end()) {
            keysym = found->second;
            downKeysyms.erase(found);
        } else {
            keysym = keysymForKeycode(keycode);
        }
        pressedKeycodes.erase(keycode);
    }

    updateLockState(flags);
    updatePointerForEvent(x, y);

    if (keysym == 0) {
        logMessage(LogLevel::Warning,
                   "dropping key event with no base keysym (keycode " +
                       std::to_string(keycode) + ")");
        return;
    }

    if (keysym == keysym::Alt_L)
        leftOptionDown = pressed;
    else if (keysym == keysym::Alt_R || keysym == keysym::ISO_Level3_Shift)
        rightOptionDown = pressed;

    InputEvent input;
    input.type = pressed ? InputEvent::Type::KeyPress
                         : InputEvent::Type::KeyRelease;
    input.keysym = keysym;
    input.timestampUs = timestampUs;
    input.x = x;
    input.y = y;
    input.modifiers = currentModifiers(flags);
    input.lockState = currentLockState(flags);
    input.isRepeat = pressed
        && CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat) != 0;
    emit(input);
}

void MacCapture::Impl::handleFlagsChanged(CGEventRef event)
{
    const auto keycode = static_cast<uint16_t>(
        CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode));
    const CGEventFlags flags = CGEventGetFlags(event);
    const uint64_t timestampUs =
        static_cast<uint64_t>(CGEventGetTimestamp(event)) / 1000;
    const CGPoint point = CGEventGetLocation(event);
    const int x = static_cast<int>(std::llround(point.x));
    const int y = static_cast<int>(std::llround(point.y));
    const uint32_t keysym = mac::keycodeToKeysym(keycode);

    updatePointerForEvent(x, y);

    if (keysym == 0) {
        updateLockState(flags);
        return;
    }

    if (keysym == keysym::Caps_Lock) {
        const bool now = (flags & kCGEventFlagMaskAlphaShift) != 0;
        const bool was = capsLock.load();
        updateLockState(flags);
        if (now == was)
            return;

        // macOS reports CapsLock as a toggle rather than a press/release pair.
        // Synthesize both edges so the receiver (which forwards state keys
        // verbatim) toggles the remote lock state exactly once and leaves no
        // stuck key.
        InputEvent down;
        down.type = InputEvent::Type::KeyPress;
        down.keysym = keysym::Caps_Lock;
        down.timestampUs = timestampUs;
        down.x = x;
        down.y = y;
        down.modifiers = currentModifiers(flags);
        down.lockState = currentLockState(flags);
        emit(down);

        InputEvent up;
        up.type = InputEvent::Type::KeyRelease;
        up.keysym = keysym::Caps_Lock;
        up.timestampUs = timestampUs;
        up.x = x;
        up.y = y;
        up.modifiers = currentModifiers(flags);
        up.lockState = currentLockState(flags);
        emit(up);
        return;
    }

    CGEventFlags mask = 0;
    switch (mac::modifierForKeysym(keysym)) {
    case mac::Modifier::Shift: mask = kCGEventFlagMaskShift; break;
    case mac::Modifier::Control: mask = kCGEventFlagMaskControl; break;
    case mac::Modifier::Option: mask = kCGEventFlagMaskAlternate; break;
    case mac::Modifier::Command: mask = kCGEventFlagMaskCommand; break;
    default:
        updateLockState(flags);
        return;
    }

    updateLockState(flags);
    const bool pressed = (flags & mask) != 0;
    if (keysym == keysym::Alt_L)
        leftOptionDown = pressed;
    else if (keysym == keysym::Alt_R || keysym == keysym::ISO_Level3_Shift)
        rightOptionDown = pressed;

    if (pressed)
        pressedKeycodes.insert(keycode);
    else
        pressedKeycodes.erase(keycode);

    InputEvent input;
    input.type = pressed ? InputEvent::Type::KeyPress
                         : InputEvent::Type::KeyRelease;
    input.keysym = keysym;
    input.timestampUs = timestampUs;
    input.x = x;
    input.y = y;
    input.modifiers = currentModifiers(flags);
    input.lockState = currentLockState(flags);
    emit(input);
}

void MacCapture::Impl::handleMouse(CGEventType type, CGEventRef event)
{
    const uint64_t timestampUs =
        static_cast<uint64_t>(CGEventGetTimestamp(event)) / 1000;
    const CGPoint point = CGEventGetLocation(event);
    const int x = static_cast<int>(std::llround(point.x));
    const int y = static_cast<int>(std::llround(point.y));
    const CGEventFlags flags = CGEventGetFlags(event);

    updateLockState(flags);

    InputEvent input;
    input.timestampUs = timestampUs;
    input.x = x;
    input.y = y;
    input.modifiers = currentModifiers(flags);
    input.lockState = currentLockState(flags);

    switch (type) {
    case kCGEventMouseMoved:
    case kCGEventLeftMouseDragged:
    case kCGEventRightMouseDragged:
    case kCGEventOtherMouseDragged: {
        const int32_t deltaX = static_cast<int32_t>(
            CGEventGetIntegerValueField(event, kCGMouseEventDeltaX));
        const int32_t deltaY = static_cast<int32_t>(
            CGEventGetIntegerValueField(event, kCGMouseEventDeltaY));

        if (warpPending) {
            const auto now = std::chrono::steady_clock::now();
            if (now > warpPendingUntil) {
                warpPending = false;
            } else if (deltaX == 0 && deltaY == 0
                       && std::abs(point.x - warpTarget.x) <= 2.0
                       && std::abs(point.y - warpTarget.y) <= 2.0) {
                warpPending = false;
                updatePointerForEvent(x, y);
                return;
            }
        }

        input.type = InputEvent::Type::PointerMotion;
        input.deltaX = deltaX;
        input.deltaY = deltaY;
        updatePointerForEvent(x, y);
        emit(input);
        if (!grabbed.load())
            checkEdges(x, y, timestampUs);
        break;
    }
    case kCGEventLeftMouseDown:
    case kCGEventLeftMouseUp:
    case kCGEventRightMouseDown:
    case kCGEventRightMouseUp:
    case kCGEventOtherMouseDown:
    case kCGEventOtherMouseUp: {
        const bool pressed = type == kCGEventLeftMouseDown
            || type == kCGEventRightMouseDown
            || type == kCGEventOtherMouseDown;

        int button = 0;
        if (type == kCGEventLeftMouseDown || type == kCGEventLeftMouseUp) {
            button = 1;
        } else if (type == kCGEventRightMouseDown
                   || type == kCGEventRightMouseUp) {
            button = 3;
        } else {
            button = buttonForQuartz(CGEventGetIntegerValueField(
                event, kCGMouseEventButtonNumber));
        }

        if (button <= 0)
            break;

        // Buttons are the natural place to notice an input-source switch;
        // avoid polling TIS for every motion event.
        refreshLayout(false);
        input.lockState = currentLockState(flags);

        if (pressed) {
            pressedButtons.insert(button);
            buttonsMask |= buttonBit(button);
        } else {
            pressedButtons.erase(button);
            buttonsMask &= ~buttonBit(button);
        }

        input.type = pressed ? InputEvent::Type::ButtonPress
                             : InputEvent::Type::ButtonRelease;
        input.button = button;
        updatePointerForEvent(x, y);
        emit(input);
        break;
    }
    default:
        break;
    }
}

void MacCapture::Impl::handleScroll(CGEventRef event)
{
    const CGEventFlags flags = CGEventGetFlags(event);
    const bool continuous = CGEventGetIntegerValueField(
        event, kCGScrollWheelEventIsContinuous) != 0;

    double deltaY = 0.0;
    double deltaX = 0.0;
    if (continuous) {
        // Fixed-point 16.16 values for trackpad scrolling.
        deltaY = static_cast<double>(CGEventGetIntegerValueField(
                     event, kCGScrollWheelEventFixedPtDeltaAxis1)) / 65536.0;
        deltaX = static_cast<double>(CGEventGetIntegerValueField(
                     event, kCGScrollWheelEventFixedPtDeltaAxis2)) / 65536.0;
    } else {
        deltaY = static_cast<double>(CGEventGetIntegerValueField(
                     event, kCGScrollWheelEventDeltaAxis1));
        deltaX = static_cast<double>(CGEventGetIntegerValueField(
                     event, kCGScrollWheelEventDeltaAxis2));
    }

    scrollRemainderY += deltaY;
    scrollRemainderX += deltaX;
    const int detentsY = static_cast<int>(scrollRemainderY);
    const int detentsX = static_cast<int>(scrollRemainderX);
    if (detentsY == 0 && detentsX == 0)
        return;
    scrollRemainderY -= detentsY;
    scrollRemainderX -= detentsX;

    const CGPoint point = CGEventGetLocation(event);
    const int x = static_cast<int>(std::llround(point.x));
    const int y = static_cast<int>(std::llround(point.y));

    updateLockState(flags);
    updatePointerForEvent(x, y);

    InputEvent input;
    input.type = InputEvent::Type::Wheel;
    input.x = x;
    input.y = y;
    input.deltaX = detentsX;
    input.deltaY = detentsY;
    input.timestampUs = static_cast<uint64_t>(CGEventGetTimestamp(event)) / 1000;
    input.modifiers = currentModifiers(flags);
    input.lockState = currentLockState(flags);
    emit(input);
}

void MacCapture::Impl::refreshLayout(bool force)
{
    const auto now = std::chrono::steady_clock::now();
    if (!force && now - layoutCheckedAt < std::chrono::milliseconds(500))
        return;
    layoutCheckedAt = now;

    TISInputSourceRef source = TISCopyCurrentKeyboardLayoutInputSource();
    if (!source)
        return;

    CFStringRef newId = static_cast<CFStringRef>(
        TISGetInputSourceProperty(source, kTISPropertyInputSourceID));
    CFStringRef oldId = layoutSource
        ? static_cast<CFStringRef>(
              TISGetInputSourceProperty(layoutSource, kTISPropertyInputSourceID))
        : nullptr;

    if (!layoutData || !newId || !oldId || !CFEqual(newId, oldId)) {
        CFDataRef data = static_cast<CFDataRef>(
            TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData));
        if (data)
            CFRetain(data);
        if (layoutData)
            CFRelease(layoutData);
        layoutData = data;

        if (layoutSource)
            CFRelease(layoutSource);
        layoutSource = source;
        source = nullptr;

        if (newId) {
            groupIndex = computeGroupIndex(layoutSource);
        } else {
            groupIndex = 0;
        }
    }

    if (source)
        CFRelease(source);
    if (eventSource)
        keyboardType = CGEventSourceGetKeyboardType(eventSource);
    if (keyboardType == 0)
        keyboardType = LMGetKbdType();
}

uint32_t MacCapture::Impl::computeGroupIndex(TISInputSourceRef source) const
{
    CFStringRef id = static_cast<CFStringRef>(
        TISGetInputSourceProperty(source, kTISPropertyInputSourceID));
    if (!id)
        return 0;

    CFArrayRef list = TISCreateInputSourceList(nullptr, false);
    if (list) {
        const CFIndex count = CFArrayGetCount(list);
        for (CFIndex index = 0; index < count; ++index) {
            auto *item = static_cast<TISInputSourceRef>(
                const_cast<void *>(CFArrayGetValueAtIndex(list, index)));
            CFStringRef itemId = static_cast<CFStringRef>(
                TISGetInputSourceProperty(item, kTISPropertyInputSourceID));
            if (itemId && CFEqual(id, itemId)) {
                CFRelease(list);
                return static_cast<uint32_t>(index);
            }
        }
        CFRelease(list);
    }

    // Stable fallback when the source is not in the enabled list.
    const CFIndex length = CFStringGetLength(id);
    uint32_t hash = 2166136261u;
    for (CFIndex index = 0; index < length; ++index) {
        hash ^= static_cast<uint32_t>(CFStringGetCharacterAtIndex(id, index));
        hash *= 16777619u;
    }
    return hash == 0 ? 1u : hash;
}

uint32_t MacCapture::Impl::baseKeysym(uint16_t keycode)
{
    if (!layoutData)
        return 0;

    UInt32 deadKeyState = 0;
    UniChar characters[8] = {};
    UniCharCount length = 0;
    const OSStatus status = UCKeyTranslate(
        reinterpret_cast<const UCKeyboardLayout *>(CFDataGetBytePtr(layoutData)),
        keycode, kUCKeyActionDown, 0, keyboardType,
        kUCKeyTranslateNoDeadKeysMask, &deadKeyState,
        8, &length, characters);
    if (status != noErr || length == 0)
        return 0;

    uint32_t codePoint = characters[0];
    if (codePoint >= 0xd800u && codePoint <= 0xdbffu && length > 1)
        codePoint = 0x10000u + ((codePoint - 0xd800u) << 10)
            + (characters[1] - 0xdc00u);
    return keysym::fromCodePoint(codePoint);
}

uint32_t MacCapture::Impl::currentModifiers(CGEventFlags flags) const
{
    uint32_t modifiers = 0;
    if (flags & kCGEventFlagMaskShift)
        modifiers |= ModifierShift;
    if (flags & kCGEventFlagMaskControl)
        modifiers |= ModifierControl;
    if (leftOptionDown)
        modifiers |= ModifierAlt;
    if (rightOptionDown)
        modifiers |= ModifierAltGr;
    if ((flags & kCGEventFlagMaskAlternate) && !leftOptionDown && !rightOptionDown)
        modifiers |= ModifierAlt;
    if (flags & kCGEventFlagMaskCommand)
        modifiers |= ModifierSuper;
    return modifiers;
}

LockState MacCapture::Impl::currentLockState(CGEventFlags flags) const
{
    LockState state;
    state.capsLock = (flags & kCGEventFlagMaskAlphaShift) != 0;
    state.numLock = false;
    state.scrollLock = false;
    state.group = groupIndex.load();
    return state;
}

void MacCapture::Impl::updateLockState(CGEventFlags flags)
{
    capsLock = (flags & kCGEventFlagMaskAlphaShift) != 0;
}

void MacCapture::Impl::updatePointer(int x, int y, uint32_t buttons)
{
    pointerX = x;
    pointerY = y;
    cachedButtons = buttons;
}

void MacCapture::Impl::updatePointerForEvent(int x, int y)
{
    // While grabbed the physical mouse is detached and the cursor stays at
    // the grab center; relative event locations are not a useful reference.
    if (grabbed.load())
        updatePointer(centerX, centerY, buttonsMask);
    else
        updatePointer(x, y, buttonsMask);
}

void MacCapture::Impl::seedGrabInputState()
{
    pressedKeycodes.clear();
    pressedButtons.clear();
    buttonsMask = 0;

    for (uint16_t keycode = 0; keycode < 128; ++keycode) {
        if (CGEventSourceKeyState(kCGEventSourceStateCombinedSessionState,
                                  keycode)) {
            pressedKeycodes.insert(keycode);
        }
    }

    leftOptionDown = CGEventSourceKeyState(
        kCGEventSourceStateCombinedSessionState, kVK_Option);
    rightOptionDown = CGEventSourceKeyState(
        kCGEventSourceStateCombinedSessionState, kVK_RightOption);

    for (int quartzButton = 0; quartzButton < 10; ++quartzButton) {
        if (!CGEventSourceButtonState(
                kCGEventSourceStateCombinedSessionState,
                static_cast<CGMouseButton>(quartzButton))) {
            continue;
        }
        const int button = buttonForQuartz(quartzButton);
        if (button > 0) {
            pressedButtons.insert(button);
            buttonsMask |= buttonBit(button);
        }
    }

    updatePointer(centerX, centerY, buttonsMask);
}

void MacCapture::Impl::releaseGrabInput()
{
    for (const uint16_t keycode : pressedKeycodes) {
        CGEventRef event = CGEventCreateKeyboardEvent(eventSource, keycode, false);
        if (!event)
            continue;
        CGEventSetIntegerValueField(event, kCGEventSourceUserData,
                                    mac::kSyntheticEventUserData);
        CGEventSetFlags(event, 0);
        CGEventPost(kCGHIDEventTap, event);
        CFRelease(event);
    }

    CGEventRef probe = CGEventCreate(eventSource);
    const CGPoint point = probe ? CGEventGetLocation(probe) : warpTarget;
    if (probe)
        CFRelease(probe);

    for (const int button : pressedButtons) {
        const int quartzButton = quartzForButton(button);
        if (quartzButton < 0)
            continue;
        CGEventRef event = CGEventCreateMouseEvent(
            eventSource, mouseUpType(button), point,
            static_cast<CGMouseButton>(quartzButton));
        if (!event)
            continue;
        CGEventSetIntegerValueField(event, kCGEventSourceUserData,
                                    mac::kSyntheticEventUserData);
        CGEventPost(kCGHIDEventTap, event);
        CFRelease(event);
    }

    pressedKeycodes.clear();
    pressedButtons.clear();
    buttonsMask = 0;
}

void MacCapture::Impl::hideCursorOnDisplays()
{
    hiddenDisplays.clear();

    uint32_t count = 0;
    if (CGGetActiveDisplayList(0, nullptr, &count) != kCGErrorSuccess
        || count == 0) {
        logMessage(LogLevel::Warning, "cannot enumerate displays to hide the cursor");
        return;
    }

    std::vector<CGDirectDisplayID> displays(count);
    if (CGGetActiveDisplayList(count, displays.data(), &count) != kCGErrorSuccess)
        return;

    for (CGDirectDisplayID display : displays) {
        if (CGDisplayHideCursor(display) == kCGErrorSuccess)
            hiddenDisplays.push_back(display);
    }
}

void MacCapture::Impl::showCursorOnDisplays()
{
    for (CGDirectDisplayID display : hiddenDisplays)
        CGDisplayShowCursor(display);
    hiddenDisplays.clear();
}

CGDirectDisplayID MacCapture::Impl::displayAt(CGPoint point) const
{
    CGDirectDisplayID display = 0;
    uint32_t count = 0;
    if (CGGetDisplaysWithPoint(point, 1, &display, &count) == kCGErrorSuccess
        && count > 0) {
        return display;
    }

    uint32_t activeCount = 0;
    if (CGGetActiveDisplayList(0, nullptr, &activeCount) != kCGErrorSuccess
        || activeCount == 0) {
        return 0;
    }
    std::vector<CGDirectDisplayID> displays(activeCount);
    if (CGGetActiveDisplayList(activeCount, displays.data(), &activeCount)
        != kCGErrorSuccess) {
        return 0;
    }
    for (CGDirectDisplayID candidate : displays) {
        if (CGRectContainsPoint(CGDisplayBounds(candidate), point))
            return candidate;
    }
    return 0;
}

Status MacCapture::Impl::doGrab(const GrabOptions &options)
{
    if (grabbed.load())
        return Status();
    if (stopThread.load())
        return Status(StatusCode::Disconnected, "capture is stopping");
    if (!activeTapMode) {
        return Status(
            StatusCode::PermissionDenied,
            "input grab requires an active event tap; grant Accessibility "
            "permission and restart capture "
            "(System Settings > Privacy & Security > Accessibility)");
    }
    if (IsSecureEventInputEnabled()) {
        return Status(StatusCode::PermissionDenied,
                      "Secure Input is active; cannot take over input");
    }

    Impl *expected = nullptr;
    if (!grabOwner.compare_exchange_strong(expected, this)) {
        return Status(StatusCode::Conflict,
                      "another capture object already owns the input grab");
    }

    CGEventRef probe = CGEventCreate(eventSource);
    if (!probe) {
        grabOwner.store(nullptr);
        return Status(StatusCode::Internal, "cannot read the cursor position");
    }
    savedCursor = CGEventGetLocation(probe);
    CFRelease(probe);

    int cx = options.centerX;
    int cy = options.centerY;
    if (cx < 0 || cy < 0) {
        CGDirectDisplayID display = displayAt(savedCursor);
        if (display == 0)
            display = CGMainDisplayID();
        const CGRect bounds = CGDisplayBounds(display);
        if (bounds.size.width <= 0 || bounds.size.height <= 0) {
            grabOwner.store(nullptr);
            return Status(StatusCode::Internal,
                          "cannot query the display geometry");
        }
        const int displayCenterX = static_cast<int>(
            std::llround(bounds.origin.x + bounds.size.width / 2.0));
        const int displayCenterY = static_cast<int>(
            std::llround(bounds.origin.y + bounds.size.height / 2.0));
        if (cx < 0)
            cx = displayCenterX;
        if (cy < 0)
            cy = displayCenterY;
    }

    CGDirectDisplayID centerDisplay = displayAt(CGPointMake(cx, cy));
    if (centerDisplay == 0)
        centerDisplay = CGMainDisplayID();
    const CGRect bounds = CGDisplayBounds(centerDisplay);
    if (bounds.size.width <= 0 || bounds.size.height <= 0) {
        grabOwner.store(nullptr);
        return Status(StatusCode::Internal, "display geometry is empty");
    }
    const int left = static_cast<int>(std::llround(bounds.origin.x));
    const int top = static_cast<int>(std::llround(bounds.origin.y));
    const int right = static_cast<int>(std::llround(
        bounds.origin.x + bounds.size.width));
    const int bottom = static_cast<int>(std::llround(
        bounds.origin.y + bounds.size.height));
    cx = std::clamp(cx, left, right - 1);
    cy = std::clamp(cy, top, bottom - 1);
    centerX = cx;
    centerY = cy;

    // preserveFocus is effectively always true on macOS: low-level taps hide
    // events from the focused application without changing focus ownership.
    seedGrabInputState();

    if (CGAssociateMouseAndMouseCursorPosition(false) != kCGErrorSuccess) {
        grabOwner.store(nullptr);
        return Status(StatusCode::Internal,
                      "cannot detach the mouse from the cursor");
    }
    mouseAssociated = false;

    if (options.hideCursor)
        hideCursorOnDisplays();

    grabbed = true;
    lastEdge = Edge::NoEdge;
    edgeSuppress = false;
    tapDisableCount = 0;
    warpPending = true;
    warpTarget = CGPointMake(cx, cy);
    warpPendingUntil = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(200);

    if (CGWarpMouseCursorPosition(warpTarget) != kCGErrorSuccess) {
        grabbed = false;
        showCursorOnDisplays();
        if (!mouseAssociated) {
            CGAssociateMouseAndMouseCursorPosition(true);
            mouseAssociated = true;
        }
        grabOwner.store(nullptr);
        return Status(StatusCode::Internal,
                      "cannot move the cursor to the grab center");
    }
    // Some systems implicitly re-associate the cursor after a warp; keep the
    // physical mouse detached for the whole grab.
    CGAssociateMouseAndMouseCursorPosition(false);

    refreshLayout(true);
    const CGEventFlags flags = CGEventSourceFlagsState(
        kCGEventSourceStateCombinedSessionState);
    updateLockState(flags);
    updatePointer(cx, cy, buttonsMask);

    emitGrab(GrabState::Grabbed, Status());
    return Status();
}

Status MacCapture::Impl::doUngrab(int returnX, int returnY, GrabState state,
                                  const Status &status)
{
    if (!grabbed.exchange(false))
        return Status();

    releaseGrabInput();

    const CGRect bounds = virtualDesktopBounds();
    if (bounds.size.width > 0 && bounds.size.height > 0) {
        const int left = static_cast<int>(std::llround(bounds.origin.x));
        const int top = static_cast<int>(std::llround(bounds.origin.y));
        const int right = static_cast<int>(std::llround(
            bounds.origin.x + bounds.size.width));
        const int bottom = static_cast<int>(std::llround(
            bounds.origin.y + bounds.size.height));
        returnX = std::clamp(returnX, left, right - 1);
        returnY = std::clamp(returnY, top, bottom - 1);
    }

    const CGPoint target = CGPointMake(returnX, returnY);
    if (CGWarpMouseCursorPosition(target) != kCGErrorSuccess) {
        logMessage(LogLevel::Warning,
                   "cannot move the cursor to the ungrab position");
    }
    warpPending = true;
    warpTarget = target;
    warpPendingUntil = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(200);

    if (!mouseAssociated) {
        if (CGAssociateMouseAndMouseCursorPosition(true) == kCGErrorSuccess)
            mouseAssociated = true;
        else
            logMessage(LogLevel::Warning,
                       "cannot reattach the mouse to the cursor");
    }
    showCursorOnDisplays();

    lastEdge = Edge::NoEdge;
    edgeSuppress = true;

    refreshLayout(true);
    const CGEventFlags flags = CGEventSourceFlagsState(
        kCGEventSourceStateCombinedSessionState);
    updateLockState(flags);
    updatePointer(returnX, returnY, buttonsMask);
    grabOwner.store(nullptr);
    emitGrab(state, status);
    return Status();
}

Status MacCapture::Impl::doWarp(int x, int y, bool suppress)
{
    const CGPoint target = CGPointMake(x, y);
    if (CGWarpMouseCursorPosition(target) != kCGErrorSuccess) {
        return Status(StatusCode::Internal,
                      "cannot move the cursor to the requested position");
    }

    if (suppress) {
        warpPending = true;
        warpTarget = target;
        warpPendingUntil = std::chrono::steady_clock::now()
            + std::chrono::milliseconds(200);
        // CGWarpMouseCursorPosition can implicitly re-associate the cursor.
        CGAssociateMouseAndMouseCursorPosition(false);
    } else {
        warpPending = false;
    }

    updatePointer(x, y, buttonsMask);
    return Status();
}

CGRect MacCapture::Impl::virtualDesktopBounds()
{
    const auto now = std::chrono::steady_clock::now();
    if (haveCachedBounds
        && now - lastBoundsUpdate < std::chrono::seconds(1)) {
        return cachedBounds;
    }

    uint32_t count = 0;
    if (CGGetActiveDisplayList(0, nullptr, &count) != kCGErrorSuccess || count == 0) {
        haveCachedBounds = false;
        return CGRectZero;
    }

    std::vector<CGDirectDisplayID> displays(count);
    if (CGGetActiveDisplayList(count, displays.data(), &count) != kCGErrorSuccess
        || count == 0) {
        haveCachedBounds = false;
        return CGRectZero;
    }

    CGRect bounds = CGDisplayBounds(displays[0]);
    for (uint32_t index = 1; index < count; ++index)
        bounds = CGRectUnion(bounds, CGDisplayBounds(displays[index]));

    cachedBounds = bounds;
    lastBoundsUpdate = now;
    haveCachedBounds = true;
    return bounds;
}

void MacCapture::Impl::checkEdges(int x, int y, uint64_t timestampUs)
{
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

    const CGRect bounds = virtualDesktopBounds();
    if (bounds.size.width <= 0 || bounds.size.height <= 0) {
        lastEdge = Edge::NoEdge;
        return;
    }

    const int originX = static_cast<int>(std::llround(bounds.origin.x));
    const int originY = static_cast<int>(std::llround(bounds.origin.y));
    const int width = static_cast<int>(std::llround(bounds.size.width));
    const int height = static_cast<int>(std::llround(bounds.size.height));
    const int thickness = config.thickness > 0 ? config.thickness : 1;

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

    if (edgeSuppress) {
        lastEdge = edge;
        if (edge == Edge::NoEdge)
            edgeSuppress = false;
        return;
    }

    if (edge == lastEdge)
        return;

    lastEdge = edge;
    if (edge == Edge::NoEdge)
        return;

    InputEvent input;
    input.type = InputEvent::Type::ScreenEdge;
    input.x = x;
    input.y = y;
    input.timestampUs = timestampUs;
    emit(input);
}

void MacCapture::Impl::emit(const InputEvent &event)
{
    std::function<void(const InputEvent &)> current;
    {
        std::lock_guard<std::mutex> lock(callbackMutex);
        current = callback;
    }
    if (!current)
        return;

    try {
        current(event);
    } catch (...) {
        logMessage(LogLevel::Error, "input capture callback threw an exception");
    }
}

void MacCapture::Impl::emitGrab(GrabState state, const Status &status)
{
    std::function<void(GrabState, const Status &)> current;
    {
        std::lock_guard<std::mutex> lock(grabCallbackMutex);
        current = grabCallback;
    }
    if (!current)
        return;

    try {
        current(state, status);
    } catch (...) {
        logMessage(LogLevel::Error, "grab callback threw an exception");
    }
}

} // namespace

namespace mac {

std::unique_ptr<IInputCapture> createCapture()
{
    return std::make_unique<MacCapture>();
}

} // namespace mac
} // namespace deskmesh
