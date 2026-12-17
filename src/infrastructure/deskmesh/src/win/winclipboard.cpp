// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "winprelude.h"

#include "common/util.h"
#include "deskmesh/clipboard.h"
#include "deskmesh/filelist.h"
#include "deskmesh/log.h"
#include "winbackend.h"
#include "winutil.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <utility>

namespace deskmesh {
namespace {

constexpr int kOpenRetries = 50;
constexpr int kOpenRetrySleepMs = 10;
constexpr size_t kMaxClipboardBytes = 64 * 1024 * 1024;

bool iequals(const std::string &a, const std::string &b)
{
    return detail::toLowerAscii(a) == detail::toLowerAscii(b);
}

bool isTextMime(const std::string &mime)
{
    const std::string lowered = detail::toLowerAscii(mime);
    return lowered == "text/plain" || lowered == "text/plain;charset=utf-8";
}

bool isUriListMime(const std::string &mime)
{
    return iequals(mime, "text/uri-list");
}

bool isPngMime(const std::string &mime)
{
    return iequals(mime, "image/png");
}

bool isBmpMime(const std::string &mime)
{
    return iequals(mime, "image/bmp");
}

std::wstring registerFormat(const std::string &name)
{
    std::wstring wide;
    if (!win::utf8ToWide(name, &wide))
        return std::wstring();
    return wide;
}

UINT clipboardFormatForMime(const std::string &mime)
{
    if (isTextMime(mime))
        return CF_UNICODETEXT;
    if (isPngMime(mime)) {
        const std::wstring name = registerFormat("PNG");
        return name.empty() ? 0 : RegisterClipboardFormatW(name.c_str());
    }
    if (isBmpMime(mime))
        return CF_DIB;
    if (isUriListMime(mime))
        return CF_HDROP;

    const std::wstring name = registerFormat(mime);
    return name.empty() ? 0 : RegisterClipboardFormatW(name.c_str());
}

bool openClipboard()
{
    for (int attempt = 0; attempt < kOpenRetries; ++attempt) {
        if (OpenClipboard(nullptr))
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(kOpenRetrySleepMs));
    }
    return false;
}

std::vector<uint8_t> readFormat(UINT format)
{
    std::vector<uint8_t> data;
    HANDLE handle = GetClipboardData(format);
    if (!handle)
        return data;

    const SIZE_T size = GlobalSize(handle);
    if (size == 0 || size > kMaxClipboardBytes)
        return data;

    const void *pointer = GlobalLock(handle);
    if (!pointer)
        return data;

    data.resize(size);
    std::memcpy(data.data(), pointer, size);
    GlobalUnlock(handle);
    return data;
}

std::string utf16PayloadToUtf8(const std::vector<uint8_t> &data)
{
    if (data.size() < sizeof(wchar_t))
        return std::string();

    std::wstring wide(data.size() / sizeof(wchar_t), L'\0');
    std::memcpy(wide.data(), data.data(), wide.size() * sizeof(wchar_t));
    while (!wide.empty() && wide.back() == L'\0')
        wide.pop_back();
    return win::wideToUtf8(wide);
}

std::vector<uint8_t> bytesOf(const std::string &text)
{
    return std::vector<uint8_t>(text.begin(), text.end());
}

// ---- BMP <-> DIB ----------------------------------------------------------

uint16_t read16(const std::vector<uint8_t> &data, size_t offset)
{
    if (offset + 2 > data.size())
        return 0;
    return static_cast<uint16_t>(data[offset] | (data[offset + 1] << 8));
}

uint32_t read32(const std::vector<uint8_t> &data, size_t offset)
{
    if (offset + 4 > data.size())
        return 0;
    return static_cast<uint32_t>(data[offset])
        | (static_cast<uint32_t>(data[offset + 1]) << 8)
        | (static_cast<uint32_t>(data[offset + 2]) << 16)
        | (static_cast<uint32_t>(data[offset + 3]) << 24);
}

void write32(std::vector<uint8_t> *data, size_t offset, uint32_t value)
{
    (*data)[offset] = static_cast<uint8_t>(value & 0xff);
    (*data)[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xff);
    (*data)[offset + 2] = static_cast<uint8_t>((value >> 16) & 0xff);
    (*data)[offset + 3] = static_cast<uint8_t>((value >> 24) & 0xff);
}

// CF_DIB payloads omit the 14-byte BITMAPFILEHEADER; image/bmp consumers
// expect a complete BMP file.
std::vector<uint8_t> dibToBmp(const std::vector<uint8_t> &dib)
{
    if (dib.size() < 40)
        return {};

    const uint32_t headerSize = read32(dib, 0);
    if (headerSize < 40 || headerSize > dib.size())
        return {};

    const uint16_t bitCount = read16(dib, 14);
    const uint32_t compression = read32(dib, 16);

    size_t paletteSize = 0;
    if (bitCount <= 8)
        paletteSize = (static_cast<size_t>(1) << bitCount) * 4;
    else if (compression == 3 /* BI_BITFIELDS */ && headerSize == 40)
        paletteSize = 12;

    size_t offsetBits = 14 + headerSize + paletteSize;
    if (offsetBits > 14 + dib.size())
        offsetBits = 14 + dib.size();

    std::vector<uint8_t> bmp(14 + dib.size(), 0);
    bmp[0] = 'B';
    bmp[1] = 'M';
    write32(&bmp, 2, static_cast<uint32_t>(bmp.size()));
    write32(&bmp, 10, static_cast<uint32_t>(offsetBits));
    std::memcpy(bmp.data() + 14, dib.data(), dib.size());
    return bmp;
}

std::vector<uint8_t> bmpToDib(const std::vector<uint8_t> &bmp)
{
    if (bmp.size() < 54 || bmp[0] != 'B' || bmp[1] != 'M')
        return {};

    const uint32_t offsetBits = read32(bmp, 10);
    if (offsetBits < 14 + 40 || offsetBits > bmp.size())
        return {};

    return std::vector<uint8_t>(bmp.begin() + 14, bmp.end());
}

// ---- CF_HDROP -------------------------------------------------------------

std::vector<uint8_t> hdropToUriList(const std::vector<uint8_t> &data)
{
    // DROPFILES: DWORD pFiles; POINT pt; BOOL fNC; BOOL fWide;
    constexpr size_t kDropFilesSize = 20;
    if (data.size() < kDropFilesSize)
        return {};

    const uint32_t offset = read32(data, 0);
    const bool wide = read32(data, 16) != 0;
    if (offset < kDropFilesSize || offset >= data.size())
        return {};

    std::vector<std::string> paths;
    if (wide) {
        const size_t available = (data.size() - offset) / sizeof(wchar_t);
        std::wstring names(available, L'\0');
        std::memcpy(names.data(), data.data() + offset, available * sizeof(wchar_t));

        size_t start = 0;
        while (start < names.size()) {
            size_t end = names.find(L'\0', start);
            if (end == std::wstring::npos || end == start)
                break;
            const std::string path = win::wideToUtf8(names.substr(start, end - start));
            if (!path.empty())
                paths.push_back(path);
            start = end + 1;
        }
    } else {
        size_t start = offset;
        while (start < data.size()) {
            size_t end = start;
            while (end < data.size() && data[end] != 0)
                ++end;
            if (end == start)
                break;
            const int length = MultiByteToWideChar(
                CP_ACP, 0, reinterpret_cast<const char *>(data.data() + start),
                static_cast<int>(end - start), nullptr, 0);
            if (length > 0) {
                std::wstring wideName(static_cast<size_t>(length), L'\0');
                MultiByteToWideChar(CP_ACP, 0,
                                    reinterpret_cast<const char *>(data.data() + start),
                                    static_cast<int>(end - start), wideName.data(), length);
                const std::string path = win::wideToUtf8(wideName);
                if (!path.empty())
                    paths.push_back(path);
            }
            start = end + 1;
        }
    }

    std::vector<uint8_t> uriList;
    std::string error;
    if (!makeUriList(paths, &uriList, &error)) {
        logMessage(LogLevel::Warning, "clipboard CF_HDROP decode failed: " + error);
        return {};
    }
    return uriList;
}

std::vector<uint8_t> uriListToHdrop(const std::vector<uint8_t> &data)
{
    std::vector<std::string> paths;
    std::string error;
    if (!parseUriList(data, &paths, &error)) {
        logMessage(LogLevel::Warning, "clipboard text/uri-list decode failed: " + error);
        return {};
    }
    if (paths.empty())
        return {};

    std::vector<std::wstring> widePaths;
    size_t characters = 0;
    for (const std::string &path : paths) {
        std::wstring wide;
        if (!win::utf8ToWide(path, &wide))
            return {};
        characters += wide.size() + 1;
        widePaths.push_back(std::move(wide));
    }
    characters += 1; // terminating empty string

    constexpr size_t kDropFilesSize = 20;
    const size_t size = kDropFilesSize + characters * sizeof(wchar_t);
    std::vector<uint8_t> block(size, 0);

    write32(&block, 0, static_cast<uint32_t>(kDropFilesSize)); // pFiles
    write32(&block, 16, TRUE);                                 // fWide

    size_t offset = kDropFilesSize;
    for (const std::wstring &path : widePaths) {
        const size_t bytes = (path.size() + 1) * sizeof(wchar_t);
        std::memcpy(block.data() + offset, path.c_str(), bytes);
        offset += bytes;
    }
    return block;
}

// ---- clipboard object -----------------------------------------------------

class WindowsClipboard final : public IClipboard, public IClipboardSelection {
public:
    WindowsClipboard();
    ~WindowsClipboard() override { stop(); }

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

struct WindowsClipboard::Impl {
    mutable std::mutex callbackMutex;
    std::function<void()> callback;

