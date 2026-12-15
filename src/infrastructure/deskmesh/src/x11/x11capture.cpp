// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xrandr.h>
#include <X11/keysym.h>

#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "x11prelude.h"

#include "common/util.h"
#include "common/x11util.h"
#include "deskmesh/input.h"
#include "deskmesh/log.h"
#include "x11backend.h"

namespace deskmesh {
namespace {

class X11Capture final : public IInputCapture, public IInputGrabber {
public:
    X11Capture();
    ~X11Capture() override;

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

struct X11Capture::Impl {
    std::atomic<bool> stopIo{false};
    std::atomic<bool> running{false};
    std::thread ioThread;

    std::mutex readyMutex;
    std::condition_variable readyCv;
    bool ready = false;
    Status startStatus{StatusCode::Internal, "capture worker did not start"};

    std::mutex callbackMutex;
    std::function<void(const InputEvent &)> callback;

    std::mutex configMutex;
    ScreenEdgeConfig edgeConfig;

    std::mutex grabCallbackMutex;
    std::function<void(GrabState, const Status &)> grabCallback;

    std::atomic<bool> grabbed{false};

    mutable std::mutex stateMutex;
    LockState cachedLockState;
    PointerState cachedPointerState;

    // Commands from other threads are executed on the capture thread.
    std::mutex commandMutex;
    std::deque<std::function<void()>> commands;
    int wakeFd[2] = {-1, -1};

    // IO-thread state
    Display *dpy = nullptr;
    Window root = 0;
    int xiOpcode = 0;
    int xkbEventBase = 0;
    int randrEventBase = 0;
    bool xkbAvailable = false;
    bool xtestAvailable = false;

    Window grabWindow = 0;
    Cursor blankCursor = 0;
    bool autoRepeatSupported = false;

    Window savedFocus = 0;
    int savedFocusRevert = RevertToParent;
    bool focusChanged = false;
    int savedPointerX = 0;
    int savedPointerY = 0;
    unsigned int savedButtonMask = 0;

    int rootWidth = 0;
    int rootHeight = 0;
    int centerX = 0;
    int centerY = 0;
    int lastMotionX = 0;
    int lastMotionY = 0;

    bool discardingWarp = false;
    bool warpPending = false;
    int discardedMotions = 0;

    unsigned int capsMask = 0;
    unsigned int numMask = 0;
    unsigned int scrollMask = 0;
    unsigned int metaMask = 0;
    unsigned int altGrMask = 0;

    XkbStateRec xkbState{};
    LockState ioLockState;

    std::unordered_set<KeyCode> pressedKeys;
    std::unordered_map<KeyCode, KeySym> pressedKeysyms;
    std::unordered_set<KeyCode> preGrabDownKeys;
    std::unordered_set<int> pressedButtons;

    enum class Edge { NoEdge, LeftEdge, RightEdge, TopEdge, BottomEdge };
    Edge lastEdge = Edge::NoEdge;
    bool edgeSuppress = false;

    Status start();
    void stop();
    void ioMain();
    void finishStart(const Status &status);

    Status postSync(std::function<Status()> fn);
    void drainCommands();
    void drainWakePipe();

    void handleEvent(XEvent &event);
    void handleRawEvent(XEvent &event);
    void handleKey(KeyCode keycode, bool pressed, bool repeatFlag, Time time);
    void handleButton(int button, bool pressed, Time time);
    void handleRawMotion(const XIRawEvent &event);
    void handleGrabMotion(const XMotionEvent &event);

    Status doGrab(const GrabOptions &options);
    Status doUngrab(int returnX, int returnY, GrabState state);
    Status grabKeyboardAndPointer();
    Status createGrabWindow(const GrabOptions &options);
    void destroyGrabWindow();
    void releasePressedInput();
    void restoreFocus();
    void selectRawEvents();
    void deselectRawEvents();
    void updateGeometry();

    void warpCursorSentinel(int x, int y);
    void warpCursorPlain(int x, int y);
    void sendMotionSentinel(int x, int y);

    void refreshXkbState();
    LockState lockStateFromXkb() const;
    uint32_t canonicalModifiers(unsigned int mods) const;
    KeySym baseKeysym(KeyCode keycode, uint32_t group) const;
    void updateCachedLocks(const LockState &state);
    void updateCachedPointer(int x, int y, unsigned int buttonMask, bool isGrabbed);
    void updateCachedPointerFromServer();

