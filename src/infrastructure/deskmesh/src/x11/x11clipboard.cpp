// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xfixes.h>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "x11prelude.h"

#include "common/util.h"
#include "common/x11util.h"
#include "deskmesh/clipboard.h"
#include "deskmesh/log.h"
#include "x11backend.h"

namespace deskmesh {
namespace {

constexpr size_t kIncrThreshold = 256 * 1024;
constexpr size_t kIncrChunk = 64 * 1024;
constexpr size_t kMaxTransferBytes = 64 * 1024 * 1024;
constexpr int kTransferTimeoutMs = 5000;
constexpr int kCommandTimeoutMs = 8000;

bool iequals(const std::string &a, const std::string &b)
{
    return detail::toLowerAscii(a) == detail::toLowerAscii(b);
}

bool isTextMime(const std::string &mime)
{
    const std::string lowered = detail::toLowerAscii(mime);
    return lowered == "text/plain" || lowered == "text/plain;charset=utf-8"
        || lowered.rfind("text/", 0) == 0;
}

// XGetWindowProperty returns format=32 data as an array of longs (8 bytes on
// LP64), not as packed 4-byte values. Normalise it to little-endian 4-byte
// units so callers can memcpy Atom/uint32_t out of the buffer.
void copyPropertyData(const unsigned char *raw, unsigned long count, int format,
                      std::vector<uint8_t> *out)
{
    out->clear();
    if (!raw || count == 0)
        return;

    if (format == 32) {
        out->resize(count * sizeof(uint32_t));
        const long *values = reinterpret_cast<const long *>(raw);
        for (unsigned long i = 0; i < count; ++i) {
            const uint32_t value = static_cast<uint32_t>(values[i]);
            std::memcpy(out->data() + i * sizeof(uint32_t), &value, sizeof(value));
        }
    } else if (format == 16) {
        out->resize(count * sizeof(uint16_t));
        std::memcpy(out->data(), raw, out->size());
    } else {
        out->assign(raw, raw + count);
    }
}

bool selectionIndex(ClipboardSelection selection, size_t *index)
{
    if (!index)
        return false;
    switch (selection) {
    case ClipboardSelection::Clipboard:
        *index = 0;
        return true;
    case ClipboardSelection::Primary:
        *index = 1;
        return true;
    }
    return false;
}

const char *selectionName(ClipboardSelection selection)
{
    return selection == ClipboardSelection::Primary ? "PRIMARY" : "CLIPBOARD";
}

class X11Clipboard final : public IClipboard, public IClipboardSelection {
public:
    X11Clipboard();
    ~X11Clipboard() override;

    Status start() override;
    void stop() override;

    std::vector<std::string> mimeTypes() const override;
    std::vector<uint8_t> read(const std::string &mime) override;
    Status write(const std::string &mime, const std::vector<uint8_t> &data) override;
    void setCallback(std::function<void()> callback) override;