    std::mutex startMutex;
    std::mutex readyMutex;
    std::condition_variable readyCv;
    bool ready = false;
    Status startStatus{StatusCode::Internal, "clipboard listener did not start"};

    std::mutex windowMutex;
    HWND window = nullptr;
    DWORD threadId = 0;

    std::thread thread;
    std::atomic<bool> started{false};
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> writing{false};
    std::atomic<DWORD> ignoredSequence{0};

    void finishStart(const Status &status);
    void requestStop();
    void notifyMain();
    void onClipboardUpdate();
    std::vector<std::string> enumerateMimeTypes() const;
    std::vector<uint8_t> readFormatPayload(UINT format) const;
};

WindowsClipboard::WindowsClipboard()
    : impl_(std::make_unique<Impl>())
{
}

void WindowsClipboard::Impl::finishStart(const Status &status)
{
    {
        std::lock_guard<std::mutex> lock(readyMutex);
        startStatus = status;
        ready = true;
    }
    readyCv.notify_all();
}

Status WindowsClipboard::start()
{
    std::lock_guard<std::mutex> startLock(impl_->startMutex);
    if (impl_->started.load())
        return Status();

    impl_->stopRequested = false;
    {
        std::lock_guard<std::mutex> lock(impl_->windowMutex);
        impl_->window = nullptr;
        impl_->threadId = 0;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->readyMutex);
        impl_->ready = false;
        impl_->startStatus = Status(StatusCode::Internal, "clipboard listener did not start");
    }