    bool queryPointer(int *x, int *y, unsigned int *mask = nullptr);
    void checkEdges(int x, int y, uint64_t timestampUs);
    void emit(const InputEvent &event);
    void emitGrab(GrabState state, const Status &status);
    void closeWakePipe();
};

namespace {

constexpr int kEdgeSuppressMargin = 2;
constexpr int kCenterTolerance = 32;
constexpr int kMaxDiscardedMotions = 10;

} // namespace

X11Capture::X11Capture()
    : impl_(std::make_unique<Impl>())
{
}

X11Capture::~X11Capture()
{
    impl_->stop();
}

Status X11Capture::start()
{
    return impl_->start();
}

void X11Capture::stop()
{
    impl_->stop();
}

void X11Capture::setCallback(std::function<void(const InputEvent &)> callback)
{
    std::lock_guard<std::mutex> lock(impl_->callbackMutex);
    impl_->callback = std::move(callback);
}

Status X11Capture::setScreenEdge(const ScreenEdgeConfig &config)
{
    if (config.thickness < 0)
        return Status(StatusCode::InvalidArgument, "edge thickness must be >= 0");
    if (config.cornerSize < 0)
        return Status(StatusCode::InvalidArgument, "corner size must be >= 0");

    std::lock_guard<std::mutex> lock(impl_->configMutex);
    impl_->edgeConfig = config;
    return Status();
}

Status X11Capture::grab(const GrabOptions &options)
{
    const Status started = impl_->start();
    if (!started)
        return started;

    return impl_->postSync([this, options] { return impl_->doGrab(options); });
}

Status X11Capture::ungrab(int returnX, int returnY)
{
    if (!impl_->ioThread.joinable())
        return Status();

    return impl_->postSync([this, returnX, returnY] {
        return impl_->doUngrab(returnX, returnY, GrabState::Ungrabbed);
    });
}

bool X11Capture::isGrabbed() const
{
    return impl_->grabbed.load();
}

Status X11Capture::warpPointer(int x, int y)
{
    return impl_->postSync([this, x, y] {
        if (!impl_->dpy)
            return Status(StatusCode::Disconnected, "display is closed");
        if (impl_->grabbed.load()) {
            impl_->warpPending = true;
            impl_->warpCursorSentinel(x, y);
        } else {
            impl_->warpCursorPlain(x, y);
        }
        return Status();
    });
}

LockState X11Capture::lockState() const
{
    std::lock_guard<std::mutex> lock(impl_->stateMutex);
    return impl_->cachedLockState;
}

PointerState X11Capture::pointerState() const
{
    std::lock_guard<std::mutex> lock(impl_->stateMutex);
    return impl_->cachedPointerState;
}

void X11Capture::setGrabCallback(
    std::function<void(GrabState, const Status &)> callback)
{
    std::lock_guard<std::mutex> lock(impl_->grabCallbackMutex);
    impl_->grabCallback = std::move(callback);
}

Status X11Capture::Impl::start()
{
    if (ioThread.joinable()) {
        if (running.load())
            return Status();
        ioThread.join();
        closeWakePipe();
    }

    stopIo = false;
    grabbed = false;
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        ready = false;
        startStatus = Status(StatusCode::Internal, "capture worker did not start");
    }

    if (wakeFd[0] >= 0)
        closeWakePipe();
    if (::pipe(wakeFd) != 0)
        return Status(StatusCode::Internal, "cannot create capture wake pipe");
    for (int index = 0; index < 2; ++index) {
        const int flags = ::fcntl(wakeFd[index], F_GETFL, 0);
        if (flags >= 0)
            ::fcntl(wakeFd[index], F_SETFL, flags | O_NONBLOCK);
        const int fdFlags = ::fcntl(wakeFd[index], F_GETFD, 0);
        if (fdFlags >= 0)
            ::fcntl(wakeFd[index], F_SETFD, fdFlags | FD_CLOEXEC);
    }

    ioThread = std::thread([this] { ioMain(); });

    std::unique_lock<std::mutex> lock(readyMutex);
    if (!readyCv.wait_for(lock, std::chrono::seconds(5), [this] { return ready; })) {
        stopIo = true;
        detail::writeWakeByte(wakeFd[1]);
        lock.unlock();
        ioThread.join();
        closeWakePipe();
        return Status(StatusCode::Disconnected, "capture worker startup timed out");
    }

    if (!startStatus) {
        lock.unlock();
        ioThread.join();
        closeWakePipe();
        return startStatus;
    }
    return Status();
}

void X11Capture::Impl::stop()
{
    if (!ioThread.joinable())
        return;

    stopIo = true;
    detail::writeWakeByte(wakeFd[1]);

    if (ioThread.get_id() == std::this_thread::get_id())
        return;

    ioThread.join();
    closeWakePipe();
}

void X11Capture::Impl::closeWakePipe()
{
    std::lock_guard<std::mutex> lock(commandMutex);
    if (wakeFd[0] >= 0) {
        ::close(wakeFd[0]);
        wakeFd[0] = -1;
    }
    if (wakeFd[1] >= 0) {
        ::close(wakeFd[1]);
        wakeFd[1] = -1;
    }
}

void X11Capture::Impl::finishStart(const Status &status)
{
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        startStatus = status;
        ready = true;
    }
    readyCv.notify_all();
}

Status X11Capture::Impl::postSync(std::function<Status()> fn)
{
    if (!ioThread.joinable() || !running.load())
        return Status(StatusCode::Disconnected, "capture is not started");

    if (ioThread.get_id() == std::this_thread::get_id()) {
        try {
            return fn();
        } catch (...) {
            return Status(StatusCode::Internal, "capture command threw an exception");
        }
    }

    auto promise = std::make_shared<std::promise<Status>>();
    std::future<Status> future = promise->get_future();
    {
        std::lock_guard<std::mutex> lock(commandMutex);
        if (wakeFd[1] < 0)
            return Status(StatusCode::Disconnected, "capture wake pipe is closed");
        commands.push_back([fn = std::move(fn), promise]() mutable {
            try {
                promise->set_value(fn());
            } catch (...) {
                promise->set_value(
                    Status(StatusCode::Internal, "capture command threw an exception"));
            }
        });
        detail::writeWakeByte(wakeFd[1]);
    }

    if (future.wait_for(std::chrono::seconds(3)) != std::future_status::ready)
        return Status(StatusCode::Internal, "capture command timed out");
    return future.get();
}

void X11Capture::Impl::drainWakePipe()
{
    if (wakeFd[0] < 0)
        return;
    char buffer[64];
    while (::read(wakeFd[0], buffer, sizeof(buffer)) > 0) {
    }
}

void X11Capture::Impl::drainCommands()
{
    std::deque<std::function<void()>> pending;
    {
        std::lock_guard<std::mutex> lock(commandMutex);
        pending.swap(commands);
    }
    for (auto &command : pending) {
        if (command)
            command();
    }
}

void X11Capture::Impl::ioMain()
{
    detail::setThreadName("deskmesh-capture");
    detail::XErrorGuard guard;

    dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        finishStart(Status(StatusCode::Disconnected,
                           "cannot open X display " + detail::getEnv("DISPLAY")));
        return;
    }

