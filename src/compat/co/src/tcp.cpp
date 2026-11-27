// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "co/tcp.h"
#include "co/co/sock.h"

#include <cstring>
#include <thread>
#include <atomic>

#if defined(_WIN32) || defined(__WIN32__) || defined(WIN32)
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  pragma comment(lib, "ws2_32.lib")
   using socket_t = SOCKET;
#  define CO_INVALID_SOCKET INVALID_SOCKET
#  define CO_CLOSE_SOCKET closesocket
#  define CO_ERRNO WSAGetLastError()
#  ifndef MSG_NOSIGNAL
#    define MSG_NOSIGNAL 0
#  endif
#else
#  include <sys/socket.h>
#  include <netinet/in.h>
#  include <arpa/inet.h>
#  include <unistd.h>
#  include <fcntl.h>
#  include <errno.h>
#  include <poll.h>
   using socket_t = int;
#  define CO_INVALID_SOCKET (-1)
#  define CO_CLOSE_SOCKET ::close
#  define CO_ERRNO errno
#endif

// ---- tcp::Connection ----

int64 tcp::Connection::recv(void* buf, int n, int ms) {
    if (_fd < 0) return -1;
    if (ms > 0) {
#if !defined(_WIN32)
        struct pollfd pfd;
        pfd.fd = _fd;
        pfd.events = POLLIN;
        int ret = ::poll(&pfd, 1, ms);
        if (ret <= 0) return ret; // timeout or error
#else
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(_fd, &rfds);
        struct timeval tv;
        tv.tv_sec = ms / 1000;
        tv.tv_usec = (ms % 1000) * 1000;
        int ret = ::select(0, &rfds, nullptr, nullptr, &tv);
        if (ret <= 0) return ret;
#endif
    }
    return static_cast<int64>(::recv(_fd, static_cast<char*>(buf), n, 0));
}

int64 tcp::Connection::send(const void* buf, int n, int ms) {
    if (_fd < 0) return -1;
    if (ms > 0) {
#if !defined(_WIN32)
        struct pollfd pfd;
        pfd.fd = _fd;
        pfd.events = POLLOUT;
        int ret = ::poll(&pfd, 1, ms);
        if (ret <= 0) return ret;
#else
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(_fd, &wfds);
        struct timeval tv;
        tv.tv_sec = ms / 1000;
        tv.tv_usec = (ms % 1000) * 1000;
        int ret = ::select(0, nullptr, &wfds, nullptr, &tv);
        if (ret <= 0) return ret;
#endif
    }
    return static_cast<int64>(::send(_fd, static_cast<const char*>(buf), n, MSG_NOSIGNAL));
}

void tcp::Connection::close(int /*ms*/) {
    if (_fd >= 0) {
        CO_CLOSE_SOCKET(_fd);
        _fd = -1;
    }
}

void tcp::Connection::reset(int /*ms*/) {
    if (_fd >= 0) {
        ::shutdown(_fd, 2 /* SHUT_RDWR */);
        CO_CLOSE_SOCKET(_fd);
        _fd = -1;
    }
}

fastring tcp::Connection::strerror() {
    return fastring(::strerror(CO_ERRNO));
}

// ---- tcp::Server ----

struct ServerImpl {
    std::atomic<bool> running{false};
    socket_t listen_fd{CO_INVALID_SOCKET};
    tcp::Server::ConnectionCallback on_conn;
    tcp::Server::ExitCallback on_exit_cb;
    std::thread accept_thread;
    char ip[64]{};
    int port{0};
};

tcp::Server::~Server() {
    exit();
}

void tcp::Server::on_connection(ConnectionCallback cb) {
    auto* impl = static_cast<ServerImpl*>(_p);
    if (!impl) { _p = impl = new ServerImpl(); }
    impl->on_conn = std::move(cb);
}

void tcp::Server::on_exit(ExitCallback cb) {
    auto* impl = static_cast<ServerImpl*>(_p);
    if (!impl) { _p = impl = new ServerImpl(); }
    impl->on_exit_cb = std::move(cb);
}