    std::vector<std::string> mimeTypes(ClipboardSelection selection) const override;
    std::vector<uint8_t> read(ClipboardSelection selection,
                              const std::string &mime) override;
    Status write(ClipboardSelection selection, const std::string &mime,
                 const std::vector<uint8_t> &data) override;
    void setCallback(ClipboardSelection selection,
                     std::function<void()> callback) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct X11Clipboard::Impl {
    // ---- command plumbing -------------------------------------------------
    std::mutex commandMutex;
    std::condition_variable commandCv;
    std::deque<std::function<void()>> commands;

    std::atomic<bool> stopIo{false};
    std::atomic<bool> stopCallback{false};
    std::thread ioThread;
    std::thread callbackThread;

    std::mutex readyMutex;
    std::condition_variable readyCv;
    bool ready = false;
    Status startStatus{StatusCode::Internal, "clipboard worker did not start"};

    // ---- callback dispatch ------------------------------------------------
    std::mutex callbackMutex;
    std::array<std::function<void()>, 2> callbacks;
    std::mutex signalMutex;
    std::condition_variable signalCv;
    std::set<ClipboardSelection> callbackPending;

    // ---- IO-thread state --------------------------------------------------
    Display *dpy = nullptr;
    Window root = 0;
    Window window = 0;
    int wakePipe[2] = {-1, -1};
    int xfixesEventBase = 0;

    Atom aClipboard = None;
    Atom aPrimary = None;
    Atom aTargets = None;
    Atom aMultiple = None;
    Atom aTimestamp = None;
    Atom aIncr = None;
    Atom aUtf8 = None;
    Atom aText = None;
    Atom aString = None;
    Atom aTextPlain = None;
    Atom aTextPlainUtf8 = None;
    Atom aImagePng = None;
    Atom aUriList = None;
    Atom aGnomeCopied = None;
    Atom aProp = None;
    Atom aTimeProp = None;

    struct SelectionContext {
        ClipboardSelection selection = ClipboardSelection::Clipboard;
        Atom atom = None;
        bool owning = false;
        std::string ownedMime;
        std::vector<uint8_t> ownedData;
        Atom ownedMimeAtom = None;
        Time ownershipTime = CurrentTime;
    };
    std::array<SelectionContext, 2> selections;

    struct IncrOut {
        ClipboardSelection selection = ClipboardSelection::Clipboard;
        Window requestor = 0;
        Atom property = None;
        Atom type = None;
        std::vector<uint8_t> data;
        size_t offset = 0;
    };
    // Keyed by (requestor window, property atom): two clients may use the same
    // property name concurrently. The selection tag lets a single map hold
    // transfers for both CLIPBOARD and PRIMARY without mixing their data.
    std::map<std::pair<Window, Atom>, IncrOut> incrOut;

    struct PendingNotify {
        bool seen = false;
        Atom selection = None;
        Atom target = None;
        Atom property = None;
        Time time = CurrentTime;
    };
    PendingNotify pendingNotify;

    struct PropertyEvent {
        Atom atom = None;
        bool newValue = false;
        Time time = CurrentTime;
    };
    std::deque<PropertyEvent> propertyEvents;

    // ---- lifecycle --------------------------------------------------------
    Status start();
    void stop();
    void ioMain();
    void callbackMain();
    void finishStart(const Status &status);
    void wakeIo();

    template <typename T>
    bool runOnIo(std::function<T()> task, T *result, int timeoutMs);

    // ---- event handling ---------------------------------------------------
    void processCommands();
    void handleEvent(XEvent &event);
    void handleSelectionRequest(const XSelectionRequestEvent &request);
    void handleSelectionNotify(const XSelectionEvent &event);
    void handlePropertyNotify(const XPropertyEvent &event);
    void handleXfixesSelection(const XFixesSelectionNotifyEvent &event);

    bool pumpUntil(const std::function<bool()> &predicate, int timeoutMs);
    bool waitForProperty(Atom atom, bool newValue, Time *time, int timeoutMs);
    Time serverTime();

    SelectionContext *contextForSelection(ClipboardSelection selection);
    SelectionContext *contextForAtom(Atom atom);
    static void clearContext(SelectionContext &context);
    void removeIncrForSelection(ClipboardSelection selection);

    // ---- serving ----------------------------------------------------------
    std::vector<Atom> supportedTargets(const SelectionContext &context) const;
    bool dataForTarget(const SelectionContext &context, Atom target, Atom *type,
                       const std::vector<uint8_t> **data) const;
    bool sendData(const SelectionContext &context, Window requestor, Atom property,
                  Atom type, const std::vector<uint8_t> &data);
    bool serveMultiple(const SelectionContext &context,
                       const XSelectionRequestEvent &request, Atom property);
    void sendSelectionNotify(const XSelectionEvent &event);
    long maxRequestBytes() const;

    // ---- converting -------------------------------------------------------
    std::vector<Atom> targetsForMime(const std::string &mime);
    Status convert(const SelectionContext &context, Atom target,
                   std::vector<uint8_t> *out);
    Status readIncrementally(std::vector<uint8_t> *out);
    bool localRead(const SelectionContext &context, const std::string &mime,
                   std::vector<uint8_t> *out) const;

    void queueCallback(ClipboardSelection selection);
};

// ---------------------------------------------------------------------------
// lifecycle
// ---------------------------------------------------------------------------

X11Clipboard::X11Clipboard()
    : impl_(std::make_unique<Impl>())
{
}

X11Clipboard::~X11Clipboard()
{
    stop();
}

Status X11Clipboard::start()
{
    return impl_->start();
}

void X11Clipboard::stop()
{
    impl_->stop();
}

Status X11Clipboard::Impl::start()
{
    if (ioThread.joinable())
        return Status();

    stopIo = false;
    stopCallback = false;
    ready = false;
    startStatus = Status(StatusCode::Internal, "clipboard worker did not start");
    {
        std::lock_guard<std::mutex> lock(signalMutex);
        callbackPending.clear();
    }

    ioThread = std::thread([this] { ioMain(); });

    {
        std::unique_lock<std::mutex> lock(readyMutex);
        if (!readyCv.wait_for(lock, std::chrono::seconds(5), [this] { return ready; })) {
            stopIo = true;
            wakeIo();
            lock.unlock();
            ioThread.join();
            return Status(StatusCode::Disconnected, "clipboard worker startup timed out");
        }
    }

    if (!startStatus) {
        stopIo = true;
        wakeIo();
        if (ioThread.joinable())
            ioThread.join();
        return startStatus;
    }

    callbackThread = std::thread([this] { callbackMain(); });
    return Status();
}

void X11Clipboard::Impl::stop()
{
    if (ioThread.joinable()) {
        stopIo = true;
        wakeIo();
        ioThread.join();
    }

    if (callbackThread.joinable()) {
        {
            std::lock_guard<std::mutex> lock(signalMutex);
            stopCallback = true;
        }
        signalCv.notify_all();
        callbackThread.join();
    }

    stopIo = false;
    stopCallback = false;
    ready = false;
}

void X11Clipboard::Impl::finishStart(const Status &status)
{
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        startStatus = status;
        ready = true;
    }
    readyCv.notify_all();
}

void X11Clipboard::Impl::wakeIo()
{
    detail::writeWakeByte(wakePipe[1]);
}

void X11Clipboard::Impl::ioMain()
{
    detail::setThreadName("ishare-clip-io");
    detail::XErrorGuard guard;

    dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        finishStart(Status(StatusCode::Disconnected,
                           "cannot open X display " + detail::getEnv("DISPLAY")));
        return;
    }

    int errorBase = 0;
    if (!XFixesQueryExtension(dpy, &xfixesEventBase, &errorBase)) {
        finishStart(Status(StatusCode::NotSupported, "XFixes extension is unavailable"));
        XCloseDisplay(dpy);
        dpy = nullptr;
        return;
    }