    int eventBase = 0;
    int errorBase = 0;
    if (!XQueryExtension(dpy, "XInputExtension", &xiOpcode, &eventBase, &errorBase)) {
        finishStart(Status(StatusCode::NotSupported, "XInput2 extension is unavailable"));
        XCloseDisplay(dpy);
        dpy = nullptr;
        return;
    }

    int major = 2;
    int minor = 1;
    if (XIQueryVersion(dpy, &major, &minor) != Success) {
        finishStart(Status(StatusCode::NotSupported,
                           "XInput2 version 2.1 is required for raw events"));
        XCloseDisplay(dpy);
        dpy = nullptr;
        return;
    }

    int xkbOpcode = 0;
    int xkbErrorBase = 0;
    int xkbMajor = 1;
    int xkbMinor = 0;
    if (!XkbQueryExtension(dpy, &xkbOpcode, &xkbEventBase, &xkbErrorBase,
                           &xkbMajor, &xkbMinor)) {
        finishStart(Status(StatusCode::NotSupported, "XKB extension is unavailable"));
        XCloseDisplay(dpy);
        dpy = nullptr;
        return;
    }
    xkbAvailable = true;

    int xtestEventBase = 0;
    int xtestErrorBase = 0;
    int xtestMajor = 0;
    int xtestMinor = 0;
    xtestAvailable = XTestQueryExtension(dpy, &xtestEventBase, &xtestErrorBase,
                                         &xtestMajor, &xtestMinor);
    if (!xtestAvailable) {
        logMessage(LogLevel::Warning,
                   "XTest extension is unavailable; grab cleanup will synthesize "
                   "release events instead");
    }

    int randrErrorBase = 0;
    if (!XRRQueryExtension(dpy, &randrEventBase, &randrErrorBase))
        randrEventBase = 0;

    root = DefaultRootWindow(dpy);
    updateGeometry();

    capsMask = XkbKeysymToModifiers(dpy, XK_Caps_Lock);
    numMask = XkbKeysymToModifiers(dpy, XK_Num_Lock);
    scrollMask = XkbKeysymToModifiers(dpy, XK_Scroll_Lock);
    metaMask = XkbKeysymToModifiers(dpy, XK_Meta_L)
        | XkbKeysymToModifiers(dpy, XK_Meta_R);
    altGrMask = XkbKeysymToModifiers(dpy, XK_ISO_Level3_Shift)
        | XkbKeysymToModifiers(dpy, XK_Mode_switch);

    XkbSelectEvents(dpy, XkbUseCoreKbd,
                    XkbStateNotifyMask | XkbMapNotifyMask | XkbNewKeyboardNotifyMask,
                    XkbStateNotifyMask | XkbMapNotifyMask | XkbNewKeyboardNotifyMask);
    refreshXkbState();
    ioLockState = lockStateFromXkb();
    updateCachedLocks(ioLockState);

    if (randrEventBase != 0)
        XRRSelectInput(dpy, root, RRScreenChangeNotifyMask);

    selectRawEvents();
    updateCachedPointerFromServer();

    XFlush(dpy);
    running = true;
    finishStart(Status());

    const int displayFd = ConnectionNumber(dpy);
    while (!stopIo) {
        int processed = 0;
        while (XPending(dpy) > 0 && processed < 1024) {
            XEvent event;
            XNextEvent(dpy, &event);
            handleEvent(event);
            ++processed;
        }

        drainCommands();

        pollfd descriptors[2] = {};
        descriptors[0].fd = displayFd;
        descriptors[0].events = POLLIN;
        descriptors[1].fd = wakeFd[0];
        descriptors[1].events = POLLIN;

        const int result = ::poll(descriptors, 2, 50);
        if (result < 0 && errno != EINTR) {
            logMessage(LogLevel::Warning,
                       std::string("capture poll failed: ") + std::strerror(errno));
            break;
        }
        if (result > 0 && (descriptors[1].revents & POLLIN))
            drainWakePipe();
    }

    if (grabbed.load())
        doUngrab(savedPointerX, savedPointerY, GrabState::Ungrabbed);

    destroyGrabWindow();
    if (dpy) {
        XCloseDisplay(dpy);
        dpy = nullptr;
    }
    grabbed = false;
    running = false;
}

void X11Capture::Impl::selectRawEvents()
{
    if (!dpy)
        return;

    unsigned char mask[XIMaskLen(XI_LASTEVENT)] = {};
    XISetMask(mask, XI_RawKeyPress);
    XISetMask(mask, XI_RawKeyRelease);
    XISetMask(mask, XI_RawButtonPress);
    XISetMask(mask, XI_RawButtonRelease);
    XISetMask(mask, XI_RawMotion);

    XIEventMask eventMask{};
    eventMask.deviceid = XIAllMasterDevices;
    eventMask.mask_len = sizeof(mask);
    eventMask.mask = mask;
    XISelectEvents(dpy, root, &eventMask, 1);
    XFlush(dpy);
}

void X11Capture::Impl::deselectRawEvents()
{
    if (!dpy)
        return;

    unsigned char mask[XIMaskLen(XI_LASTEVENT)] = {};
    XIEventMask eventMask{};
    eventMask.deviceid = XIAllMasterDevices;
    eventMask.mask_len = sizeof(mask);
    eventMask.mask = mask;
    XISelectEvents(dpy, root, &eventMask, 1);
    XFlush(dpy);
}

