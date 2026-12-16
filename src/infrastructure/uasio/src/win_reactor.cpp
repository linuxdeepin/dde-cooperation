// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// Windows readiness reactor backing uasio's async socket operations.
//
// The previous fallback spawned one detached thread per pending operation and
// polled a single descriptor. Those threads could not be cancelled: closing a
// socket left them polling a stale descriptor and, for accept, writing into a
// session socket that might already be gone. This reactor keeps one thread per
// io_context, rebuilds the select() sets from the registered waits, and is
// woken by a loopback datagram pair so close()/cancel() can complete pending
// handlers with operation_aborted before the descriptor is released.

#ifndef FD_SETSIZE
#define FD_SETSIZE 1024
#endif

#include "io_context.h"

#if defined(UASIO_HAS_WIN_REACTOR)

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cstdint>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace uasio {
namespace detail {

namespace {

SOCKET create_wake_socket(sockaddr_in *address, int *length)
{
    SOCKET fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd == INVALID_SOCKET)
        return INVALID_SOCKET;

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(fd, reinterpret_cast<sockaddr *>(&addr), static_cast<int>(sizeof(addr))) == SOCKET_ERROR
        || ::getsockname(fd, reinterpret_cast<sockaddr *>(&addr), length) == SOCKET_ERROR) {
        ::closesocket(fd);
        return INVALID_SOCKET;
    }

    *address = addr;
    u_long mode = 1;
    ::ioctlsocket(fd, FIONBIO, &mode);
    return fd;
}

} // namespace

class io_reactor
{
public:
    explicit io_reactor(io_context &ctx)
        : ctx_(ctx)
    {
        int length = sizeof(wake_address_);
        wake_receive_ = create_wake_socket(&wake_address_, &length);
        if (wake_receive_ == INVALID_SOCKET)
            throw std::system_error(WSAGetLastError(), std::system_category(),
                                    "uasio reactor wakeup socket failed");

        wake_send_ = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (wake_send_ == INVALID_SOCKET
            || ::connect(wake_send_, reinterpret_cast<sockaddr *>(&wake_address_),
                         static_cast<int>(sizeof(wake_address_))) == SOCKET_ERROR) {
            const int error = WSAGetLastError();
            if (wake_send_ != INVALID_SOCKET)
                ::closesocket(wake_send_);
            ::closesocket(wake_receive_);
            throw std::system_error(error, std::system_category(),
                                    "uasio reactor wakeup socket failed");
        }

        u_long mode = 1;
        ::ioctlsocket(wake_send_, FIONBIO, &mode);

        thread_ = std::thread([this]() { run(); });
    }

    ~io_reactor()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        wake();
        if (thread_.joinable())
            thread_.join();

        if (wake_send_ != INVALID_SOCKET)
            ::closesocket(wake_send_);
        if (wake_receive_ != INVALID_SOCKET)
            ::closesocket(wake_receive_);
    }

    void start_wait(int fd, int flags, std::function<void(bool)> &&handler)
    {
        std::vector<std::function<void(bool)>> failed;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) {
                failed.push_back(std::move(handler));
            } else {
                auto it = waits_.find(fd);
                const bool added = (it == waits_.end());
                if (added)
                    it = waits_.emplace(fd, waiters()).first;

                waiters &w = it->second;
                const bool want_read = (flags & io_context::wait_read) != 0;
                const bool want_write = (flags & io_context::wait_write) != 0;
                if (!want_read && !want_write) {
                    // Nothing to wait for: complete as cancelled instead of
                    // silently dropping the handler.
                    failed.push_back(std::move(handler));
                    if (added && w.empty())
                        waits_.erase(it);
                } else {
                    if (want_read && want_write) {
                        // One handler per direction; std::function is copyable.
                        w.read.push_back(handler);
                        w.write.push_back(std::move(handler));
                    } else if (want_read) {
                        w.read.push_back(std::move(handler));
                    } else {
                        w.write.push_back(std::move(handler));
                    }
                }
            }
        }

        wake();
        for (auto &h : failed)
            ctx_.post([handler = std::move(h)]() mutable { handler(true); });
    }

    void cancel_wait(int fd)
    {
        std::vector<std::function<void(bool)>> done;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = waits_.find(fd);
            if (it == waits_.end())
                return;

            for (auto &handler : it->second.read)
                done.push_back(std::move(handler));
            for (auto &handler : it->second.write)
                done.push_back(std::move(handler));
            waits_.erase(it);
        }

        wake();
        for (auto &handler : done)
            ctx_.post([handler = std::move(handler)]() mutable { handler(true); });
    }