    impl_->thread = std::thread([impl = impl_.get()] { impl->notifyMain(); });

    std::unique_lock<std::mutex> lock(impl_->readyMutex);
    if (!impl_->readyCv.wait_for(lock, std::chrono::seconds(5),
                                 [this] { return impl_->ready; })) {
        impl_->stopRequested = true;
        lock.unlock();
        impl_->requestStop();
        if (impl_->thread.joinable())
            impl_->thread.join();
        return Status(StatusCode::Disconnected, "clipboard listener startup timed out");
    }

    if (!impl_->startStatus) {
        Status status = impl_->startStatus;
        lock.unlock();
        if (impl_->thread.joinable())
            impl_->thread.join();
        return status;
    }

    impl_->started = true;
    return Status();
}

void WindowsClipboard::stop()
{
    std::lock_guard<std::mutex> startLock(impl_->startMutex);
    if (!impl_->started.exchange(false))
        return;

    impl_->stopRequested = true;
    impl_->requestStop();

    if (impl_->thread.joinable()
        && impl_->thread.get_id() != std::this_thread::get_id()) {
        impl_->thread.join();
    }
}

void WindowsClipboard::Impl::requestStop()
{
    HWND current = nullptr;
    DWORD ownerThreadId = 0;
    {
        std::lock_guard<std::mutex> lock(windowMutex);
        current = window;
        ownerThreadId = threadId;
    }

    if (current)
        PostMessageW(current, WM_CLOSE, 0, 0);
    else if (ownerThreadId)
        PostThreadMessageW(ownerThreadId, WM_QUIT, 0, 0);
}

void WindowsClipboard::Impl::notifyMain()
{
    detail::setThreadName("dskm-clip");

    static const wchar_t kClassName[] = L"DeskmeshClipboardListener";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = [](HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT {
        auto *self = reinterpret_cast<WindowsClipboard::Impl *>(
            GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (message) {
        case WM_NCCREATE: {
            auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            return TRUE;
        }
        case WM_CLIPBOARDUPDATE:
            if (self)
                self->onClipboardUpdate();
            return 0;
        case WM_CLOSE:
            RemoveClipboardFormatListener(hwnd);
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
                           "cannot register clipboard window class: "
                               + win::lastErrorMessage()));
        return;
    }

    HWND listenerWindow = CreateWindowExW(0, kClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                          nullptr, wc.hInstance, this);
    if (!listenerWindow) {
        finishStart(Status(StatusCode::Internal,
                           "cannot create clipboard listener window: "
                               + win::lastErrorMessage()));
        return;
    }

    {
        std::lock_guard<std::mutex> lock(windowMutex);
        this->window = listenerWindow;
        threadId = GetCurrentThreadId();
    }

    if (!AddClipboardFormatListener(listenerWindow)) {
        finishStart(Status(StatusCode::Internal,
                           "AddClipboardFormatListener failed: "
                               + win::lastErrorMessage()));
        DestroyWindow(listenerWindow);
        std::lock_guard<std::mutex> lock(windowMutex);
        this->window = nullptr;
        return;
    }

    finishStart(Status());

    if (stopRequested.load()) {
        PostMessageW(listenerWindow, WM_CLOSE, 0, 0);
    }

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    std::lock_guard<std::mutex> lock(windowMutex);
    this->window = nullptr;
    threadId = 0;
}

void WindowsClipboard::Impl::onClipboardUpdate()
{
    const DWORD sequence = GetClipboardSequenceNumber();
    // Suppress updates caused by this process: the flag covers the window
    // between EmptyClipboard() and recording the final sequence number.
    if (writing.load() || (sequence != 0 && sequence == ignoredSequence.load()))
        return;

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

void WindowsClipboard::setCallback(std::function<void()> callback)
{
    std::lock_guard<std::mutex> lock(impl_->callbackMutex);
    impl_->callback = std::move(callback);
}

std::vector<std::string> WindowsClipboard::mimeTypes(
    ClipboardSelection selection) const
{
    if (selection == ClipboardSelection::Primary)
        return {};
    return mimeTypes();
}

std::vector<uint8_t> WindowsClipboard::read(ClipboardSelection selection,
                                            const std::string &mime)
{
    if (selection == ClipboardSelection::Primary)
        return {};
    return read(mime);
}

Status WindowsClipboard::write(ClipboardSelection selection,
                               const std::string &mime,
                               const std::vector<uint8_t> &data)
{
    if (selection == ClipboardSelection::Primary) {
        return Status(StatusCode::NotSupported,
                      "the PRIMARY selection is not available on Windows");
    }
    return write(mime, data);
}

void WindowsClipboard::setCallback(ClipboardSelection selection,
                                   std::function<void()> callback)
{
    if (selection == ClipboardSelection::Primary)
        return;
    setCallback(std::move(callback));
}

std::vector<std::string> WindowsClipboard::Impl::enumerateMimeTypes() const
{
    std::vector<std::string> mimes;

    if (!openClipboard()) {
        logMessage(LogLevel::Warning, "clipboard is busy; cannot enumerate formats");
        return mimes;
    }

    std::vector<UINT> formats;
    UINT format = 0;
    while ((format = EnumClipboardFormats(format)) != 0)
        formats.push_back(format);
    CloseClipboard();

    auto addUnique = [&mimes](const std::string &mime) {
        if (std::find(mimes.begin(), mimes.end(), mime) == mimes.end())
            mimes.push_back(mime);
    };

    for (UINT value : formats) {
        switch (value) {
        case CF_UNICODETEXT:
            addUnique("text/plain;charset=utf-8");
            addUnique("text/plain");
            break;
        case CF_DIB:
        case CF_DIBV5:
            addUnique("image/bmp");
            break;
        case CF_HDROP:
            addUnique("text/uri-list");
            break;
        default:
            if (value < 0xC000)
                break;

            wchar_t name[256] = {};
            const int length = GetClipboardFormatNameW(value, name,
                                                       static_cast<int>(sizeof(name) / sizeof(name[0])));
            if (length <= 0)
                break;

            const std::string formatName = win::wideToUtf8(
                std::wstring(name, static_cast<size_t>(length)));
            if (formatName == "PNG") {
                addUnique("image/png");
            } else if (formatName.find('/') != std::string::npos) {
                addUnique(formatName);
            }
            break;
        }
    }

    return mimes;
}

std::vector<std::string> WindowsClipboard::mimeTypes() const
{
    if (!impl_->started.load())
        return {};
    return impl_->enumerateMimeTypes();
}

std::vector<uint8_t> WindowsClipboard::Impl::readFormatPayload(UINT format) const
{
    if (!openClipboard()) {
        logMessage(LogLevel::Warning, "clipboard is busy; cannot read data");
        return {};
    }

    std::vector<uint8_t> data = readFormat(format);
    CloseClipboard();
    return data;
}

std::vector<uint8_t> WindowsClipboard::read(const std::string &mime)
{
    if (!impl_->started.load())
        return {};

    if (isTextMime(mime)) {
        const std::vector<uint8_t> raw = impl_->readFormatPayload(CF_UNICODETEXT);
        if (!raw.empty())
            return bytesOf(utf16PayloadToUtf8(raw));

        const std::wstring utf8Name = registerFormat("text/plain;charset=utf-8");
        const UINT utf8Format = utf8Name.empty() ? 0 : RegisterClipboardFormatW(utf8Name.c_str());
        if (utf8Format != 0) {
            std::vector<uint8_t> utf8 = impl_->readFormatPayload(utf8Format);
            while (!utf8.empty() && utf8.back() == 0)
                utf8.pop_back();
            return utf8;
        }
        return {};
    }

    if (isPngMime(mime)) {
        const UINT pngFormat = clipboardFormatForMime("image/png");
        return pngFormat ? impl_->readFormatPayload(pngFormat) : std::vector<uint8_t>{};
    }

    if (isBmpMime(mime)) {
        std::vector<uint8_t> dib = impl_->readFormatPayload(CF_DIBV5);
        if (dib.empty())
            dib = impl_->readFormatPayload(CF_DIB);
        return dibToBmp(dib);
    }

    if (isUriListMime(mime)) {
        const std::vector<uint8_t> drop = impl_->readFormatPayload(CF_HDROP);
        return hdropToUriList(drop);
    }

    const UINT format = clipboardFormatForMime(mime);
    if (format == 0 || format < 0xC000)
        return {};
    return impl_->readFormatPayload(format);
}

Status WindowsClipboard::write(const std::string &mime, const std::vector<uint8_t> &data)
{
    if (mime.empty())
        return Status(StatusCode::InvalidArgument, "MIME type must not be empty");
    if (!impl_->started.load())
        return Status(StatusCode::Disconnected, "clipboard is not started");

    struct Payload {
        UINT format;
        std::vector<uint8_t> bytes;
    };
    std::vector<Payload> payloads;

    if (isTextMime(mime)) {
        std::wstring wide;
        const std::string text(data.begin(), data.end());
        if (!win::utf8ToWide(text, &wide))
            return Status(StatusCode::InvalidArgument, "text payload is not valid UTF-8");

        std::vector<uint8_t> utf16((wide.size() + 1) * sizeof(wchar_t), 0);
        if (!wide.empty())
            std::memcpy(utf16.data(), wide.c_str(), wide.size() * sizeof(wchar_t));
        payloads.push_back({CF_UNICODETEXT, std::move(utf16)});

        // Keep a UTF-8 companion for peers that exchange the exact MIME type,
        // but never register it as CF_UNICODETEXT: that would overwrite the
        // UTF-16 payload above with raw UTF-8 and every native Windows
        // consumer would see mojibake.
        const std::wstring utf8Name = registerFormat("text/plain;charset=utf-8");
        const UINT utf8Format = utf8Name.empty() ? 0 : RegisterClipboardFormatW(utf8Name.c_str());
        if (utf8Format != 0)
            payloads.push_back({utf8Format, data});
    } else if (isPngMime(mime)) {
        const UINT format = clipboardFormatForMime(mime);
        if (format == 0)
            return Status(StatusCode::Internal, "cannot register the PNG clipboard format");
        payloads.push_back({format, data});
    } else if (isBmpMime(mime)) {
        const std::vector<uint8_t> dib = bmpToDib(data);
        if (dib.empty())
            return Status(StatusCode::InvalidArgument, "payload is not a BMP file");
        payloads.push_back({CF_DIB, dib});
    } else if (isUriListMime(mime)) {
        const std::vector<uint8_t> drop = uriListToHdrop(data);
        if (drop.empty())
            return Status(StatusCode::InvalidArgument, "payload is not a valid text/uri-list");
        payloads.push_back({CF_HDROP, drop});
    } else {
        const UINT format = clipboardFormatForMime(mime);
        if (format == 0 || format < 0xC000)
            return Status(StatusCode::NotSupported,
                          "cannot register a clipboard format for " + mime);
        payloads.push_back({format, data});
    }

    if (!openClipboard())
        return Status(StatusCode::Disconnected, "clipboard is busy");

    impl_->writing.store(true);
    if (!EmptyClipboard()) {
        impl_->writing.store(false);
        CloseClipboard();
        return Status(StatusCode::Internal,
                      "EmptyClipboard failed: " + win::lastErrorMessage());
    }

    Status result;
    for (const Payload &payload : payloads) {
        const size_t allocation = std::max<size_t>(payload.bytes.size(), 1);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, allocation);
        if (!memory) {
            result = Status(StatusCode::Internal, "cannot allocate clipboard memory");
            break;
        }

        void *target = GlobalLock(memory);
        if (!target) {
            GlobalFree(memory);
            result = Status(StatusCode::Internal, "cannot lock clipboard memory");
            break;
        }
        if (!payload.bytes.empty())
            std::memcpy(target, payload.bytes.data(), payload.bytes.size());
        GlobalUnlock(memory);

        if (!SetClipboardData(payload.format, memory)) {
            GlobalFree(memory);
            result = Status(StatusCode::Internal,
                            "SetClipboardData failed: " + win::lastErrorMessage());
            break;
        }
    }

    // Record the final sequence number while the flag still suppresses the
    // listener, so the update posted by our own write() is never forwarded.
    if (result)
        impl_->ignoredSequence.store(GetClipboardSequenceNumber());
    impl_->writing.store(false);
    CloseClipboard();

    return result;
}

} // namespace

namespace win {

std::unique_ptr<IClipboard> createClipboard()
{
    return std::make_unique<WindowsClipboard>();
}

} // namespace win
} // namespace deskmesh