void X11Capture::Impl::handleEvent(XEvent &event)
{
    if (event.type == GenericEvent) {
        XGenericEventCookie *cookie = &event.xcookie;
        if (cookie->extension != xiOpcode)
            return;
        if (!XGetEventData(dpy, cookie))
            return;

        if (!grabbed.load())
            handleRawEvent(event);

        XFreeEventData(dpy, cookie);
        return;
    }

    if (xkbEventBase != 0 && event.type == xkbEventBase) {
        XkbEvent *xkbEvent = reinterpret_cast<XkbEvent *>(&event);
        if (xkbEvent->any.xkb_type == XkbStateNotify) {
            xkbState.group = xkbEvent->state.group;
            xkbState.mods = xkbEvent->state.mods;
            xkbState.locked_mods = xkbEvent->state.locked_mods;
            ioLockState = lockStateFromXkb();
            updateCachedLocks(ioLockState);
        } else if (xkbEvent->any.xkb_type == XkbMapNotify
                   || xkbEvent->any.xkb_type == XkbNewKeyboardNotify) {
            refreshXkbState();
        }
        return;
    }

    if (randrEventBase != 0 && event.type == randrEventBase + RRScreenChangeNotify) {
        XRRUpdateConfiguration(&event);
        updateGeometry();
        return;
    }

    if (!grabbed.load())
        return;

    switch (event.type) {
    case detail::x11const::EvKeyPress:
    case detail::x11const::EvKeyRelease: {
        const bool pressed = event.type == detail::x11const::EvKeyPress;
        handleKey(static_cast<KeyCode>(event.xkey.keycode), pressed, false,
                  event.xkey.time);
        break;
    }
    case detail::x11const::EvButtonPress:
    case detail::x11const::EvButtonRelease: {
        const bool pressed = event.type == detail::x11const::EvButtonPress;
        handleButton(event.xbutton.button, pressed, event.xbutton.time);
        break;
    }
    case detail::x11const::EvMotionNotify:
        handleGrabMotion(event.xmotion);
        break;
    case detail::x11const::EvFocusOut:
        // With a PointerRoot focus model, warping the pointer into the
        // full-screen grab window can make the server report a pointer-follow
        // focus change (NotifyPointer) while the grab is still active.
        if (event.xfocus.detail == NotifyPointer)
            break;
        doUngrab(savedPointerX, savedPointerY, GrabState::Lost);
        break;
    case detail::x11const::EvMappingNotify:
        XRefreshKeyboardMapping(&event.xmapping);
        refreshXkbState();
        break;
    default:
        break;
    }
}

void X11Capture::Impl::handleRawEvent(XEvent &event)
{
    // While grabbed, only the grab window's core events are authoritative.
    // Some servers still deliver raw events for the XTEST virtual device
    // after XI_Raw* is deselected; forwarding them would duplicate input and
    // report absolute positions as deltas.
    if (grabbed.load())
        return;

    XGenericEventCookie *cookie = &event.xcookie;
    auto *raw = reinterpret_cast<XIRawEvent *>(cookie->data);

    switch (cookie->evtype) {
    case XI_RawKeyPress:
    case XI_RawKeyRelease: {
        if (raw->detail == 0)
            break;
        const bool pressed = cookie->evtype == XI_RawKeyPress;
        const bool repeat = (raw->flags & XIKeyRepeat) != 0;
        handleKey(static_cast<KeyCode>(raw->detail), pressed, repeat, raw->time);
        break;
    }
    case XI_RawButtonPress:
    case XI_RawButtonRelease: {
        const bool pressed = cookie->evtype == XI_RawButtonPress;
        handleButton(raw->detail, pressed, raw->time);
        break;
    }
    case XI_RawMotion:
        handleRawMotion(*raw);
        break;
    default:
        break;
    }
}

KeySym X11Capture::Impl::baseKeysym(KeyCode keycode, uint32_t group) const
{
    KeySym keysym = XkbKeycodeToKeysym(dpy, keycode, static_cast<int>(group), 0);
    if (keysym == NoSymbol)
        keysym = XkbKeycodeToKeysym(dpy, keycode, static_cast<int>(group), 1);
    if (keysym == NoSymbol)
        keysym = XkbKeycodeToKeysym(dpy, keycode, static_cast<int>(group), 2);
    return keysym;
}

uint32_t X11Capture::Impl::canonicalModifiers(unsigned int mods) const
{
    uint32_t modifiers = 0;
    if (mods & ShiftMask)
        modifiers |= ModifierShift;
    if (mods & ControlMask)
        modifiers |= ModifierControl;
    if (mods & Mod1Mask)
        modifiers |= ModifierAlt;
    if (mods & Mod4Mask)
        modifiers |= ModifierSuper;
    if (metaMask != 0 && metaMask != Mod1Mask && (mods & metaMask) != 0)
        modifiers |= ModifierMeta;
    if (altGrMask != 0 && altGrMask != Mod1Mask && altGrMask != Mod4Mask
        && (mods & altGrMask) != 0) {
        modifiers |= ModifierAltGr;
    }
    return modifiers;
}

LockState X11Capture::Impl::lockStateFromXkb() const
{
    LockState state;
    state.capsLock = capsMask != 0 && (xkbState.locked_mods & capsMask) != 0;
    state.numLock = numMask != 0 && (xkbState.locked_mods & numMask) != 0;
    state.scrollLock = scrollMask != 0 && (xkbState.locked_mods & scrollMask) != 0;
    state.group = static_cast<uint32_t>(xkbState.group);
    return state;
}

void X11Capture::Impl::refreshXkbState()
{
    if (!dpy || !xkbAvailable)
        return;
    XkbStateRec state{};
    if (XkbGetState(dpy, XkbUseCoreKbd, &state) == Success)
        xkbState = state;
}

void X11Capture::Impl::updateCachedLocks(const LockState &state)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    cachedLockState = state;
}