    root = DefaultRootWindow(dpy);
    window = XCreateWindow(dpy, root, 0, 0, 1, 1, 0, 0, InputOnly, CopyFromParent, 0,
                           nullptr);
    if (window == 0) {
        finishStart(Status(StatusCode::Internal, "cannot create clipboard window"));
        XCloseDisplay(dpy);
        dpy = nullptr;
        return;
    }

    XSelectInput(dpy, window, PropertyChangeMask);

    aClipboard = XInternAtom(dpy, "CLIPBOARD", False);
    aPrimary = XInternAtom(dpy, "PRIMARY", False);
    aTargets = XInternAtom(dpy, "TARGETS", False);
    aMultiple = XInternAtom(dpy, "MULTIPLE", False);
    aTimestamp = XInternAtom(dpy, "TIMESTAMP", False);
    aIncr = XInternAtom(dpy, "INCR", False);
    aUtf8 = XInternAtom(dpy, "UTF8_STRING", False);
    aText = XInternAtom(dpy, "TEXT", False);
    aString = XInternAtom(dpy, "STRING", False);
    aTextPlain = XInternAtom(dpy, "text/plain", False);
    aTextPlainUtf8 = XInternAtom(dpy, "text/plain;charset=utf-8", False);
    aImagePng = XInternAtom(dpy, "image/png", False);
    aUriList = XInternAtom(dpy, "text/uri-list", False);
    aGnomeCopied = XInternAtom(dpy, "x-special/gnome-copied-files", False);
    aProp = XInternAtom(dpy, "DESKMESH_SELECTION", False);
    aTimeProp = XInternAtom(dpy, "DESKMESH_TIME", False);

    selections[0] = SelectionContext{};
    selections[0].selection = ClipboardSelection::Clipboard;
    selections[0].atom = aClipboard;
    selections[1] = SelectionContext{};
    selections[1].selection = ClipboardSelection::Primary;
    selections[1].atom = aPrimary;

    const int selectionMask = XFixesSetSelectionOwnerNotifyMask
        | XFixesSelectionWindowDestroyNotifyMask
        | XFixesSelectionClientCloseNotifyMask;
    XFixesSelectSelectionInput(dpy, root, aClipboard, selectionMask);
    XFixesSelectSelectionInput(dpy, root, aPrimary, selectionMask);

    if (::pipe2(wakePipe, O_CLOEXEC | O_NONBLOCK) != 0) {
        finishStart(Status(StatusCode::Internal, "cannot create clipboard wake pipe"));
        XDestroyWindow(dpy, window);
        XCloseDisplay(dpy);
        dpy = nullptr;
        return;
    }

    XFlush(dpy);
    finishStart(Status());

    while (!stopIo) {
        processCommands();

        int processed = 0;
        while (XPending(dpy) > 0 && processed < 1024) {
            XEvent event;
            XNextEvent(dpy, &event);
            handleEvent(event);
            ++processed;
        }

        pollfd descriptors[2] = {};
        descriptors[0].fd = ConnectionNumber(dpy);
        descriptors[0].events = POLLIN;
        descriptors[1].fd = wakePipe[0];
        descriptors[1].events = POLLIN;
        (void)::poll(descriptors, 2, 50);

        if (descriptors[1].revents & POLLIN) {
            char buffer[64];
            while (::read(wakePipe[0], buffer, sizeof(buffer)) > 0) {
            }
        }
    }

    incrOut.clear();
    for (SelectionContext &context : selections) {
        clearContext(context);
        context.atom = None;
    }
    aClipboard = None;
    aPrimary = None;

    if (wakePipe[0] >= 0) {
        ::close(wakePipe[0]);
        ::close(wakePipe[1]);
        wakePipe[0] = wakePipe[1] = -1;
    }