private:
    struct waiters {
        std::vector<std::function<void(bool)>> read;
        std::vector<std::function<void(bool)>> write;

        bool empty() const { return read.empty() && write.empty(); }
    };

    void wake()
    {
        const char byte = 1;
        ::send(wake_send_, &byte, 1, 0);
    }

    void drain_wakeup()
    {
        char buffer[64];
        for (;;) {
            const int received = ::recv(wake_receive_, buffer, static_cast<int>(sizeof(buffer)), 0);
            if (received <= 0)
                break;
        }
    }

    void run()
    {
        for (;;) {
            fd_set readfds;
            fd_set writefds;
            FD_ZERO(&readfds);
            FD_ZERO(&writefds);
            std::vector<std::function<void(bool)>> overflow;

            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (stopping_)
                    return;

                FD_SET(wake_receive_, &readfds);
                int read_slots = 1; // wake socket
                int write_slots = 0;
                for (auto it = waits_.begin(); it != waits_.end();) {
                    waiters &w = it->second;
                    if (!w.read.empty()) {
                        if (read_slots < FD_SETSIZE) {
                            FD_SET(static_cast<SOCKET>(it->first), &readfds);
                            ++read_slots;
                        } else {
                            for (auto &handler : w.read)
                                overflow.push_back(std::move(handler));
                            w.read.clear();
                        }
                    }
                    if (!w.write.empty()) {
                        if (write_slots < FD_SETSIZE) {
                            FD_SET(static_cast<SOCKET>(it->first), &writefds);
                            ++write_slots;
                        } else {
                            for (auto &handler : w.write)
                                overflow.push_back(std::move(handler));
                            w.write.clear();
                        }
                    }

                    if (w.empty())
                        it = waits_.erase(it);
                    else
                        ++it;
                }
            }

            for (auto &handler : overflow)
                ctx_.post([handler = std::move(handler)]() mutable { handler(true); });

            // nfds is ignored by Winsock; the wake socket keeps select() from
            // blocking forever when a new wait is registered.
            const int ready = ::select(0, &readfds, &writefds, nullptr, nullptr);
            if (ready == SOCKET_ERROR) {
                const int error = ::WSAGetLastError();
                if (error == WSAEINTR)
                    continue;
                // A descriptor in the set was closed between building the set
                // and select(). cancel_wait() already removed it from waits_,
                // so the next round rebuilds a valid set.
                ::Sleep(1);
                continue;
            }
            if (ready == 0)
                continue;

            if (FD_ISSET(wake_receive_, &readfds))
                drain_wakeup();

            std::vector<std::function<void(bool)>> done;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (auto it = waits_.begin(); it != waits_.end();) {
                    waiters &w = it->second;
                    if (!w.read.empty() && FD_ISSET(static_cast<SOCKET>(it->first), &readfds)) {
                        for (auto &handler : w.read)
                            done.push_back(std::move(handler));
                        w.read.clear();
                    }
                    if (!w.write.empty() && FD_ISSET(static_cast<SOCKET>(it->first), &writefds)) {
                        for (auto &handler : w.write)
                            done.push_back(std::move(handler));
                        w.write.clear();
                    }

                    if (w.empty())
                        it = waits_.erase(it);
                    else
                        ++it;
                }
            }

            for (auto &handler : done)
                ctx_.post([handler = std::move(handler)]() mutable { handler(false); });
        }
    }

    io_context &ctx_;
    SOCKET wake_receive_ { INVALID_SOCKET };
    SOCKET wake_send_ { INVALID_SOCKET };
    sockaddr_in wake_address_ {};
    std::mutex mutex_;
    std::unordered_map<int, waiters> waits_;
    std::thread thread_;
    bool stopping_ { false };
};

} // namespace detail

void io_context::start_async_wait(int fd, int flags,
                                  std::function<void(bool)> &&handler)
{
    std::shared_ptr<detail::io_reactor> reactor;
    {
        std::lock_guard<std::mutex> lock(reactor_mutex_);
        if (!reactor_) {
            try {
                reactor_ = std::make_shared<detail::io_reactor>(*this);
            } catch (...) {
                // Complete the operation so the caller retries and observes a
                // socket error instead of blocking forever.
                post([handler = std::move(handler)]() mutable { handler(true); });
                return;
            }
        }
        reactor = reactor_;
    }
    reactor->start_wait(fd, flags, std::move(handler));
}

void io_context::cancel_async_wait(int fd)
{
    std::shared_ptr<detail::io_reactor> reactor;
    {
        std::lock_guard<std::mutex> lock(reactor_mutex_);
        reactor = reactor_;
    }
    if (reactor)
        reactor->cancel_wait(fd);
}

} // namespace uasio

#endif // UASIO_HAS_WIN_REACTOR
