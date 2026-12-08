// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "x11util.h"

#include "deskmesh/log.h"

#include <cerrno>
#include <mutex>

#include <unistd.h>

namespace deskmesh::detail {
namespace {

std::mutex g_guardMutex;
int g_guardCount = 0;
XErrorHandler g_previousHandler = nullptr;

int guardedErrorHandler(Display *display, XErrorEvent *event)
{
    char text[256] = {};
    XGetErrorText(display, event->error_code, text, sizeof(text));

    logMessage(LogLevel::Warning,
               std::string("X11 protocol error swallowed: ") + text + " (request "
                   + std::to_string(event->request_code) + "."
                   + std::to_string(event->minor_code) + ")");
    return 0;
}

std::mutex g_trapMutex;
thread_local XErrorTrap *g_activeTrap = nullptr;

} // namespace

void ensureXlibThreads()
{
    static std::once_flag flag;
    std::call_once(flag, [] {
        if (!XInitThreads())
            logMessage(LogLevel::Warning, "XInitThreads() failed; Xlib calls may not be thread-safe");
    });
}

DisplayHandle::~DisplayHandle()
{
    close();
}

bool DisplayHandle::open(const char *name)
{
    if (dpy_)
        return true;

    ensureXlibThreads();
    dpy_ = XOpenDisplay(name);
    return dpy_ != nullptr;
}

void DisplayHandle::close()
{
    if (!dpy_)
        return;

    XSync(dpy_, False);
    XCloseDisplay(dpy_);
    dpy_ = nullptr;
}

XErrorGuard::XErrorGuard()
{
    std::lock_guard<std::mutex> lock(g_guardMutex);
    if (g_guardCount++ == 0)
        g_previousHandler = XSetErrorHandler(guardedErrorHandler);
}

XErrorGuard::~XErrorGuard()
{
    std::lock_guard<std::mutex> lock(g_guardMutex);
    if (--g_guardCount == 0) {
        XSetErrorHandler(g_previousHandler);
        g_previousHandler = nullptr;
    }
}

XErrorTrap::XErrorTrap()
    : lock_(g_trapMutex)
{
    previous_ = XSetErrorHandler(&XErrorTrap::handle);
    g_activeTrap = this;
}

XErrorTrap::~XErrorTrap()
{
    XSetErrorHandler(previous_);
    g_activeTrap = nullptr;
}

int XErrorTrap::handle(Display *display, XErrorEvent *event)
{
    (void)display;
    if (g_activeTrap) {
        g_activeTrap->hasError_ = true;
        g_activeTrap->errorCode_ = event->error_code;
    }
    return 0;
}

std::string xErrorText(Display *display, int errorCode)
{
    char buffer[256] = {};
    XGetErrorText(display, errorCode, buffer, sizeof(buffer));
    return std::string(buffer);
}

void writeWakeByte(int fd)
{
    if (fd < 0)
        return;

    const char byte = 1;
    ssize_t written = -1;
    do {
        written = ::write(fd, &byte, 1);
    } while (written < 0 && errno == EINTR);

    // EAGAIN (pipe full) and EPIPE (reader gone) are harmless: the byte is
    // only a hint that the I/O thread should wake up, not a data channel.
    (void)written;
}

} // namespace deskmesh::detail