void X11Capture::Impl::updateCachedPointer(int x, int y, unsigned int buttonMask,
                                           bool isGrabbed)
{
    PointerState state;
    state.x = x;
    state.y = y;
    state.grabbed = isGrabbed;
    if (buttonMask & Button1Mask) state.buttons |= 1u << 0;
    if (buttonMask & Button2Mask) state.buttons |= 1u << 1;
    if (buttonMask & Button3Mask) state.buttons |= 1u << 2;
    if (buttonMask & Button4Mask) state.buttons |= 1u << 3;
    if (buttonMask & Button5Mask) state.buttons |= 1u << 4;
    for (const int button : pressedButtons) {
        if (button > 0 && button <= 32)
            state.buttons |= 1u << (button - 1);
    }

    std::lock_guard<std::mutex> lock(stateMutex);
    cachedPointerState = state;
}

void X11Capture::Impl::updateCachedPointerFromServer()
{
    int x = 0;
    int y = 0;
    unsigned int mask = 0;
    if (queryPointer(&x, &y, &mask))
        updateCachedPointer(x, y, mask, grabbed.load());
}

void X11Capture::Impl::handleKey(KeyCode keycode, bool pressed, bool repeatFlag,
                                 Time time)
{
    refreshXkbState();

    KeySym keysym = NoSymbol;
    if (!pressed) {
        const auto cached = pressedKeysyms.find(keycode);
        if (cached != pressedKeysyms.end())
            keysym = cached->second;
    }
    if (keysym == NoSymbol)
        keysym = baseKeysym(keycode, static_cast<uint32_t>(xkbState.group));
    if (keysym == NoSymbol) {
        logMessage(LogLevel::Warning,
                   "dropping key event for keycode " + std::to_string(keycode)
                       + " without a base keysym");
        return;
    }

    uint32_t modifiers = canonicalModifiers(xkbState.mods);
    LockState locks = lockStateFromXkb();

    // The XKB state may or may not reflect this very key event. Make the
    // modifier key's own press/release deterministic.
    uint32_t modifierBit = 0;
    switch (keysym) {
    case XK_Shift_L:
    case XK_Shift_R: modifierBit = ModifierShift; break;
    case XK_Control_L:
    case XK_Control_R: modifierBit = ModifierControl; break;
    case XK_Alt_L:
    case XK_Alt_R: modifierBit = ModifierAlt; break;
    case XK_Meta_L:
    case XK_Meta_R: modifierBit = ModifierMeta; break;
    case XK_Super_L:
    case XK_Super_R: modifierBit = ModifierSuper; break;
    case XK_ISO_Level3_Shift: modifierBit = ModifierAltGr; break;
    default: break;
    }
    if (modifierBit != 0) {
        if (pressed)
            modifiers |= modifierBit;
        else
            modifiers &= ~modifierBit;
    }

    // Lock state is read back from the server (XkbGetState) for every key
    // event, so a CapsLock/NumLock toggle is already reflected in `locks`.
    // Do not toggle it a second time here.

    const bool wasDown = pressedKeys.find(keycode) != pressedKeys.end();
    const bool isRepeat = pressed && (repeatFlag || wasDown);

    if (pressed) {
        pressedKeys.insert(keycode);
        pressedKeysyms[keycode] = keysym;
    } else {
        pressedKeys.erase(keycode);
        pressedKeysyms.erase(keycode);
    }

    ioLockState = locks;
    updateCachedLocks(locks);

    InputEvent input;
    input.type = pressed ? InputEvent::Type::KeyPress : InputEvent::Type::KeyRelease;
    input.keysym = static_cast<uint32_t>(keysym);
    input.modifiers = modifiers;
    input.lockState = locks;
    input.isRepeat = isRepeat;
    input.timestampUs = static_cast<uint64_t>(time) * 1000;

    int x = 0;
    int y = 0;
    unsigned int mask = 0;
    if (queryPointer(&x, &y, &mask)) {
        input.x = x;
        input.y = y;
        updateCachedPointer(x, y, mask, grabbed.load());
    }

    emit(input);
}

void X11Capture::Impl::handleButton(int button, bool pressed, Time time)
{
    refreshXkbState();

    const uint32_t modifiers = canonicalModifiers(xkbState.mods);
    const LockState locks = lockStateFromXkb();
    ioLockState = locks;
    updateCachedLocks(locks);

    int x = 0;
    int y = 0;
    unsigned int mask = 0;
    queryPointer(&x, &y, &mask);

    InputEvent input;
    input.x = x;
    input.y = y;
    input.timestampUs = static_cast<uint64_t>(time) * 1000;
    input.modifiers = modifiers;
    input.lockState = locks;

    if (button >= 4 && button <= 7) {
        // Wheel buttons are press/release pairs; expose one Wheel event and
        // swallow the release.
        if (!pressed)
            return;
        input.type = InputEvent::Type::Wheel;
        switch (button) {
        case 4: input.deltaY = 1; break;
        case 5: input.deltaY = -1; break;
        case 6: input.deltaX = -1; break;
        case 7: input.deltaX = 1; break;
        default: break;
        }
    } else {
        input.type = pressed ? InputEvent::Type::ButtonPress
                             : InputEvent::Type::ButtonRelease;
        input.button = button;
        if (pressed)
            pressedButtons.insert(button);
        else
            pressedButtons.erase(button);
    }

    updateCachedPointer(x, y, mask, grabbed.load());
    emit(input);
}

void X11Capture::Impl::handleRawMotion(const XIRawEvent &event)
{
    double dx = 0.0;
    double dy = 0.0;

    const unsigned char *mask = event.valuators.mask;
    const double *values = event.valuators.values;
    for (int index = 0; index < event.valuators.mask_len * 8; ++index) {
        if (!XIMaskIsSet(mask, index))
            continue;
        const double value = *values++;
        if (index == 0)
            dx = value;
        else if (index == 1)
            dy = value;
    }

    int x = 0;
    int y = 0;
    unsigned int buttonMask = 0;
    queryPointer(&x, &y, &buttonMask);

    InputEvent input;
    input.type = InputEvent::Type::PointerMotion;
    input.x = x;
    input.y = y;
    input.deltaX = static_cast<int32_t>(std::llround(dx));
    input.deltaY = static_cast<int32_t>(std::llround(dy));
    input.modifiers = canonicalModifiers(xkbState.mods);
    input.lockState = lockStateFromXkb();
    input.timestampUs = static_cast<uint64_t>(event.time) * 1000;
    updateCachedPointer(x, y, buttonMask, false);
    emit(input);

    checkEdges(x, y, input.timestampUs);
}

