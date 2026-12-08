// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <X11/Xlib.h>

#include <mutex>
#include <string>

namespace deskmesh::detail {

// Must be called before the first Xlib call made by the library. Safe to call
// repeatedly; the actual XInitThreads() runs once per process.
void ensureXlibThreads();

// Owns a Display connection. The handle itself is not thread-safe; callers
// serialize access through mutex() or by keeping the connection confined to a
// single worker thread.
class DisplayHandle {
public:
    DisplayHandle() = default;
    ~DisplayHandle();

    DisplayHandle(const DisplayHandle &) = delete;
    DisplayHandle &operator=(const DisplayHandle &) = delete;

    bool open(const char *name = nullptr);
    void close();

    Display *get() const noexcept { return dpy_; }
    std::mutex &mutex() noexcept { return mutex_; }
    explicit operator bool() const noexcept { return dpy_ != nullptr; }

private:
    Display *dpy_ = nullptr;
    std::mutex mutex_;
};

// Process-wide Xlib error handler that logs instead of terminating the
// process. Xlib's default handler calls exit(), which is unacceptable for a
// library that may send events to a requestor window that has already gone
// away. Reference-counted: installed on the first guard, restored after the
// last one. Applications that install their own handler afterwards take
// precedence for the remainder of the process lifetime.
class XErrorGuard {
public:
    XErrorGuard();
    ~XErrorGuard();

    XErrorGuard(const XErrorGuard &) = delete;
    XErrorGuard &operator=(const XErrorGuard &) = delete;
};

// Scoped trap used to turn an asynchronous X error (notably BadAccess from
// XGrabKey) into a queryable flag. Traps are serialized process-wide because
// Xlib has a single global error handler; they must not be nested.
class XErrorTrap {
public:
    XErrorTrap();
    ~XErrorTrap();

    XErrorTrap(const XErrorTrap &) = delete;
    XErrorTrap &operator=(const XErrorTrap &) = delete;

    bool hasError() const noexcept { return hasError_; }
    int errorCode() const noexcept { return errorCode_; }

private:
    static int handle(Display *display, XErrorEvent *event);

    bool hasError_ = false;
    int errorCode_ = 0;
    XErrorHandler previous_ = nullptr;
    std::unique_lock<std::mutex> lock_;
};

std::string xErrorText(Display *display, int errorCode);

// Writes one byte to a self-pipe used only as an I/O wake-up hint. Retries on
// EINTR; EAGAIN/EPIPE are harmless (the pipe is not a data channel).
void writeWakeByte(int fd);

} // namespace deskmesh::detail
