// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Carbon/Carbon.h>

#include "common/keysym.h"
#include "common/util.h"
#include "deskmesh/hotkey.h"
#include "deskmesh/log.h"
#include "mac_keymap.h"
#include "macbackend.h"

#include <atomic>
#include <chrono>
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

#include <utility>

namespace deskmesh {
namespace {

uint64_t comboKey(uint32_t keysym, uint32_t modifiers)
{
    const uint32_t normalized = modifiers & ~(keysym::LockMask | keysym::Mod2Mask);
    return (static_cast<uint64_t>(keysym) << 32) | normalized;
}

class MacHotkey final : public IGlobalHotkey {
public:
    MacHotkey();
    ~MacHotkey() override;

    Status registerHotkey(const Hotkey &hotkey, std::function<void()> callback) override;
    Status unregisterHotkey(const Hotkey &hotkey) override;
    void unregisterAll() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct MacHotkey::Impl {
    struct Registration {
        Hotkey hotkey;
        EventHotKeyRef reference = nullptr;
        std::function<void()> callback;
    };

    struct CommandState {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
    };

    std::mutex startMutex;
    std::thread thread;
    std::atomic<bool> stopThread{false};

    std::mutex readyMutex;
    std::condition_variable readyCv;
    bool ready = false;
    Status startStatus{StatusCode::Internal, "hotkey worker did not start"};

    std::mutex loopMutex;
    CFRunLoopRef loop = nullptr;
    CFRunLoopSourceRef source = nullptr;
    EventHandlerRef handler = nullptr;

    std::mutex commandMutex;
    std::deque<std::function<void()>> commands;

    std::mutex stateMutex;
    std::map<UInt32, Registration> registrations;
    std::map<uint64_t, UInt32> byCombo;
    std::set<UInt32> pressedIds;
    UInt32 nextId = 1;

    Status start();
    void stop();
    void threadMain();
    void finishStart(const Status &status);
    bool onThread() const;
    bool runOnThread(std::function<void()> task, int timeoutMs);
    Status registerOnThread(const Hotkey &hotkey, std::function<void()> callback);
    Status unregisterOnThread(const Hotkey &hotkey);
    void unregisterAllOnThread();
    void dispatch(UInt32 id, bool pressed);

    static void sourcePerform(void *info);
    static OSStatus hotkeyHandler(EventHandlerCallRef call, EventRef event, void *userData);
};

MacHotkey::MacHotkey()
    : impl_(std::make_unique<Impl>())
{
    impl_->start();
}

MacHotkey::~MacHotkey()
{
    impl_->stop();
}

Status MacHotkey::Impl::start()
{
    std::lock_guard<std::mutex> startLock(startMutex);
    if (thread.joinable())
        return Status();

    stopThread = false;
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        ready = false;
        startStatus = Status(StatusCode::Internal, "hotkey worker did not start");
    }

    try {
        thread = std::thread([this] { threadMain(); });
    } catch (...) {
        return Status(StatusCode::Internal, "cannot start the hotkey thread");
    }

