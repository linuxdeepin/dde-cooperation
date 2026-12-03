// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef UASIO_ASIO_COMPAT_H
#define UASIO_ASIO_COMPAT_H

/**
 * @file asio_compat.h
 * @brief Compatibility layer that maps asio:: usage to uasio:: implementations.
 *
 * Include this header instead of <asio.hpp> to transparently redirect all
 * asio::-prefixed types and free functions to the self-developed uasio library.
 */

#include "asio.h"   // uasio umbrella header

#include <chrono>
#include <cstring>
#include <thread>
#include <utility>
#include <functional>

// Platform socket option headers
#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <mswsock.h>
#else
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <netinet/tcp.h>
    #include <arpa/inet.h>
#endif

// ---------------------------------------------------------------------------
// Macros used by netutil service.h template methods
// ---------------------------------------------------------------------------
#define ASIO_INITFN_RESULT_TYPE(h, sig) void
#define ASIO_MOVE_ARG(x) x

namespace uasio {

// ---------------------------------------------------------------------------
// Top-level type aliases
// ---------------------------------------------------------------------------
using io_service    = io_context;
using system_error  = std::system_error;

// ---------------------------------------------------------------------------
// system_timer: asio-compatible wall-clock timer.
//
// uasio::steady_timer is monotonic; code ported from asio::system_timer uses
// std::chrono::system_clock time points, so this adapter keeps the wall-clock
// API and translates the remaining duration for the monotonic implementation.
// ---------------------------------------------------------------------------
class system_timer {
public:
    using clock_type = std::chrono::system_clock;
    using time_point = clock_type::time_point;
    using duration   = clock_type::duration;

    explicit system_timer(io_context& io_context)
        : timer_(io_context), expiry_(clock_type::now()) {}

    explicit system_timer(io_context::executor_type ex)
        : timer_(ex), expiry_(clock_type::now()) {}

    system_timer(io_context& io_context, const time_point& expiry_time)
        : timer_(io_context), expiry_(expiry_time) {}

    system_timer(io_context& io_context, const duration& expiry_time)
        : timer_(io_context), expiry_(clock_type::now() + expiry_time) {}

    time_point expires_at() const { return expiry_; }

    void expires_at(const time_point& expiry_time) { expiry_ = expiry_time; }

    void expires_at(const time_point& expiry_time, error_code& ec)
    {
        expiry_ = expiry_time;
        ec.clear();
    }

    duration expires_from_now() const { return expiry_ - clock_type::now(); }

    void expires_from_now(const duration& expiry_time)
    {
        expiry_ = clock_type::now() + expiry_time;
    }

    void expires_from_now(const duration& expiry_time, error_code& ec)
    {
        expiry_ = clock_type::now() + expiry_time;
        ec.clear();
    }

    template <typename WaitHandler>
    void async_wait(WaitHandler&& handler)
    {
        duration remaining = expiry_ - clock_type::now();
        if (remaining < duration::zero())
            remaining = duration::zero();
        timer_.expires_from_now(
            std::chrono::duration_cast<steady_timer::duration>(remaining));
        timer_.async_wait(std::forward<WaitHandler>(handler));
    }

    void wait(error_code& ec)
    {
        while (clock_type::now() < expiry_) {
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                expiry_ - clock_type::now());
            if (left > std::chrono::milliseconds(20))
                left = std::chrono::milliseconds(20);
            if (left < std::chrono::milliseconds(1))
                left = std::chrono::milliseconds(1);
            std::this_thread::sleep_for(left);
        }
        ec.clear();
    }

    std::size_t cancel() { return timer_.cancel(); }

    std::size_t cancel(error_code& ec)
    {
        ec.clear();
        return timer_.cancel();
    }

private:
    steady_timer timer_;
    time_point expiry_;
};