void X11Capture::Impl::handleGrabMotion(const XMotionEvent &event)
{
    if (event.send_event) {
        if (!discardingWarp) {
            discardingWarp = true;
            discardedMotions = 0;
        } else {
            discardingWarp = false;
            warpPending = false;
            discardedMotions = 0;
            lastMotionX = event.x_root;
            lastMotionY = event.y_root;
            updateCachedPointer(event.x_root, event.y_root, 0, true);
        }
        return;
    }

    if (discardingWarp) {
        if (++discardedMotions > kMaxDiscardedMotions) {
            logMessage(LogLevel::Warning,
                       "too many motion events while discarding a warp; resetting");
            discardingWarp = false;
            warpPending = false;
            discardedMotions = 0;
            lastMotionX = event.x_root;
            lastMotionY = event.y_root;
        }
        return;
    }

    // Every event generated before the recenter warp still carries a valid
    // delta relative to the previous event. Keep forwarding those deltas
    // while the warp is pending; only events bracketed by the warp sentinels
    // are discarded. Dropping out-of-box deltas here made fast pointer motion
    // lose most of its travel (and any motion larger than kCenterTolerance
    // vanish entirely), which felt like a severe loss of pointer
    // acceleration on the peer.
    const int deltaX = event.x_root - lastMotionX;
    const int deltaY = event.y_root - lastMotionY;
    lastMotionX = event.x_root;
    lastMotionY = event.y_root;

    InputEvent input;
    input.type = InputEvent::Type::PointerMotion;
    input.x = event.x_root;
    input.y = event.y_root;
    input.deltaX = deltaX;
    input.deltaY = deltaY;
    input.modifiers = canonicalModifiers(xkbState.mods);
    input.lockState = lockStateFromXkb();
    input.timestampUs = static_cast<uint64_t>(event.time) * 1000;

    const bool outsideCenter = std::abs(event.x_root - centerX) > kCenterTolerance
        || std::abs(event.y_root - centerY) > kCenterTolerance;
    if (outsideCenter && !warpPending) {
        warpPending = true;
        warpCursorSentinel(centerX, centerY);
    }

    updateCachedPointer(event.x_root, event.y_root, 0, true);

    if (deltaX != 0 || deltaY != 0)
        emit(input);
}

void X11Capture::Impl::sendMotionSentinel(int x, int y)
{
    if (!grabWindow)
        return;

    XEvent event{};
    event.type = detail::x11const::EvMotionNotify;
    event.xmotion.display = dpy;
    event.xmotion.window = grabWindow;
    event.xmotion.root = root;
    event.xmotion.subwindow = grabWindow;
    event.xmotion.time = CurrentTime;
    event.xmotion.x = x;
    event.xmotion.y = y;
    event.xmotion.x_root = x;
    event.xmotion.y_root = y;
    event.xmotion.state = 0;
    event.xmotion.is_hint = NotifyNormal;
    event.xmotion.same_screen = True;
    XSendEvent(dpy, grabWindow, False, 0, &event);
}

void X11Capture::Impl::warpCursorSentinel(int x, int y)
{
    if (!dpy)
        return;

    sendMotionSentinel(x, y);
    XWarpPointer(dpy, None, root, 0, 0, 0, 0, x, y);
    sendMotionSentinel(x, y);
    XSync(dpy, False);
}

void X11Capture::Impl::warpCursorPlain(int x, int y)
{
    if (!dpy)
        return;
    XWarpPointer(dpy, None, root, 0, 0, 0, 0, x, y);
    XSync(dpy, False);
    updateCachedPointerFromServer();
}

bool X11Capture::Impl::queryPointer(int *x, int *y, unsigned int *mask)
{
    if (!dpy)
        return false;

    Window rootReturn = 0;
    Window childReturn = 0;
    int rootX = 0;
    int rootY = 0;
    int windowX = 0;
    int windowY = 0;
    unsigned int buttons = 0;
    if (!XQueryPointer(dpy, root, &rootReturn, &childReturn, &rootX, &rootY,
                       &windowX, &windowY, &buttons)) {
        return false;
    }

    *x = rootX;
    *y = rootY;
    if (mask)
        *mask = buttons;
    return true;
}

void X11Capture::Impl::checkEdges(int x, int y, uint64_t timestampUs)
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

    const int thickness = config.thickness > 0 ? config.thickness : 1;
    const bool cornerExcludedHorizontal = config.cornerSize > 0
        && (y < config.cornerSize || y >= rootHeight - config.cornerSize);
    const bool cornerExcludedVertical = config.cornerSize > 0
        && (x < config.cornerSize || x >= rootWidth - config.cornerSize);

    if (edgeSuppress) {
        const int margin = thickness + kEdgeSuppressMargin;
        const bool clearlyOutside = x >= margin && x < rootWidth - margin
            && y >= margin && y < rootHeight - margin;
        if (!clearlyOutside)
            return;
        edgeSuppress = false;
    }

    Edge edge = Edge::NoEdge;
    if (config.left && x < thickness && !cornerExcludedHorizontal)
        edge = Edge::LeftEdge;
    else if (config.right && x >= rootWidth - thickness && !cornerExcludedHorizontal)
        edge = Edge::RightEdge;
    else if (config.top && y < thickness && !cornerExcludedVertical)
        edge = Edge::TopEdge;
    else if (config.bottom && y >= rootHeight - thickness && !cornerExcludedVertical)
        edge = Edge::BottomEdge;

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
    input.modifiers = canonicalModifiers(xkbState.mods);
    input.lockState = lockStateFromXkb();
    emit(input);
}