    XDestroyWindow(dpy, window);
    XCloseDisplay(dpy);
    dpy = nullptr;
    window = 0;
}

X11Clipboard::Impl::SelectionContext *X11Clipboard::Impl::contextForSelection(
    ClipboardSelection selection)
{
    size_t index = 0;
    if (!selectionIndex(selection, &index))
        return nullptr;
    return &selections[index];
}

X11Clipboard::Impl::SelectionContext *X11Clipboard::Impl::contextForAtom(Atom atom)
{
    if (atom == None)
        return nullptr;
    for (SelectionContext &context : selections) {
        if (context.atom == atom)
            return &context;
    }
    return nullptr;
}

void X11Clipboard::Impl::clearContext(SelectionContext &context)
{
    context.owning = false;
    context.ownedMime.clear();
    context.ownedData.clear();
    context.ownedMimeAtom = None;
    context.ownershipTime = CurrentTime;
}

void X11Clipboard::Impl::removeIncrForSelection(ClipboardSelection selection)
{
    for (auto it = incrOut.begin(); it != incrOut.end();) {
        if (it->second.selection == selection)
            it = incrOut.erase(it);
        else
            ++it;
    }
}

void X11Clipboard::Impl::callbackMain()
{
    detail::setThreadName("ishare-clip-cb");

    while (true) {
        std::set<ClipboardSelection> pending;
        {
            std::unique_lock<std::mutex> lock(signalMutex);
            signalCv.wait(lock, [this] {
                return stopCallback || !callbackPending.empty();
            });
            if (stopCallback)
                return;
            pending.swap(callbackPending);
        }

        for (ClipboardSelection selection : pending) {
            std::function<void()> current;
            {
                size_t index = 0;
                std::lock_guard<std::mutex> callbackLock(callbackMutex);
                if (selectionIndex(selection, &index))
                    current = callbacks[index];
            }
            if (!current)
                continue;

            try {
                current();
            } catch (...) {
                logMessage(LogLevel::Error,
                           "clipboard callback threw an exception");
            }
        }
    }
}

template <typename T>
bool X11Clipboard::Impl::runOnIo(std::function<T()> task, T *result, int timeoutMs)
{
    auto packaged = std::make_shared<std::packaged_task<T()>>(std::move(task));
    std::future<T> future = packaged->get_future();

    {
        std::lock_guard<std::mutex> lock(commandMutex);
        if (stopIo || !ioThread.joinable() || !dpy)
            return false;
        commands.emplace_back([packaged] { (*packaged)(); });
    }

    commandCv.notify_one();
    wakeIo();

    if (future.wait_for(std::chrono::milliseconds(timeoutMs)) != std::future_status::ready)
        return false;

    *result = future.get();
    return true;
}

void X11Clipboard::Impl::processCommands()
{
    std::deque<std::function<void()>> pending;
    {
        std::lock_guard<std::mutex> lock(commandMutex);
        pending.swap(commands);
    }

    for (auto &command : pending) {
        if (stopIo)
            break;
        command();
    }
}

// ---------------------------------------------------------------------------
// public operations
// ---------------------------------------------------------------------------

void X11Clipboard::setCallback(std::function<void()> callback)
{
    setCallback(ClipboardSelection::Clipboard, std::move(callback));
}

void X11Clipboard::setCallback(ClipboardSelection selection,
                               std::function<void()> callback)
{
    size_t index = 0;
    if (!selectionIndex(selection, &index))
        return;

    std::lock_guard<std::mutex> lock(impl_->callbackMutex);
    impl_->callbacks[index] = std::move(callback);
}

std::vector<std::string> X11Clipboard::mimeTypes() const
{
    return mimeTypes(ClipboardSelection::Clipboard);
}

std::vector<std::string> X11Clipboard::mimeTypes(ClipboardSelection selection) const
{
    std::vector<std::string> result;
    size_t selectionSlot = 0;
    if (!selectionIndex(selection, &selectionSlot))
        return result;

    const bool ok = impl_->runOnIo<std::vector<std::string>>(
        [this, selection] {
            if (!impl_->dpy)
                return std::vector<std::string>{};

            const auto *context = impl_->contextForSelection(selection);
            if (!context)
                return std::vector<std::string>{};

            if (context->owning) {
                std::vector<std::string> local;
                if (isTextMime(context->ownedMime)) {
                    local.push_back("text/plain;charset=utf-8");
                    local.push_back("text/plain");
                } else {
                    local.push_back(context->ownedMime);
                }
                return local;
            }

            std::vector<uint8_t> data;
            const Status status = impl_->convert(*context, impl_->aTargets, &data);
            if (!status) {
                logMessage(LogLevel::Debug,
                           std::string(selectionName(selection))
                               + " TARGETS query failed: " + status.message);
                return std::vector<std::string>{};
            }
            if (data.size() % sizeof(uint32_t) != 0)
                return std::vector<std::string>{};

            std::vector<std::string> mimes;
            auto addUnique = [&mimes](const std::string &mime) {
                if (std::find(mimes.begin(), mimes.end(), mime) == mimes.end())
                    mimes.push_back(mime);
            };

            const size_t count = data.size() / sizeof(uint32_t);
            for (size_t i = 0; i < count; ++i) {
                uint32_t atomValue = 0;
                std::memcpy(&atomValue, data.data() + i * sizeof(uint32_t),
                            sizeof(atomValue));
                const Atom atom = atomValue;

                if (atom == impl_->aUtf8 || atom == impl_->aTextPlainUtf8) {
                    addUnique("text/plain;charset=utf-8");
                } else if (atom == impl_->aString || atom == impl_->aText
                           || atom == impl_->aTextPlain) {
                    addUnique("text/plain");
                } else if (atom == impl_->aImagePng) {
                    addUnique("image/png");
                } else if (atom == impl_->aUriList) {
                    addUnique("text/uri-list");
                } else if (atom == impl_->aGnomeCopied) {
                    addUnique("x-special/gnome-copied-files");
                } else if (atom != impl_->aTargets && atom != impl_->aMultiple
                           && atom != impl_->aTimestamp && atom != impl_->aIncr) {
                    char *name = XGetAtomName(impl_->dpy, atom);
                    if (name) {
                        const std::string candidate(name);
                        if (candidate.find('/') != std::string::npos)
                            addUnique(candidate);
                        XFree(name);
                    }
                }
            }
            return mimes;
        },
        &result, kCommandTimeoutMs);

    if (!ok) {
        logMessage(LogLevel::Debug,
                   std::string(selectionName(selection))
                       + " mimeTypes request timed out");
    }
    return result;
}

std::vector<uint8_t> X11Clipboard::read(const std::string &mime)
{
    return read(ClipboardSelection::Clipboard, mime);
}

std::vector<uint8_t> X11Clipboard::read(ClipboardSelection selection,
                                        const std::string &mime)
{
    std::vector<uint8_t> result;
    size_t selectionSlot = 0;
    if (!selectionIndex(selection, &selectionSlot))
        return result;

    const bool ok = impl_->runOnIo<std::vector<uint8_t>>(
        [this, selection, mime] {
            std::vector<uint8_t> data;
            if (!impl_->dpy)
                return data;

            const auto *context = impl_->contextForSelection(selection);
            if (!context)
                return data;

            if (context->owning) {
                if (impl_->localRead(*context, mime, &data))
                    return data;
                logMessage(LogLevel::Debug,
                           std::string(selectionName(selection))
                               + " read: locally owned selection has no payload for "
                               + mime);
                return data;
            }

            for (Atom target : impl_->targetsForMime(mime)) {
                const Status status = impl_->convert(*context, target, &data);
                if (status)
                    return data;
                if (status.code == StatusCode::Disconnected) {
                    logMessage(LogLevel::Warning,
                               std::string(selectionName(selection))
                                   + " read failed: " + status.message);
                    return std::vector<uint8_t>{};
                }
                logMessage(LogLevel::Debug,
                           std::string(selectionName(selection))
                               + " target conversion failed: " + status.message);
            }

            logMessage(LogLevel::Debug,
                       std::string(selectionName(selection))
                           + " read: no owner data for MIME type " + mime);
            return data;
        },
        &result, kCommandTimeoutMs);

    if (!ok) {
        logMessage(LogLevel::Debug,
                   std::string(selectionName(selection))
                       + " read request timed out");
    }
    return result;
}

Status X11Clipboard::write(const std::string &mime,
                           const std::vector<uint8_t> &data)
{
    return write(ClipboardSelection::Clipboard, mime, data);
}

Status X11Clipboard::write(ClipboardSelection selection, const std::string &mime,
                           const std::vector<uint8_t> &data)
{
    size_t selectionSlot = 0;
    if (!selectionIndex(selection, &selectionSlot)) {
        return Status(StatusCode::InvalidArgument, "unknown clipboard selection");
    }

    Status result(StatusCode::Disconnected, "clipboard write request was not executed");
    const bool ok = impl_->runOnIo<Status>(
        [this, selection, mime, data]() -> Status {
            if (mime.empty())
                return Status(StatusCode::InvalidArgument, "MIME type must not be empty");
            if (!impl_->dpy)
                return Status(StatusCode::Disconnected, "clipboard is not started");

            auto *context = impl_->contextForSelection(selection);
            if (!context)
                return Status(StatusCode::Internal, "unknown clipboard selection");

            const Atom mimeAtom = XInternAtom(impl_->dpy, mime.c_str(), False);
            const Time timestamp = impl_->serverTime();

            context->owning = true;
            context->ownedMime = mime;
            context->ownedData = data;
            context->ownedMimeAtom = mimeAtom;
            context->ownershipTime = timestamp;
            impl_->removeIncrForSelection(selection);

            XSetSelectionOwner(impl_->dpy, context->atom, impl_->window, timestamp);
            XFlush(impl_->dpy);

            if (XGetSelectionOwner(impl_->dpy, context->atom) != impl_->window) {
                impl_->clearContext(*context);
                impl_->removeIncrForSelection(selection);
                return Status(StatusCode::Internal,
                              std::string("failed to acquire ")
                                  + selectionName(selection) + " ownership");
            }

            return Status();
        },
        &result, kCommandTimeoutMs);

    if (!ok)
        return Status(StatusCode::Disconnected, "clipboard write request timed out");
    return result;
}

// ---------------------------------------------------------------------------
// event handling
// ---------------------------------------------------------------------------

void X11Clipboard::Impl::handleEvent(XEvent &event)
{
    if (event.type == xfixesEventBase + XFixesSelectionNotify) {
        handleXfixesSelection(*reinterpret_cast<XFixesSelectionNotifyEvent *>(&event));
        return;
    }

    switch (event.type) {
    case detail::x11const::EvSelectionRequest:
        handleSelectionRequest(event.xselectionrequest);
        break;
    case detail::x11const::EvSelectionNotify:
        handleSelectionNotify(event.xselection);
        break;
    case detail::x11const::EvPropertyNotify:
        handlePropertyNotify(event.xproperty);
        break;
    case detail::x11const::EvSelectionClear:
        if (SelectionContext *context =
                contextForAtom(event.xselectionclear.selection)) {
            clearContext(*context);
            removeIncrForSelection(context->selection);
        }
        break;
    default:
        break;
    }
}

void X11Clipboard::Impl::handleSelectionRequest(const XSelectionRequestEvent &request)
{
    XSelectionEvent notify{};
    notify.type = detail::x11const::EvSelectionNotify;
    notify.send_event = True;
    notify.display = dpy;
    notify.requestor = request.requestor;
    notify.selection = request.selection;
    notify.target = request.target;
    notify.time = request.time;
    notify.property = None;

    const Atom property = request.property == None ? request.target : request.property;

    SelectionContext *context = contextForAtom(request.selection);
    if (context && context->owning) {
        if (request.target == aTargets) {
            const std::vector<Atom> targets = supportedTargets(*context);
            XChangeProperty(dpy, request.requestor, property, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char *>(targets.data()),
                            static_cast<int>(targets.size()));
            notify.property = property;
        } else if (request.target == aTimestamp) {
            const uint32_t timestamp = static_cast<uint32_t>(context->ownershipTime);
            XChangeProperty(dpy, request.requestor, property, XA_INTEGER, 32,
                            PropModeReplace,
                            reinterpret_cast<const unsigned char *>(&timestamp), 1);
            notify.property = property;
        } else if (request.target == aMultiple) {
            if (serveMultiple(*context, request, property))
                notify.property = property;
        } else {
            Atom type = None;
            const std::vector<uint8_t> *data = nullptr;
            if (dataForTarget(*context, request.target, &type, &data)
                && sendData(*context, request.requestor, property, type, *data)) {
                notify.property = property;
            }
        }
    }

    sendSelectionNotify(notify);
    XFlush(dpy);
}

void X11Clipboard::Impl::sendSelectionNotify(const XSelectionEvent &event)
{
    XEvent outgoing;
    std::memset(&outgoing, 0, sizeof(outgoing));
    outgoing.xselection = event;
    outgoing.xselection.type = detail::x11const::EvSelectionNotify;
    outgoing.xselection.send_event = True;
    outgoing.xselection.display = dpy;

    XSendEvent(dpy, event.requestor, False, 0, &outgoing);
}

void X11Clipboard::Impl::handleSelectionNotify(const XSelectionEvent &event)
{
    pendingNotify.seen = true;
    pendingNotify.selection = event.selection;
    pendingNotify.target = event.target;
    pendingNotify.property = event.property;
    pendingNotify.time = event.time;
}

void X11Clipboard::Impl::handlePropertyNotify(const XPropertyEvent &event)
{
    propertyEvents.push_back({event.atom, event.state == PropertyNewValue, event.time});

    // Owner side of an INCR transfer: the requestor deletes the property to
    // acknowledge each chunk, which is our signal to send the next one.
    if (event.state == PropertyDelete) {
        auto transfer = incrOut.find({event.window, event.atom});
        if (transfer != incrOut.end()) {
            IncrOut &state = transfer->second;
            if (state.offset < state.data.size()) {
                const size_t chunk = std::min(kIncrChunk, state.data.size() - state.offset);
                XChangeProperty(dpy, state.requestor, state.property, state.type, 8,
                                PropModeReplace, state.data.data() + state.offset,
                                static_cast<int>(chunk));
                state.offset += chunk;
            } else {
                XChangeProperty(dpy, state.requestor, state.property, state.type, 8,
                                PropModeReplace, nullptr, 0);
                incrOut.erase(transfer);
            }
            XFlush(dpy);
        }
    }
}

void X11Clipboard::Impl::handleXfixesSelection(const XFixesSelectionNotifyEvent &event)
{
    SelectionContext *context = contextForAtom(event.selection);
    logMessage(LogLevel::Debug,
               std::string("xfixes selection event: atom=") + std::to_string(event.selection)
                   + " owner=" + std::to_string(event.owner)
                   + (context ? "" : " (unknown selection)"));
    if (!context)
        return;

    if (event.owner == window) {
        // Our own XSetSelectionOwner() call; suppress loopback.
        return;
    }

    const bool wasOwning = context->owning;
    clearContext(*context);
    removeIncrForSelection(context->selection);

    if (wasOwning) {
        logMessage(LogLevel::Debug,
                   std::string(selectionName(context->selection))
                       + " ownership lost to another client");
    }

    queueCallback(context->selection);
}

void X11Clipboard::Impl::queueCallback(ClipboardSelection selection)
{
    size_t index = 0;
    if (!selectionIndex(selection, &index))
        return;
    {
        std::lock_guard<std::mutex> lock(callbackMutex);
        if (!callbacks[index]) {
            logMessage(LogLevel::Debug,
                       std::string("clipboard change dropped, no callback for ")
                           + selectionName(selection));
            return;
        }
    }
    {
        std::lock_guard<std::mutex> lock(signalMutex);
        callbackPending.insert(selection);
    }
    signalCv.notify_one();
}

// ---------------------------------------------------------------------------
// waiting / timestamps
// ---------------------------------------------------------------------------

bool X11Clipboard::Impl::pumpUntil(const std::function<bool()> &predicate, int timeoutMs)
{
    const auto deadline = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(timeoutMs);

    for (;;) {
        if (predicate())
            return true;

        int processed = 0;
        while (XPending(dpy) > 0 && processed < 1024) {
            XEvent event;
            XNextEvent(dpy, &event);
            handleEvent(event);
            ++processed;
        }

        if (predicate())
            return true;

        if (std::chrono::steady_clock::now() >= deadline)
            return false;

        pollfd descriptor{};
        descriptor.fd = ConnectionNumber(dpy);
        descriptor.events = POLLIN;
        (void)::poll(&descriptor, 1, 10);
    }
}

bool X11Clipboard::Impl::waitForProperty(Atom atom, bool newValue, Time *time, int timeoutMs)
{
    const auto findEvent = [this, atom, newValue] {
        return std::find_if(propertyEvents.begin(), propertyEvents.end(),
                            [atom, newValue](const PropertyEvent &event) {
                                return event.atom == atom && event.newValue == newValue;
                            })
            != propertyEvents.end();
    };

    if (!pumpUntil(findEvent, timeoutMs))
        return false;

    for (auto it = propertyEvents.begin(); it != propertyEvents.end(); ++it) {
        if (it->atom == atom && it->newValue == newValue) {
            if (time)
                *time = it->time;
            propertyEvents.erase(it);
            return true;
        }
    }
    return false;
}

Time X11Clipboard::Impl::serverTime()
{
    XChangeProperty(dpy, window, aTimeProp, XA_STRING, 8, PropModeReplace,
                    reinterpret_cast<const unsigned char *>(""), 0);
    XFlush(dpy);

    Time timestamp = CurrentTime;
    if (waitForProperty(aTimeProp, true, &timestamp, 1000))
        return timestamp;
    return CurrentTime;
}

// ---------------------------------------------------------------------------
// serving the selection
// ---------------------------------------------------------------------------

std::vector<Atom> X11Clipboard::Impl::supportedTargets(
    const SelectionContext &context) const
{
    std::vector<Atom> targets{aTargets, aMultiple, aTimestamp};
    if (!context.owning)
        return targets;

    auto add = [&targets](Atom atom) {
        if (std::find(targets.begin(), targets.end(), atom) == targets.end())
            targets.push_back(atom);
    };

    if (isTextMime(context.ownedMime)) {
        add(aUtf8);
        add(aTextPlainUtf8);
        add(aString);
        add(aText);
        add(aTextPlain);
    } else if (iequals(context.ownedMime, "image/png")) {
        add(aImagePng);
    } else if (iequals(context.ownedMime, "text/uri-list")) {
        add(aUriList);
    } else if (iequals(context.ownedMime, "x-special/gnome-copied-files")) {
        add(aGnomeCopied);
    } else if (context.ownedMimeAtom != None) {
        add(context.ownedMimeAtom);
    }
    return targets;
}

bool X11Clipboard::Impl::dataForTarget(const SelectionContext &context, Atom target,
                                       Atom *type,
                                       const std::vector<uint8_t> **data) const
{
    if (!context.owning)
        return false;

    const bool text = isTextMime(context.ownedMime);

    if (target == aUtf8 || target == aTextPlainUtf8) {
        if (!text)
            return false;
        *type = aUtf8;
        *data = &context.ownedData;
        return true;
    }
    if (target == aString || target == aText || target == aTextPlain) {
        if (!text)
            return false;
        *type = target;
        *data = &context.ownedData;
        return true;
    }
    if (target == aImagePng && iequals(context.ownedMime, "image/png")) {
        *type = aImagePng;
        *data = &context.ownedData;
        return true;
    }
    if (target == aUriList && iequals(context.ownedMime, "text/uri-list")) {
        *type = aUriList;
        *data = &context.ownedData;
        return true;
    }
    if (target == aGnomeCopied
        && iequals(context.ownedMime, "x-special/gnome-copied-files")) {
        *type = aGnomeCopied;
        *data = &context.ownedData;
        return true;
    }
    if (context.ownedMimeAtom != None && target == context.ownedMimeAtom) {
        *type = target;
        *data = &context.ownedData;
        return true;
    }
    return false;
}

long X11Clipboard::Impl::maxRequestBytes() const
{
    long units = XExtendedMaxRequestSize(dpy);
    if (units == 0)
        units = XMaxRequestSize(dpy);
    return units * 4 - 1024;
}

bool X11Clipboard::Impl::sendData(const SelectionContext &context,
                                  Window requestor, Atom property, Atom type,
                                  const std::vector<uint8_t> &data)
{
    if (data.size() > kIncrThreshold
        || static_cast<long>(data.size()) > maxRequestBytes()) {
        IncrOut state;
        state.selection = context.selection;
        state.requestor = requestor;
        state.property = property;
        state.type = type;
        state.data = data;
        state.offset = 0;

        // Ask the server for PropertyNotify on the requestor window so that we
        // see the PropertyDelete acknowledgements that drive INCR.
        XSelectInput(dpy, requestor, PropertyChangeMask);

        const uint32_t total = static_cast<uint32_t>(
            std::min<size_t>(data.size(), 0xffffffffu));
        XChangeProperty(dpy, requestor, property, aIncr, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char *>(&total), 1);
        incrOut[{requestor, property}] = std::move(state);
        return true;
    }

    XChangeProperty(dpy, requestor, property, type, 8, PropModeReplace,
                    data.empty() ? nullptr : data.data(), static_cast<int>(data.size()));
    return true;
}

bool X11Clipboard::Impl::serveMultiple(const SelectionContext &context,
                                       const XSelectionRequestEvent &request,
                                       Atom property)
{
    Atom actualType = None;
    int format = 0;
    unsigned long count = 0;
    unsigned long after = 0;
    unsigned char *raw = nullptr;

    const int result = XGetWindowProperty(dpy, request.requestor, property, 0,
                                          0x1fffffff, False, AnyPropertyType, &actualType,
                                          &format, &count, &after, &raw);
    if (result != Success || actualType != XA_ATOM || format != 32 || count < 2
        || (count % 2) != 0 || raw == nullptr) {
        if (raw)
            XFree(raw);
        return false;
    }

    Atom *pairs = reinterpret_cast<Atom *>(raw);
    for (unsigned long i = 0; i + 1 < count; i += 2) {
        const Atom target = pairs[i];
        const Atom targetProperty = pairs[i + 1];
        if (targetProperty == None)
            continue;

        Atom type = None;
        const std::vector<uint8_t> *data = nullptr;
        if (!dataForTarget(context, target, &type, &data)
            || data->size() > kIncrThreshold
            || static_cast<long>(data->size()) > maxRequestBytes()) {
            pairs[i + 1] = None;
            continue;
        }

        XChangeProperty(dpy, request.requestor, targetProperty, type, 8,
                        PropModeReplace, data->empty() ? nullptr : data->data(),
                        static_cast<int>(data->size()));
    }

    // ICCCM: write the (possibly modified) pair list back, then notify.
    XChangeProperty(dpy, request.requestor, property, XA_ATOM, 32, PropModeReplace, raw,
                    static_cast<int>(count));
    XFree(raw);
    return true;
}

// ---------------------------------------------------------------------------
// converting from the current owner
// ---------------------------------------------------------------------------

std::vector<Atom> X11Clipboard::Impl::targetsForMime(const std::string &mime)
{
    const std::string lowered = detail::toLowerAscii(mime);

    if (lowered == "text/plain;charset=utf-8" || lowered == "text/plain") {
        return {aUtf8, aString, aText, aTextPlain};
    }
    if (lowered == "image/png")
        return {aImagePng};
    if (lowered == "text/uri-list")
        return {aUriList};
    if (lowered == "x-special/gnome-copied-files")
        return {aGnomeCopied, aUriList};

    return {XInternAtom(dpy, mime.c_str(), False)};
}

Status X11Clipboard::Impl::convert(const SelectionContext &context, Atom target,
                                   std::vector<uint8_t> *out)
{
    if (!dpy)
        return Status(StatusCode::Disconnected, "clipboard is not started");

    pendingNotify = PendingNotify{};

    XDeleteProperty(dpy, window, aProp);
    XConvertSelection(dpy, context.atom, target, aProp, window, CurrentTime);
    XFlush(dpy);

    const bool notified = pumpUntil(
        [this, &context, target] {
            return pendingNotify.seen && pendingNotify.selection == context.atom
                && pendingNotify.target == target;
        },
        kTransferTimeoutMs);

    if (!notified)
        return Status(StatusCode::Disconnected, "timeout waiting for SelectionNotify");

    if (pendingNotify.property == None)
        return Status(StatusCode::NotSupported, "selection owner refused the target");

    Atom actualType = None;
    int format = 0;
    unsigned long count = 0;
    unsigned long after = 0;
    unsigned char *raw = nullptr;

    const int result = XGetWindowProperty(dpy, window, aProp, 0, 0x1fffffff, False,
                                          AnyPropertyType, &actualType, &format, &count,
                                          &after, &raw);
    if (result != Success || actualType == None) {
        if (raw)
            XFree(raw);
        return Status(StatusCode::NotSupported, "selection property is empty");
    }

    if (actualType == aIncr) {
        XFree(raw);
        // Drop the PropertyNotify generated when the owner created the INCR
        // property; it would otherwise be mistaken for the first data chunk.
        propertyEvents.erase(
            std::remove_if(propertyEvents.begin(), propertyEvents.end(),
                           [this](const PropertyEvent &event) {
                               return event.atom == aProp;
                           }),
            propertyEvents.end());
        XDeleteProperty(dpy, window, aProp);
        XFlush(dpy);
        return readIncrementally(out);
    }

    copyPropertyData(raw, count, format, out);
    XFree(raw);
    XDeleteProperty(dpy, window, aProp);
    return Status();
}

Status X11Clipboard::Impl::readIncrementally(std::vector<uint8_t> *out)
{
    out->clear();

    for (;;) {
        Time timestamp = CurrentTime;
        if (!waitForProperty(aProp, true, &timestamp, kTransferTimeoutMs))
            return Status(StatusCode::Disconnected, "timeout during INCR transfer");

        Atom actualType = None;
        int format = 0;
        unsigned long count = 0;
        unsigned long after = 0;
        unsigned char *raw = nullptr;

        const int result = XGetWindowProperty(dpy, window, aProp, 0, 0x1fffffff, True,
                                              AnyPropertyType, &actualType, &format,
                                              &count, &after, &raw);
        if (result != Success) {
            if (raw)
                XFree(raw);
            return Status(StatusCode::Internal, "INCR property read failed");
        }

        if (count == 0) {
            if (raw)
                XFree(raw);
            return Status();
        }

        const size_t bytes = count * static_cast<size_t>(format / 8);
        if (out->size() + bytes > kMaxTransferBytes) {
            XFree(raw);
            return Status(StatusCode::Internal, "INCR transfer exceeds size limit");
        }

        out->insert(out->end(), raw, raw + bytes);
        XFree(raw);
        // XGetWindowProperty(delete=True) already acknowledged this chunk.
    }
}

bool X11Clipboard::Impl::localRead(const SelectionContext &context,
                                   const std::string &mime,
                                   std::vector<uint8_t> *out) const
{
    if (!context.owning)
        return false;

    if (iequals(mime, context.ownedMime)
        || (isTextMime(mime) && isTextMime(context.ownedMime))) {
        *out = context.ownedData;
        return true;
    }
    return false;
}

} // namespace

namespace x11 {

std::unique_ptr<IClipboard> createClipboard()
{
    return std::make_unique<X11Clipboard>();
}

} // namespace x11
} // namespace deskmesh