// ---------------------------------------------------------------------------
// socket_base: common socket option base (compat with asio::socket_base)
// ---------------------------------------------------------------------------
class socket_base {
public:
    class receive_buffer_size {
    public:
        explicit receive_buffer_size(int v = 0) : value_(v) {}
        int value() const { return value_; }
        int level() const { return SOL_SOCKET; }
        int name() const { return SO_RCVBUF; }
        const void* data() const { return &value_; }
        int size() const { return sizeof(value_); }
    private:
        int value_;
    };

    class send_buffer_size {
    public:
        explicit send_buffer_size(int v = 0) : value_(v) {}
        int value() const { return value_; }
        int level() const { return SOL_SOCKET; }
        int name() const { return SO_SNDBUF; }
        const void* data() const { return &value_; }
        int size() const { return sizeof(value_); }
    private:
        int value_;
    };
};

// ---------------------------------------------------------------------------
// detail::socket_option::boolean — generic boolean socket option
// ---------------------------------------------------------------------------
namespace detail {
namespace socket_option {

template <int Level, int Name>
class boolean {
public:
    explicit boolean(bool v = true) : value_(v ? 1 : 0) {}
    bool value() const { return value_ != 0; }
    int level() const { return Level; }
    int name() const { return Name; }
    const void* data() const { return &value_; }
    int size() const { return sizeof(value_); }
private:
    int value_;
};

} // namespace socket_option
} // namespace detail

// ---------------------------------------------------------------------------
// ip namespace
// ---------------------------------------------------------------------------
namespace ip {

// make_address: returns uasio::ip::address (compat with asio::ip::make_address)
inline address make_address(const std::string& str) {
    error_code ec;
    return address::from_string(str, ec);
}

inline address make_address(const char* str) {
    error_code ec;
    return address::from_string(str, ec);
}

namespace tcp {

inline address_family v4() { return address_family::ipv4; }
inline address_family v6() { return address_family::ipv6; }

using socket    = uasio::socket;
using endpoint  = uasio::endpoint;
using acceptor  = uasio::tcp_acceptor;
using resolver  = uasio::resolver;

// Socket options
class no_delay {
public:
    explicit no_delay(bool v = true) : value_(v ? 1 : 0) {}
    bool value() const { return value_ != 0; }
    int level() const { return IPPROTO_TCP; }
    int name() const { return TCP_NODELAY; }
    const void* data() const { return &value_; }
    int size() const { return sizeof(value_); }
private:
    int value_;
};

} // namespace tcp

namespace udp {

inline address_family v4() { return address_family::ipv4; }
inline address_family v6() { return address_family::ipv6; }

using socket    = uasio::socket;
using endpoint  = uasio::endpoint;
using resolver  = uasio::resolver;

} // namespace udp

namespace multicast {

class join_group {
public:
    explicit join_group(const address& addr) {
        std::memset(&mreq_, 0, sizeof(mreq_));
        std::string s = addr.to_string();
#ifdef _WIN32
        mreq_.imr_multiaddr.S_un.S_addr = inet_addr(s.c_str());
        mreq_.imr_interface.S_un.S_addr = htonl(INADDR_ANY);
#else
        inet_pton(AF_INET, s.c_str(), &mreq_.imr_multiaddr);
        mreq_.imr_interface.s_addr = htonl(INADDR_ANY);
#endif
    }
    int level() const { return IPPROTO_IP; }
    int name() const { return IP_ADD_MEMBERSHIP; }
    const void* data() const { return &mreq_; }
    int size() const { return static_cast<int>(sizeof(mreq_)); }
private:
    struct ip_mreq mreq_;
};

class leave_group {
public:
    explicit leave_group(const address& addr) {
        std::memset(&mreq_, 0, sizeof(mreq_));
        std::string s = addr.to_string();
#ifdef _WIN32
        mreq_.imr_multiaddr.S_un.S_addr = inet_addr(s.c_str());
        mreq_.imr_interface.S_un.S_addr = htonl(INADDR_ANY);
#else
        inet_pton(AF_INET, s.c_str(), &mreq_.imr_multiaddr);
        mreq_.imr_interface.s_addr = htonl(INADDR_ANY);
#endif
    }
    int level() const { return IPPROTO_IP; }
    int name() const { return IP_DROP_MEMBERSHIP; }
    const void* data() const { return &mreq_; }
    int size() const { return static_cast<int>(sizeof(mreq_)); }
private:
    struct ip_mreq mreq_;
};

} // namespace multicast

} // namespace ip