void tcp::Server::start(const char* ip, int port, const char* /*key*/, const char* /*ca*/) {
    auto* impl = static_cast<ServerImpl*>(_p);
    if (!impl) { _p = impl = new ServerImpl(); }

    socket_t fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd == CO_INVALID_SOCKET) return;

    int opt = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (ip && ip[0]) {
        ::inet_pton(AF_INET, ip, &addr.sin_addr);
    } else {
        addr.sin_addr.s_addr = INADDR_ANY;
    }

    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        CO_CLOSE_SOCKET(fd);
        return;
    }
    if (::listen(fd, 128) < 0) {
        CO_CLOSE_SOCKET(fd);
        return;
    }

    impl->listen_fd = fd;
    impl->running = true;
    if (ip) {
        std::strncpy(impl->ip, ip, sizeof(impl->ip) - 1);
    }
    impl->port = port;

    impl->accept_thread = std::thread([impl]() {
        while (impl->running) {
            struct sockaddr_in cli_addr{};
            socklen_t cli_len = sizeof(cli_addr);
            socket_t conn_fd = ::accept(impl->listen_fd,
                reinterpret_cast<struct sockaddr*>(&cli_addr), &cli_len);
            if (conn_fd == CO_INVALID_SOCKET) {
                if (!impl->running) break;
                continue;
            }
            if (impl->on_conn) {
                tcp::Connection conn(static_cast<int>(conn_fd));
                impl->on_conn(std::move(conn));
            } else {
                CO_CLOSE_SOCKET(conn_fd);
            }
        }
        if (impl->on_exit_cb) {
            impl->on_exit_cb();
        }
    });
}

void tcp::Server::exit() {
    auto* impl = static_cast<ServerImpl*>(_p);
    if (!impl) return;
    impl->running = false;
    if (impl->listen_fd != CO_INVALID_SOCKET) {
        // Wake up a blocking accept() before closing the listening socket.
#if defined(_WIN32)
        ::shutdown(impl->listen_fd, SD_BOTH);
#else
        ::shutdown(impl->listen_fd, SHUT_RDWR);
#endif
        CO_CLOSE_SOCKET(impl->listen_fd);
        impl->listen_fd = CO_INVALID_SOCKET;
    }
    if (impl->accept_thread.joinable()) {
        impl->accept_thread.join();
    }
    delete impl;
    _p = nullptr;
}

int tcp::Server::conn_num() const { return 0; }
const char* tcp::Server::addressIP() const {
    auto* impl = static_cast<ServerImpl*>(_p);
    return impl ? impl->ip : nullptr;
}
int tcp::Server::addressPort() const {
    auto* impl = static_cast<ServerImpl*>(_p);
    return impl ? impl->port : 0;
}

// ---- tcp::Client ----

tcp::Client::Client(const char* ip, int port, bool use_ssl)
    : _use_ssl(use_ssl), _ip(ip ? ip : ""), _port(port) {}

tcp::Client::~Client() {
    close();
}

