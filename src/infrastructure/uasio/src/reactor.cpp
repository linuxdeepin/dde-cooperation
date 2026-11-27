// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// Single-threaded readiness reactor backing uasio's async socket operations.
//
// The previous implementation spawned one detached thread per pending
// operation, each polling a single descriptor. That is correct but creates
// tens of thousands of short-lived threads during a bulk transfer and adds a
// wakeup + post per readiness event. This reactor keeps one epoll instance and
// one thread per io_context, and posts completion handlers back to the
// io_context, preserving asio-like semantics (handlers run on the io_context
// thread).

#include "io_context.h"

#if defined(UASIO_HAS_EPOLL_REACTOR)

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cerrno>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace uasio {
namespace detail {

class io_reactor
{
public:
    explicit io_reactor(io_context &ctx)
        : ctx_(ctx), epoll_fd_(::epoll_create1(EPOLL_CLOEXEC)),
          wake_fd_(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC))
    {
        if (epoll_fd_ < 0 || wake_fd_ < 0) {
            const int error = errno;
            if (epoll_fd_ >= 0)
                ::close(epoll_fd_);
            if (wake_fd_ >= 0)
                ::close(wake_fd_);
            throw std::system_error(error, std::system_category(),
                                    "uasio reactor creation failed");
        }

        epoll_event ev = {};
        ev.events = EPOLLIN;
        ev.data.fd = wake_fd_;
        if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, wake_fd_, &ev) < 0) {
            const int error = errno;
            ::close(wake_fd_);
            ::close(epoll_fd_);
            throw std::system_error(error, std::system_category(),
                                    "uasio reactor wakeup registration failed");
        }

        thread_ = std::thread([this]() { run(); });
    }

    ~io_reactor()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        const uint64_t one = 1;
        ssize_t ignored = ::write(wake_fd_, &one, sizeof(one));
        (void)ignored;
        if (thread_.joinable())
            thread_.join();
        ::close(wake_fd_);
        ::close(epoll_fd_);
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
                    if (added)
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

                    if (!arm(fd, w, added)) {
                        // The descriptor is gone (or epoll refused it). Complete
                        // every waiter so callers retry and observe the real
                        // socket error instead of hanging.
                        for (auto &h : w.read)
                            failed.push_back(std::move(h));
                        for (auto &h : w.write)
                            failed.push_back(std::move(h));
                        waits_.erase(it);
                    }
                }
            }
        }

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

            auto &w = it->second;
            for (auto &handler : w.read)
                done.push_back(std::move(handler));
            for (auto &handler : w.write)
                done.push_back(std::move(handler));
            waits_.erase(it);
            ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
        }

        for (auto &handler : done)
            ctx_.post([handler = std::move(handler)]() mutable { handler(true); });
    }

private:
    struct waiters {
        std::vector<std::function<void(bool)>> read;
        std::vector<std::function<void(bool)>> write;

        bool empty() const { return read.empty() && write.empty(); }

        uint32_t events() const
        {
            uint32_t ev = 0;
            if (!read.empty())
                ev |= EPOLLIN | EPOLLRDHUP;
            if (!write.empty())
                ev |= EPOLLOUT;
            return ev;
        }
    };

    // Add or update the epoll registration for fd. Caller holds mutex_.
    bool arm(int fd, waiters &w, bool added)
    {
        epoll_event ev = {};
        ev.events = w.events();
        ev.data.fd = fd;

        const int op = added ? EPOLL_CTL_ADD : EPOLL_CTL_MOD;
        return ::epoll_ctl(epoll_fd_, op, fd, &ev) == 0;
    }

    void run()
    {
        epoll_event events[64];
        while (!stopping_) {
            const int count = ::epoll_wait(epoll_fd_, events, 64, -1);
            if (count < 0) {
                if (errno == EINTR)
                    continue;
                break;
            }

            for (int i = 0; i < count; ++i) {
                const int fd = events[i].data.fd;
                const uint32_t revents = events[i].events;

                if (fd == wake_fd_) {
                    uint64_t value = 0;
                    while (::read(wake_fd_, &value, sizeof(value)) > 0)
                        ;
                    if (stopping_)
                        break;
                    continue;
                }

                std::vector<std::function<void(bool)>> done;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    auto it = waits_.find(fd);
                    if (it == waits_.end())
                        continue;

                    waiters &w = it->second;
                    if (revents & (EPOLLIN | EPOLLRDHUP | EPOLLHUP | EPOLLERR)) {
                        for (auto &handler : w.read)
                            done.push_back(std::move(handler));
                        w.read.clear();
                    }
                    if (revents & (EPOLLOUT | EPOLLHUP | EPOLLERR)) {
                        for (auto &handler : w.write)
                            done.push_back(std::move(handler));
                        w.write.clear();
                    }

                    if (w.empty()) {
                        waits_.erase(it);
                        ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
                    } else if (!arm(fd, w, false)) {
                        // The descriptor disappeared while a wait was pending.
                        // Complete the remaining waiters so they retry and see
                        // the closed socket.
                        for (auto &handler : w.read)
                            done.push_back(std::move(handler));
                        for (auto &handler : w.write)
                            done.push_back(std::move(handler));
                        waits_.erase(it);
                    }
                }

                for (auto &handler : done)
                    ctx_.post([handler = std::move(handler)]() mutable { handler(false); });
            }
        }
    }

    io_context &ctx_;
    int epoll_fd_;
    int wake_fd_;
    std::mutex mutex_;
    std::unordered_map<int, waiters> waits_;
    std::thread thread_;
    std::atomic<bool> stopping_{false};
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
                // Fall back to completing the operation so the caller retries
                // and observes a socket error instead of blocking forever.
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

#endif // UASIO_HAS_EPOLL_REACTOR