    std::unique_lock<std::mutex> lock(readyMutex);
    if (!readyCv.wait_for(lock, std::chrono::seconds(5), [this] { return ready; })) {
        stopThread = true;
        lock.unlock();
        {
            std::lock_guard<std::mutex> loopLock(loopMutex);
            if (loop) {
                CFRunLoopStop(loop);
                CFRunLoopWakeUp(loop);
            }
        }
        if (thread.joinable())
            thread.join();
        return Status(StatusCode::Disconnected, "hotkey worker startup timed out");
    }
    return startStatus;
}

void MacHotkey::Impl::stop()
{
    std::lock_guard<std::mutex> startLock(startMutex);
    if (!thread.joinable())
        return;

    stopThread = true;
    {
        std::lock_guard<std::mutex> lock(loopMutex);
        if (loop) {
            CFRunLoopStop(loop);
            CFRunLoopWakeUp(loop);
        }
    }

    if (thread.get_id() != std::this_thread::get_id())
        thread.join();
}

void MacHotkey::Impl::finishStart(const Status &status)
{
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        startStatus = status;
        ready = true;
    }
    readyCv.notify_all();
}

bool MacHotkey::Impl::onThread() const
{
    return thread.joinable() && thread.get_id() == std::this_thread::get_id();
}

void MacHotkey::Impl::threadMain()
{
    detail::setThreadName("dskm-hotkey");

    CFRunLoopRef runLoop = CFRunLoopGetCurrent();
    CFRetain(runLoop);

    CFRunLoopSourceContext context{};
    context.info = this;
    context.perform = &Impl::sourcePerform;
    CFRunLoopSourceRef runLoopSource = CFRunLoopSourceCreate(kCFAllocatorDefault, 0, &context);
    if (!runLoopSource) {
        finishStart(Status(StatusCode::Internal, "cannot create the hotkey run-loop source"));
        CFRelease(runLoop);
        return;
    }

    CFRunLoopAddSource(runLoop, runLoopSource, kCFRunLoopDefaultMode);

    const EventTypeSpec eventTypes[] = {
        {kEventClassKeyboard, kEventHotKeyPressed},
        {kEventClassKeyboard, kEventHotKeyReleased},
    };
    EventHandlerRef eventHandler = nullptr;
    const OSStatus status = InstallEventHandler(
        GetApplicationEventTarget(),
        reinterpret_cast<EventHandlerUPP>(&Impl::hotkeyHandler),
        sizeof(eventTypes) / sizeof(eventTypes[0]), eventTypes, this, &eventHandler);
    if (status != noErr) {
        CFRunLoopRemoveSource(runLoop, runLoopSource, kCFRunLoopDefaultMode);
        CFRelease(runLoopSource);
        CFRelease(runLoop);
        finishStart(Status(StatusCode::Internal,
                           "InstallEventHandler failed with OSStatus "
                               + std::to_string(static_cast<int>(status))));
        return;
    }

    {
        std::lock_guard<std::mutex> lock(loopMutex);
        loop = runLoop;
        source = runLoopSource;
        handler = eventHandler;
    }

    finishStart(Status());

    // If stop() raced with startup, skip the blocking run altogether.
    if (!stopThread)
        CFRunLoopRun();

    unregisterAllOnThread();
    if (eventHandler)
        RemoveEventHandler(eventHandler);

    {
        std::lock_guard<std::mutex> lock(loopMutex);
        loop = nullptr;
        source = nullptr;
        handler = nullptr;
    }

    CFRunLoopRemoveSource(runLoop, runLoopSource, kCFRunLoopDefaultMode);
    CFRelease(runLoopSource);
    CFRelease(runLoop);
}

void MacHotkey::Impl::sourcePerform(void *info)
{
    auto *self = static_cast<Impl *>(info);
    std::deque<std::function<void()>> pending;
    {
        std::lock_guard<std::mutex> lock(self->commandMutex);
        pending.swap(self->commands);
    }

    for (auto &command : pending)
        command();
}

OSStatus MacHotkey::Impl::hotkeyHandler(EventHandlerCallRef, EventRef event, void *userData)
{
    auto *self = static_cast<Impl *>(userData);
    if (!self)
        return noErr;

    EventHotKeyID hotkeyId{};
    const OSStatus status = GetEventParameter(
        event, kEventParamDirectObject, typeEventHotKeyID, nullptr,
        sizeof(hotkeyId), nullptr, &hotkeyId);
    if (status != noErr)
        return noErr;

    self->dispatch(hotkeyId.id, GetEventKind(event) == kEventHotKeyPressed);
    return noErr;
}

void MacHotkey::Impl::dispatch(UInt32 id, bool pressed)
{
    std::function<void()> callback;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        const auto registration = registrations.find(id);
        if (registration == registrations.end())
            return;

        if (pressed) {
            // Carbon repeats kEventHotKeyPressed while the keys are held;
            // report one trigger per physical press.
            if (!pressedIds.insert(id).second)
                return;
            callback = registration->second.callback;
        } else {
            pressedIds.erase(id);
            return;
        }
    }

    if (!callback)
        return;

    try {
        callback();
    } catch (...) {
        logMessage(LogLevel::Error, "hotkey callback threw an exception");
    }
}

bool MacHotkey::Impl::runOnThread(std::function<void()> task, int timeoutMs)
{
    if (onThread()) {
        task();
        return true;
    }

    auto state = std::make_shared<CommandState>();
    CFRunLoopRef runLoop = nullptr;
    CFRunLoopSourceRef runLoopSource = nullptr;
    {
        std::lock_guard<std::mutex> lock(loopMutex);
        runLoop = loop;
        runLoopSource = source;
    }
    if (!runLoop || !runLoopSource)
        return false;

    {
        std::lock_guard<std::mutex> lock(commandMutex);
        commands.push_back([task = std::move(task), state] {
            task();
            {
                std::lock_guard<std::mutex> doneLock(state->mutex);
                state->done = true;
            }
            state->cv.notify_all();
        });
    }

    CFRunLoopSourceSignal(runLoopSource);
    CFRunLoopWakeUp(runLoop);

    std::unique_lock<std::mutex> lock(state->mutex);
    return state->cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                              [&state] { return state->done; });
}