bool tcp::Client::connect(int ms) {
    if (_connected) return true;
    _fd = static_cast<int>(::socket(AF_INET, SOCK_STREAM, 0));
    if (_fd < 0) return false;

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(_port));
    ::inet_pton(AF_INET, _ip.c_str(), &addr.sin_addr);

    if (ms > 0) {
#if !defined(_WIN32)
        int flags = fcntl(_fd, F_GETFL, 0);
        fcntl(_fd, F_SETFL, flags | O_NONBLOCK);
        int ret = ::connect(_fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
        if (ret < 0 && CO_ERRNO != EINPROGRESS) {
            close();
            return false;
        }
        struct pollfd pfd;
        pfd.fd = _fd;
        pfd.events = POLLOUT;
        ret = ::poll(&pfd, 1, ms);
        if (ret <= 0) {
            close();
            return false;
        }
        int err = 0;
        socklen_t errlen = sizeof(err);
        if (::getsockopt(_fd, SOL_SOCKET, SO_ERROR, &err, &errlen) != 0 || err != 0) {
            close();
            return false;
        }
        fcntl(_fd, F_SETFL, flags);
#else
        int ret = ::connect(_fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
        if (ret < 0) {
            close();
            return false;
        }
#endif
    } else {
        int ret = ::connect(_fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
        if (ret < 0) {
            close();
            return false;
        }
    }
    _connected = true;
    return true;
}

int64 tcp::Client::recv(void* buf, int n, int ms) {
    if (!_connected || _fd < 0) return -1;
    if (ms > 0) {
#if !defined(_WIN32)
        struct pollfd pfd;
        pfd.fd = _fd;
        pfd.events = POLLIN;
        int ret = ::poll(&pfd, 1, ms);
        if (ret <= 0) return ret;
#else
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(_fd, &rfds);
        struct timeval tv;
        tv.tv_sec = ms / 1000;
        tv.tv_usec = (ms % 1000) * 1000;
        int ret = ::select(0, &rfds, nullptr, nullptr, &tv);
        if (ret <= 0) return ret;
#endif
    }
    return static_cast<int64>(::recv(_fd, static_cast<char*>(buf), n, 0));
}

int64 tcp::Client::send(const void* buf, int n, int ms) {
    if (!_connected || _fd < 0) return -1;
    if (ms > 0) {
#if !defined(_WIN32)
        struct pollfd pfd;
        pfd.fd = _fd;
        pfd.events = POLLOUT;
        int ret = ::poll(&pfd, 1, ms);
        if (ret <= 0) return ret;
#endif
    }
    return static_cast<int64>(::send(_fd, static_cast<const char*>(buf), n, MSG_NOSIGNAL));
}

void tcp::Client::disconnect() {
    close();
}

void tcp::Client::close() {
    if (_fd >= 0) {
        CO_CLOSE_SOCKET(_fd);
        _fd = -1;
    }
    _connected = false;
}

fastring tcp::Client::strerror() {
    return fastring(::strerror(CO_ERRNO));
}

void tcp::Client::bind(const char* ip, int port) {
    if (_fd < 0) return;
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (ip && ip[0]) {
        ::inet_pton(AF_INET, ip, &addr.sin_addr);
    } else {
        addr.sin_addr.s_addr = INADDR_ANY;
    }
    ::bind(_fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
}

// ---- co::sock helpers ----

sock_t co::udp_socket() {
    return static_cast<sock_t>(::socket(AF_INET, SOCK_DGRAM, 0));
}

sock_t co::socket(int domain, int type, int protocol) {
    return static_cast<sock_t>(::socket(domain, type, protocol));
}

int co::bind(sock_t fd, const void* addr, int addrlen) {
    return ::bind(static_cast<socket_t>(fd), static_cast<const struct sockaddr*>(addr),
                  static_cast<socklen_t>(addrlen));
}

int co::close(sock_t fd) {
    return CO_CLOSE_SOCKET(static_cast<socket_t>(fd));
}

int co::sendto(sock_t fd, const void* buf, int n, const void* dst_addr, int addrlen) {
    return static_cast<int>(::sendto(static_cast<socket_t>(fd),
        static_cast<const char*>(buf), n, 0,
        static_cast<const struct sockaddr*>(dst_addr),
        static_cast<socklen_t>(addrlen)));
}

int co::recvfrom(sock_t fd, void* buf, int n, void* src_addr, int* addrlen) {
    socklen_t len = addrlen ? static_cast<socklen_t>(*addrlen) : 0;
    int ret = static_cast<int>(::recvfrom(static_cast<socket_t>(fd),
        static_cast<char*>(buf), n, 0,
        src_addr ? static_cast<struct sockaddr*>(src_addr) : nullptr,
        addrlen ? &len : nullptr));
    if (addrlen) *addrlen = static_cast<int>(len);
    return ret;
}

int co::setsockopt(sock_t fd, int level, int optname, const void* optval, int optlen) {
    return ::setsockopt(static_cast<socket_t>(fd), level, optname,
        static_cast<const char*>(optval), static_cast<socklen_t>(optlen));
}

void co::set_reuseaddr(sock_t fd) {
    int opt = 1;
    co::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
}

bool co::init_addr(struct sockaddr_in* addr, const char* ip, int port) {
    if (!addr) return false;
    std::memset(addr, 0, sizeof(*addr));
    addr->sin_family = AF_INET;
    addr->sin_port = htons(static_cast<uint16_t>(port));
    if (ip && ip[0]) {
        if (::inet_pton(AF_INET, ip, &addr->sin_addr) <= 0) return false;
    } else {
        addr->sin_addr.s_addr = INADDR_ANY;
    }
    return true;
}

fastring co::addr2str(const struct sockaddr_in* addr) {
    if (!addr) return fastring();
    char buf[INET_ADDRSTRLEN] = {};
    ::inet_ntop(AF_INET, &addr->sin_addr, buf, sizeof(buf));
    fastring r(buf);
    r << ':' << static_cast<int>(ntohs(addr->sin_port));
    return r;
}

fastring co::addr2str(const struct sockaddr_in6* addr) {
    if (!addr) return fastring();
    char buf[INET6_ADDRSTRLEN] = {};
    ::inet_ntop(AF_INET6, &addr->sin6_addr, buf, sizeof(buf));
    fastring r(buf);
    r << ':' << static_cast<int>(ntohs(addr->sin6_port));
    return r;
}

fastring co::addr2str(const void* addr, int len) {
    if (!addr) return fastring();
    if (len == static_cast<int>(sizeof(struct sockaddr_in)))
        return addr2str(static_cast<const struct sockaddr_in*>(addr));
    if (len == static_cast<int>(sizeof(struct sockaddr_in6)))
        return addr2str(static_cast<const struct sockaddr_in6*>(addr));
    return fastring();
}

fastring co::strerror() {
    return fastring(::strerror(CO_ERRNO));
}
