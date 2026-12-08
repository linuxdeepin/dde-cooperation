// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "macbackend.h"

#include "common/util.h"
#include "deskmesh/clipboard.h"
#include "deskmesh/filelist.h"
#include "deskmesh/log.h"

#import <AppKit/AppKit.h>

#include <algorithm>
#include <atomic>
#include <chrono>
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

bool isTextMime(const std::string &mime)
{
    const std::string lowered = detail::toLowerAscii(mime);
    return lowered == "text/plain" || lowered == "text/plain;charset=utf-8";
}

std::vector<uint8_t> bytesOf(NSData *data)
{
    if (!data || data.length == 0)
        return {};
    const uint8_t *bytes = static_cast<const uint8_t *>(data.bytes);
    return std::vector<uint8_t>(bytes, bytes + data.length);
}

void addUnique(std::vector<std::string> *mimes, const std::string &mime)
{
    if (std::find(mimes->begin(), mimes->end(), mime) == mimes->end())
        mimes->push_back(mime);
}

void collectMimeForType(NSString *type, std::vector<std::string> *mimes)
{
    if (!type)
        return;
    const char *utf8 = type.UTF8String;
    if (!utf8)
        return;
    const std::string name(utf8);

    if (name == "public.utf8-plain-text" || name == "public.plain-text"
        || name == "NSStringPboardType") {
        addUnique(mimes, "text/plain;charset=utf-8");
        addUnique(mimes, "text/plain");
    } else if (name == "public.png") {
        addUnique(mimes, "image/png");
    } else if (name == "public.tiff") {
        addUnique(mimes, "image/tiff");
    } else if (name == "public.html") {
        addUnique(mimes, "text/html");
    } else if (name == "public.file-url" || name == "NSFilenamesPboardType") {
        addUnique(mimes, "text/uri-list");
    } else if (name.find('/') != std::string::npos) {
        // Custom pasteboard types written by write() keep the exact MIME
        // string.
        addUnique(mimes, name);
    }
}

class MacClipboard final : public IClipboard, public IClipboardSelection {
public:
    MacClipboard();
    ~MacClipboard() override;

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

struct MacClipboard::Impl {
    std::mutex startMutex;
    std::thread thread;
    std::atomic<bool> stopThread{false};
    std::atomic<bool> started{false};

    std::mutex readyMutex;
    std::condition_variable readyCv;
    bool ready = false;
    Status startStatus{StatusCode::Internal, "clipboard watcher did not start"};

    std::mutex callbackMutex;
    std::function<void()> callback;

    std::mutex waitMutex;
    std::condition_variable waitCv;

    mutable std::mutex ioMutex;
    std::atomic<bool> writing{false};
    std::atomic<long> ignoredChangeCount{0};

    void finishStart(const Status &status);
    void pollMain();
    void invokeCallback();
};

MacClipboard::MacClipboard()
    : impl_(std::make_unique<Impl>())
{
}

MacClipboard::~MacClipboard()
{
    stop();
}

Status MacClipboard::start()
{
    std::lock_guard<std::mutex> startLock(impl_->startMutex);
    if (impl_->thread.joinable()) {
        impl_->started = true;
        return Status();
    }

    impl_->stopThread = false;
    {
        std::lock_guard<std::mutex> lock(impl_->readyMutex);
        impl_->ready = false;
        impl_->startStatus = Status(StatusCode::Internal, "clipboard watcher did not start");
    }

    try {
        impl_->thread = std::thread([impl = impl_.get()] { impl->pollMain(); });
    } catch (...) {
        return Status(StatusCode::Internal, "cannot start the clipboard watcher thread");
    }

    std::unique_lock<std::mutex> lock(impl_->readyMutex);
    if (!impl_->readyCv.wait_for(lock, std::chrono::seconds(5),
                                 [this] { return impl_->ready; })) {
        impl_->stopThread = true;
        impl_->waitCv.notify_all();
        lock.unlock();
        if (impl_->thread.joinable())
            impl_->thread.join();
        return Status(StatusCode::Disconnected, "clipboard watcher startup timed out");
    }

    if (!impl_->startStatus) {
        const Status status = impl_->startStatus;
        lock.unlock();
        if (impl_->thread.joinable())
            impl_->thread.join();
        return status;
    }

    impl_->started = true;
    return Status();
}

void MacClipboard::stop()
{
    std::lock_guard<std::mutex> startLock(impl_->startMutex);
    if (!impl_->thread.joinable())
        return;

    impl_->stopThread = true;
    impl_->waitCv.notify_all();
    if (impl_->thread.get_id() != std::this_thread::get_id())
        impl_->thread.join();
    impl_->started = false;
}

void MacClipboard::Impl::finishStart(const Status &status)
{
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        startStatus = status;
        ready = true;
    }
    readyCv.notify_all();
}