// ---------------------------------------------------------------------------
// ssl::context_base — static constants (compat with asio::ssl::context_base)
// ---------------------------------------------------------------------------
namespace ssl {
struct context_base {
    static constexpr method tls     = method::tls;
    static constexpr method tlsv12  = method::tlsv12;
    static constexpr method tlsv13  = method::tlsv13;
    static constexpr method sslv23  = method::sslv23;
    static constexpr file_format pem = file_format::pem;
    static constexpr long default_workarounds = 0;
    static constexpr long no_sslv2  = 0;
    static constexpr long no_sslv3  = 0;
    static constexpr long single_dh_use = 0;
};
} // namespace ssl

// ---------------------------------------------------------------------------
// Free functions (compat with asio::write, asio::connect, asio::async_connect)
// ---------------------------------------------------------------------------

// write: loop write_some until all data is sent
template <typename SyncWriteStream, typename BufferSequence>
std::size_t write(SyncWriteStream& s, const BufferSequence& buffers, error_code& ec)
{
    const void* data_ptr = buffers.data();
    std::size_t total = buffers.size();
    std::size_t sent = 0;
    const char* ptr = static_cast<const char*>(data_ptr);
    while (sent < total) {
        std::size_t n = s.write_some(ptr + sent, total - sent, ec);
        if (ec) break;
        sent += n;
        if (n == 0) break;
    }
    return sent;
}

// connect: iterate endpoints, try connect on each
template <typename Socket, typename EndpointSequence>
endpoint connect(Socket& sock, const EndpointSequence& endpoints, error_code& ec)
{
    endpoint result;
    for (auto it = endpoints.begin(); it != endpoints.end(); ++it) {
        const endpoint& ep = it->get_endpoint();
        sock.connect(ep, ec);
        if (!ec) {
            result = ep;
            break;
        }
    }
    return result;
}

// async_connect: async version of connect
template <typename Socket, typename EndpointSequence, typename Handler>
void async_connect(Socket& sock, const EndpointSequence& endpoints, Handler&& handler)
{
    auto it = endpoints.begin();
    auto end_it = endpoints.end();
    if (it == end_it) {
        sock.get_executor().context().post(
            [handler = std::forward<Handler>(handler)]() mutable {
                if constexpr (std::is_invocable_v<Handler&, const error_code&, const endpoint&>) {
                    handler(make_error_code(error::connection_refused), endpoint());
                } else {
                    handler(make_error_code(error::connection_refused));
                }
            });
        return;
    }
    const auto ep = it->get_endpoint();
    sock.async_connect(ep, [handler = std::forward<Handler>(handler), ep](const error_code& ec) mutable {
        if constexpr (std::is_invocable_v<Handler&, const error_code&, const endpoint&>) {
            handler(ec, ep);
        } else {
            handler(ec);
        }
    });
}

// bind_executor: return handler as-is (strand wrapping handled by callers
// that pass strand directly to async methods)
template <typename Executor, typename Handler>
auto bind_executor(const Executor&, Handler&& handler) -> typename std::decay<Handler>::type
{
    return std::forward<Handler>(handler);
}

} // namespace uasio

// ---------------------------------------------------------------------------
// Namespace alias: asio = uasio
// ---------------------------------------------------------------------------
namespace asio = uasio;

#endif // UASIO_ASIO_COMPAT_H