Status MacHotkey::Impl::registerOnThread(const Hotkey &hotkey,
                                         std::function<void()> callback)
{
    uint32_t carbonModifiers = 0;
    if (!mac::hotkeyModifiers(hotkey.modifiers, &carbonModifiers))
        return Status(StatusCode::NotSupported,
                      "hotkey modifier has no macOS equivalent");

    uint16_t keycode = 0;
    if (!mac::keysymToKeycode(hotkey.keysym, &keycode))
        return Status(StatusCode::NotSupported,
                      "hotkey key has no macOS virtual keycode");

    const uint64_t key = comboKey(hotkey.keysym, hotkey.modifiers);

    std::lock_guard<std::mutex> lock(stateMutex);
    if (byCombo.find(key) != byCombo.end())
        return Status(StatusCode::Conflict, "hotkey is already registered by this process");

    const UInt32 id = nextId++;
    EventHotKeyID hotkeyId{};
    hotkeyId.signature = 0x444d5348u; // 'DMSH', avoid a multi-character literal
    hotkeyId.id = id;

    EventHotKeyRef reference = nullptr;
    const OSStatus status = RegisterEventHotKey(
        keycode, carbonModifiers, hotkeyId, GetApplicationEventTarget(), 0, &reference);
    if (status == eventHotKeyExistsErr)
        return Status(StatusCode::Conflict, "hotkey is already grabbed by another client");
    if (status != noErr) {
        return Status(StatusCode::Internal,
                      "RegisterEventHotKey failed with OSStatus "
                          + std::to_string(static_cast<int>(status)));
    }

    Registration registration;
    registration.hotkey = hotkey;
    registration.reference = reference;
    registration.callback = std::move(callback);
    registrations.emplace(id, std::move(registration));
    byCombo.emplace(key, id);
    return Status();
}

Status MacHotkey::Impl::unregisterOnThread(const Hotkey &hotkey)
{
    const uint64_t key = comboKey(hotkey.keysym, hotkey.modifiers);

    std::lock_guard<std::mutex> lock(stateMutex);
    const auto combo = byCombo.find(key);
    if (combo == byCombo.end())
        return Status();

    const UInt32 id = combo->second;
    const auto registration = registrations.find(id);
    if (registration != registrations.end() && registration->second.reference) {
        const OSStatus status = UnregisterEventHotKey(registration->second.reference);
        if (status != noErr) {
            return Status(StatusCode::Internal,
                          "UnregisterEventHotKey failed with OSStatus "
                              + std::to_string(static_cast<int>(status)));
        }
    }

    registrations.erase(id);
    byCombo.erase(combo);
    pressedIds.erase(id);
    return Status();
}

void MacHotkey::Impl::unregisterAllOnThread()
{
    std::lock_guard<std::mutex> lock(stateMutex);
    for (const auto &entry : registrations) {
        if (entry.second.reference)
            UnregisterEventHotKey(entry.second.reference);
    }
    registrations.clear();
    byCombo.clear();
    pressedIds.clear();
}

Status MacHotkey::registerHotkey(const Hotkey &hotkey, std::function<void()> callback)
{
    if (hotkey.keysym == 0)
        return Status(StatusCode::InvalidArgument, "hotkey keysym must not be 0");
    if (impl_->onThread())
        return Status(StatusCode::Internal,
                      "registerHotkey must not be called from a hotkey callback");
    if (!impl_->thread.joinable())
        return Status(StatusCode::Disconnected, "hotkey worker is not running");

    auto result = std::make_shared<Status>(StatusCode::Internal,
                                           "hotkey registration was not executed");
    std::function<void()> owned = std::move(callback);
    const bool completed = impl_->runOnThread(
        [impl = impl_.get(), hotkey, result, owned = std::move(owned)]() mutable {
            *result = impl->registerOnThread(hotkey, std::move(owned));
        },
        5000);

    if (!completed)
        return Status(StatusCode::Disconnected, "hotkey registration timed out");
    return *result;
}

Status MacHotkey::unregisterHotkey(const Hotkey &hotkey)
{
    if (impl_->onThread())
        return Status(StatusCode::Internal,
                      "unregisterHotkey must not be called from a hotkey callback");
    if (!impl_->thread.joinable())
        return Status(StatusCode::Disconnected, "hotkey worker is not running");

    auto result = std::make_shared<Status>(StatusCode::Internal,
                                           "hotkey unregistration was not executed");
    const bool completed = impl_->runOnThread(
        [impl = impl_.get(), hotkey, result] {
            *result = impl->unregisterOnThread(hotkey);
        },
        5000);

    if (!completed)
        return Status(StatusCode::Disconnected, "hotkey unregistration timed out");
    return *result;
}

void MacHotkey::unregisterAll()
{
    if (impl_->onThread()) {
        impl_->unregisterAllOnThread();
        return;
    }

    (void)impl_->runOnThread([impl = impl_.get()] { impl->unregisterAllOnThread(); }, 5000);
}

} // namespace

namespace mac {

std::unique_ptr<IGlobalHotkey> createHotkey()
{
    return std::make_unique<MacHotkey>();
}

} // namespace mac
} // namespace deskmesh