void MacClipboard::Impl::pollMain()
{
    detail::setThreadName("dskm-clip");

    long last = 0;
    @autoreleasepool {
        last = static_cast<long>([[NSPasteboard generalPasteboard] changeCount]);
    }
    finishStart(Status());

    std::unique_lock<std::mutex> lock(waitMutex);
    while (!stopThread.load()) {
        if (waitCv.wait_for(lock, std::chrono::milliseconds(300),
                            [this] { return stopThread.load(); })) {
            break;
        }

        lock.unlock();
        @autoreleasepool {
            const long current = static_cast<long>(
                [[NSPasteboard generalPasteboard] changeCount]);
            if (current != last) {
                last = current;
                if (writing.load() || ignoredChangeCount.load() == current) {
                    ignoredChangeCount.store(0);
                } else {
                    invokeCallback();
                }
            }
        }
        lock.lock();
    }
}

void MacClipboard::Impl::invokeCallback()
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
        logMessage(LogLevel::Error, "clipboard callback threw an exception");
    }
}

void MacClipboard::setCallback(std::function<void()> callback)
{
    std::lock_guard<std::mutex> lock(impl_->callbackMutex);
    impl_->callback = std::move(callback);
}

std::vector<std::string> MacClipboard::mimeTypes(
    ClipboardSelection selection) const
{
    if (selection == ClipboardSelection::Primary)
        return {};
    return mimeTypes();
}

std::vector<uint8_t> MacClipboard::read(ClipboardSelection selection,
                                        const std::string &mime)
{
    if (selection == ClipboardSelection::Primary)
        return {};
    return read(mime);
}

Status MacClipboard::write(ClipboardSelection selection, const std::string &mime,
                           const std::vector<uint8_t> &data)
{
    if (selection == ClipboardSelection::Primary) {
        return Status(StatusCode::NotSupported,
                      "the PRIMARY selection is not available on macOS");
    }
    return write(mime, data);
}

void MacClipboard::setCallback(ClipboardSelection selection,
                               std::function<void()> callback)
{
    if (selection == ClipboardSelection::Primary)
        return;
    setCallback(std::move(callback));
}

std::vector<std::string> MacClipboard::mimeTypes() const
{
    if (!impl_->started.load())
        return {};

    std::lock_guard<std::mutex> lock(impl_->ioMutex);
    std::vector<std::string> mimes;

    @autoreleasepool {
        NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
        NSMutableSet<NSString *> *types = [NSMutableSet set];

        for (NSPasteboardItem *item in pasteboard.pasteboardItems)
            [types addObjectsFromArray:item.types];
        if (types.count == 0)
            [types addObjectsFromArray:pasteboard.types];

        for (NSString *type in types)
            collectMimeForType(type, &mimes);
    }

    return mimes;
}

std::vector<uint8_t> MacClipboard::read(const std::string &mime)
{
    if (!impl_->started.load())
        return {};

    std::lock_guard<std::mutex> lock(impl_->ioMutex);
    const std::string lowered = detail::toLowerAscii(mime);

    @autoreleasepool {
        NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];

        if (isTextMime(mime)) {
            NSString *text = [pasteboard stringForType:@"public.utf8-plain-text"];
            if (!text)
                text = [pasteboard stringForType:@"public.plain-text"];
            if (!text)
                text = [pasteboard stringForType:@"NSStringPboardType"];
            if (!text)
                return {};
            return bytesOf([text dataUsingEncoding:NSUTF8StringEncoding]);
        }

        if (lowered == "image/png")
            return bytesOf([pasteboard dataForType:@"public.png"]);
        if (lowered == "image/tiff")
            return bytesOf([pasteboard dataForType:@"public.tiff"]);

        if (lowered == "text/html") {
            NSString *html = [pasteboard stringForType:@"public.html"];
            if (!html)
                return {};
            return bytesOf([html dataUsingEncoding:NSUTF8StringEncoding]);
        }

        if (lowered == "text/uri-list") {
            std::vector<std::string> paths;

            NSArray *urls = [pasteboard
                readObjectsForClasses:@[ [NSURL class] ]
                              options:@{
                                  NSPasteboardURLReadingFileURLsOnlyKey : @YES
                              }];
            for (NSURL *url in urls) {
                if (!url.isFileURL)
                    continue;
                const char *path = url.path.fileSystemRepresentation;
                if (path)
                    paths.emplace_back(path);
            }

            if (paths.empty()) {
                id plist = [pasteboard propertyListForType:@"NSFilenamesPboardType"];
                if ([plist isKindOfClass:[NSArray class]]) {
                    for (NSString *path in (NSArray *)plist) {
                        if (![path isKindOfClass:[NSString class]])
                            continue;
                        const char *utf8 = path.fileSystemRepresentation;
                        if (utf8)
                            paths.emplace_back(utf8);
                    }
                }
            }

            if (paths.empty())
                return {};

            std::vector<uint8_t> data;
            std::string error;
            if (!makeUriList(paths, &data, &error)) {
                logMessage(LogLevel::Warning,
                           "clipboard text/uri-list encode failed: " + error);
                return {};
            }
            return data;
        }

        NSString *type = [NSString stringWithUTF8String:mime.c_str()];
        if (!type)
            return {};
        return bytesOf([pasteboard dataForType:type]);
    }
}