void X11Capture::Impl::emit(const InputEvent &event)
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

void X11Capture::Impl::emitGrab(GrabState state, const Status &status)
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

void X11Capture::Impl::updateGeometry()
{
    if (!dpy)
        return;
    XWindowAttributes attributes{};
    if (!XGetWindowAttributes(dpy, root, &attributes))
        return;
    rootWidth = attributes.width;
    rootHeight = attributes.height;
    if (grabWindow) {
        XMoveResizeWindow(dpy, grabWindow, 0, 0,
                          static_cast<unsigned int>(rootWidth),
                          static_cast<unsigned int>(rootHeight));
    }
}

Status X11Capture::Impl::createGrabWindow(const GrabOptions &options)
{
    XSetWindowAttributes attributes{};
    attributes.override_redirect = True;
    attributes.do_not_propagate_mask = 0;
    attributes.event_mask = KeyPressMask | KeyReleaseMask | ButtonPressMask
        | ButtonReleaseMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask
        | FocusChangeMask | StructureNotifyMask | PropertyChangeMask | KeymapStateMask;

    unsigned long mask = CWOverrideRedirect | CWEventMask | CWDontPropagate;
    if (options.hideCursor) {
        Pixmap bitmap = XCreatePixmap(dpy, root, 1, 1, 1);
        if (bitmap) {
            XGCValues values{};
            GC gc = XCreateGC(dpy, bitmap, 0, &values);
            if (gc) {
                XSetForeground(dpy, gc, 0);
                XFillRectangle(dpy, bitmap, gc, 0, 0, 1, 1);
                XFreeGC(dpy, gc);
            }
            XColor black{};
            black.red = 0;
            black.green = 0;
            black.blue = 0;
            black.flags = DoRed | DoGreen | DoBlue;
            blankCursor = XCreatePixmapCursor(dpy, bitmap, bitmap, &black, &black, 0, 0);
            XFreePixmap(dpy, bitmap);
        }
        if (blankCursor)
            attributes.cursor = blankCursor;
        else
            logMessage(LogLevel::Warning, "cannot create the blank grab cursor");
    }

    grabWindow = XCreateWindow(dpy, root, 0, 0,
                               static_cast<unsigned int>(rootWidth),
                               static_cast<unsigned int>(rootHeight), 0,
                               CopyFromParent, InputOnly, CopyFromParent, mask,
                               &attributes);
    if (!grabWindow)
        return Status(StatusCode::Internal, "cannot create the grab window");

    XMapRaised(dpy, grabWindow);
    XSync(dpy, False);
    return Status();
}

void X11Capture::Impl::destroyGrabWindow()
{
    if (!dpy)
        return;
    if (grabWindow) {
        XDestroyWindow(dpy, grabWindow);
        grabWindow = 0;
    }
    if (blankCursor) {
        XFreeCursor(dpy, blankCursor);
        blankCursor = 0;
    }
}