Status MacClipboard::write(const std::string &mime, const std::vector<uint8_t> &data)
{
    if (mime.empty())
        return Status(StatusCode::InvalidArgument, "MIME type must not be empty");
    if (!impl_->started.load())
        return Status(StatusCode::Disconnected, "clipboard is not started");

    std::lock_guard<std::mutex> lock(impl_->ioMutex);
    const std::string lowered = detail::toLowerAscii(mime);

    @autoreleasepool {
        NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
        NSData *payload = [NSData dataWithBytes:data.data() length:data.size()];
        BOOL ok = NO;

        if (isTextMime(mime)) {
            NSString *text = [[NSString alloc] initWithBytes:data.data()
                                                      length:data.size()
                                                    encoding:NSUTF8StringEncoding];
            if (!text)
                return Status(StatusCode::InvalidArgument,
                              "text payload is not valid UTF-8");

            impl_->writing.store(true);
            [pasteboard clearContents];
            ok = [pasteboard setString:text forType:@"public.utf8-plain-text"];
            [pasteboard setData:payload forType:@"text/plain;charset=utf-8"];
            [pasteboard setData:payload forType:@"text/plain"];
        } else if (lowered == "image/png") {
            impl_->writing.store(true);
            [pasteboard clearContents];
            ok = [pasteboard setData:payload forType:@"public.png"];
        } else if (lowered == "image/tiff") {
            impl_->writing.store(true);
            [pasteboard clearContents];
            ok = [pasteboard setData:payload forType:@"public.tiff"];
        } else if (lowered == "text/html") {
            NSString *html = [[NSString alloc] initWithBytes:data.data()
                                                      length:data.size()
                                                    encoding:NSUTF8StringEncoding];
            if (!html)
                return Status(StatusCode::InvalidArgument,
                              "HTML payload is not valid UTF-8");
            impl_->writing.store(true);
            [pasteboard clearContents];
            ok = [pasteboard setString:html forType:@"public.html"];
        } else if (lowered == "text/uri-list") {
            std::vector<std::string> paths;
            std::string error;
            if (!parseUriList(data, &paths, &error))
                return Status(StatusCode::InvalidArgument,
                              "payload is not a valid text/uri-list: " + error);
            if (paths.empty())
                return Status(StatusCode::InvalidArgument,
                              "text/uri-list contains no files");

            NSMutableArray *urls = [NSMutableArray array];
            for (const std::string &path : paths) {
                NSString *string = [NSString stringWithUTF8String:path.c_str()];
                if (!string)
                    return Status(StatusCode::InvalidArgument,
                                  "file path is not valid UTF-8");
                [urls addObject:[NSURL fileURLWithPath:string]];
            }

            impl_->writing.store(true);
            [pasteboard clearContents];
            ok = [pasteboard writeObjects:urls];
        } else {
            NSString *type = [NSString stringWithUTF8String:mime.c_str()];
            if (!type)
                return Status(StatusCode::InvalidArgument,
                              "MIME type is not valid UTF-8");
            impl_->writing.store(true);
            [pasteboard clearContents];
            ok = [pasteboard setData:payload forType:type];
        }

        impl_->ignoredChangeCount.store(
            static_cast<long>([pasteboard changeCount]));
        impl_->writing.store(false);

        if (!ok)
            return Status(StatusCode::Internal, "NSPasteboard rejected the payload");
        return Status();
    }
}

} // namespace

namespace mac {

std::unique_ptr<IClipboard> createClipboard()
{
    return std::make_unique<MacClipboard>();
}

} // namespace mac
} // namespace deskmesh