Status X11Capture::Impl::grabKeyboardAndPointer()
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    const unsigned int pointerMask = ButtonPressMask | ButtonReleaseMask
        | PointerMotionMask | EnterWindowMask | LeaveWindowMask | FocusChangeMask
        | StructureNotifyMask;

    while (true) {
        int result = XGrabKeyboard(dpy, grabWindow, True, GrabModeAsync,
                                   GrabModeAsync, CurrentTime);
        if (result != GrabSuccess) {
            if (std::chrono::steady_clock::now() >= deadline) {
                return Status(StatusCode::Conflict,
                              "cannot grab keyboard (XGrabKeyboard result "
                                  + std::to_string(result) + ")");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        // Pass the blank cursor to the grab itself: with None the cursor keeps
        // whatever was displayed when the grab started, so the recentering
        // warps are visible as a jittering pointer even though the grab window
        // has a blank cursor attribute.
        result = XGrabPointer(dpy, grabWindow, False, pointerMask, GrabModeAsync,
                              GrabModeAsync, grabWindow, blankCursor, CurrentTime);
        if (result == GrabSuccess)
            return Status();

        XUngrabKeyboard(dpy, CurrentTime);
        if (std::chrono::steady_clock::now() >= deadline) {
            return Status(StatusCode::Conflict,
                          "cannot grab pointer (XGrabPointer result "
                              + std::to_string(result) + ")");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

Status X11Capture::Impl::doGrab(const GrabOptions &options)
{
    if (!dpy)
        return Status(StatusCode::Disconnected, "display is closed");
    if (grabbed.load())
        return Status();

    if (!queryPointer(&savedPointerX, &savedPointerY, &savedButtonMask))
        return Status(StatusCode::Internal, "cannot query the pointer before grab");

    XGetInputFocus(dpy, &savedFocus, &savedFocusRevert);
    focusChanged = false;

    preGrabDownKeys.clear();
    char keymap[32] = {};
    XQueryKeymap(dpy, keymap);
    for (int keycode = 8; keycode < 256; ++keycode) {
        const int byteIndex = keycode / 8;
        const int bitIndex = keycode % 8;
        if (keymap[byteIndex] & (1 << bitIndex))
            preGrabDownKeys.insert(static_cast<KeyCode>(keycode));
    }

    pressedKeys.clear();
    pressedKeysyms.clear();
    pressedButtons.clear();
    for (int button = 1; button <= 5; ++button) {
        if (savedButtonMask & (1u << (button + 7)))
            pressedButtons.insert(button);
    }

    centerX = options.centerX >= 0 ? options.centerX : rootWidth / 2;
    centerY = options.centerY >= 0 ? options.centerY : rootHeight / 2;
    centerX = std::clamp(centerX, 0, std::max(0, rootWidth - 1));
    centerY = std::clamp(centerY, 0, std::max(0, rootHeight - 1));
    // Start from the pre-grab pointer position, not the warp target. A core
    // motion event already queued at the edge can be delivered before the
    // sentinel warp bracket; using the centre as the baseline turned that
    // event into a delta of the full screen width toward the peer, which
    // pushed the remote pointer straight out of bounds (dx=1919 on a 4K
    // screen). The sentinel updates the baseline to the centre afterwards.
    lastMotionX = savedPointerX;
    lastMotionY = savedPointerY;
    discardingWarp = false;
    warpPending = false;
    discardedMotions = 0;

    Status status = createGrabWindow(options);
    if (!status) {
        destroyGrabWindow();
        emitGrab(GrabState::Failed, status);
        return status;
    }

    status = grabKeyboardAndPointer();
    if (!status) {
        XUngrabPointer(dpy, CurrentTime);
        XUngrabKeyboard(dpy, CurrentTime);
        restoreFocus();
        destroyGrabWindow();
        emitGrab(GrabState::Failed, status);
        return status;
    }

    Bool supported = False;
    XkbSetDetectableAutoRepeat(dpy, True, &supported);
    autoRepeatSupported = supported;
    if (!supported) {
        logMessage(LogLevel::Warning,
                   "server does not support detectable auto-repeat; "
                   "isRepeat will stay false");
    }

    if (!options.preserveFocus) {
        XSetInputFocus(dpy, grabWindow, RevertToPointerRoot, CurrentTime);
        XSync(dpy, False);
        focusChanged = true;
    }

    deselectRawEvents();
    grabbed = true;
    refreshXkbState();
    ioLockState = lockStateFromXkb();
    updateCachedLocks(ioLockState);
    warpPending = true;
    warpCursorSentinel(centerX, centerY);
    // Keep the baseline at the pre-grab pointer position until the warp
    // sentinel arrives: motion events already queued ahead of the sentinel
    // still describe movement from that position, and re-anchoring on the
    // centre too early would turn them into a full-screen jump.
    updateCachedPointer(centerX, centerY, 0, true);
    lastEdge = Edge::NoEdge;
    edgeSuppress = false;
    emitGrab(GrabState::Grabbed, Status());
    return Status();
}

void X11Capture::Impl::restoreFocus()
{
    if (!dpy || !focusChanged)
        return;
    if (savedFocus != 0 && savedFocus != None)
        XSetInputFocus(dpy, savedFocus, savedFocusRevert, CurrentTime);
    XSync(dpy, False);
    focusChanged = false;
}

void X11Capture::Impl::releasePressedInput()
{
    if (!dpy)
        return;

    std::unordered_set<KeyCode> keys = pressedKeys;
    keys.insert(preGrabDownKeys.begin(), preGrabDownKeys.end());

    if (xtestAvailable) {
        for (const KeyCode keycode : keys)
            XTestFakeKeyEvent(dpy, keycode, False, CurrentTime);
        for (const int button : pressedButtons)
            XTestFakeButtonEvent(dpy, static_cast<unsigned int>(button), False,
                                 CurrentTime);
        XSync(dpy, False);
    } else {
        // Without XTest we can at least deliver release events to the restored
        // focus window. The server-side logical key state may remain set.
        Window target = savedFocus;
        if (target == 0 || target == None || target == PointerRoot)
            target = root;
        for (const KeyCode keycode : keys) {
            XEvent event{};
            event.type = detail::x11const::EvKeyRelease;
            event.xkey.display = dpy;
            event.xkey.window = target;
            event.xkey.root = root;
            event.xkey.keycode = keycode;
            event.xkey.same_screen = True;
            XSendEvent(dpy, target, True, KeyReleaseMask, &event);
        }
        for (const int button : pressedButtons) {
            XEvent event{};
            event.type = detail::x11const::EvButtonRelease;
            event.xbutton.display = dpy;
            event.xbutton.window = target;
            event.xbutton.root = root;
            event.xbutton.button = static_cast<unsigned int>(button);
            event.xbutton.same_screen = True;
            XSendEvent(dpy, target, True, ButtonReleaseMask, &event);
        }
        XSync(dpy, False);
    }

    pressedKeys.clear();
    pressedKeysyms.clear();
    preGrabDownKeys.clear();
    pressedButtons.clear();
}

Status X11Capture::Impl::doUngrab(int returnX, int returnY, GrabState state)
{
    if (!dpy)
        return Status(StatusCode::Disconnected, "display is closed");
    if (!grabbed.load())
        return Status();

    grabbed = false;

    XUngrabPointer(dpy, CurrentTime);
    XUngrabKeyboard(dpy, CurrentTime);
    restoreFocus();
    releasePressedInput();

    Bool supported = False;
    XkbSetDetectableAutoRepeat(dpy, False, &supported);
    autoRepeatSupported = false;

    returnX = std::clamp(returnX, 0, std::max(0, rootWidth - 1));
    returnY = std::clamp(returnY, 0, std::max(0, rootHeight - 1));
    warpCursorSentinel(returnX, returnY);

    destroyGrabWindow();
    selectRawEvents();
    XSync(dpy, False);

    lastMotionX = returnX;
    lastMotionY = returnY;
    warpPending = false;
    discardingWarp = false;
    discardedMotions = 0;
    lastEdge = Edge::NoEdge;
    edgeSuppress = true;
    refreshXkbState();
    ioLockState = lockStateFromXkb();
    updateCachedLocks(ioLockState);
    updateCachedPointerFromServer();

    emitGrab(state, Status());
    return Status();
}

} // namespace

namespace x11 {

std::unique_ptr<IInputCapture> createCapture()
{
    return std::make_unique<X11Capture>();
}

} // namespace x11
} // namespace deskmesh
