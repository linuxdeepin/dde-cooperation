// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef UASIO_PLATFORM_SOCKET_H
#define UASIO_PLATFORM_SOCKET_H

// Winsock 与 POSIX socket API 的差异集中在这里。凡是直接使用原生 socket 的地方
// （socket.cpp / socket_service.cpp / resolver.cpp / ip/*.cpp）都包含本头文件，
// 避免每个文件各写一遍 #ifdef _WIN32。

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "error.h"

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
    #define NOMINMAX
    #endif
    #include <winsock2.h>
    #include <ws2tcpip.h>
    // 部分 Windows SDK 没有 socklen_t；对同一类型的重复 typedef 是合法的。
    typedef int socklen_t;
#else
    #include <sys/types.h>
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #include <netdb.h>
    #include <unistd.h>
    #include <fcntl.h>
    #include <poll.h>
    #include <errno.h>
#endif

namespace uasio {
namespace detail {

// Winsock 的 send()/recv() 收发长度是 int，POSIX 是 size_t
#ifdef _WIN32
using socket_buffer_size = int;
using socket_io_result = int;
#else
using socket_buffer_size = std::size_t;
using socket_io_result = ssize_t;
#endif

// Winsock 必须在任何 socket 调用之前初始化一次。socket 和 acceptor 是两条
// 独立的创建路径，任意一个都可能先出现，所以把生命周期放在函数内静态对象里，
// 而不是每个 service 各自 WSAStartup/WSACleanup。
inline void ensure_winsock()
{
#ifdef _WIN32
    struct winsock_init {
        winsock_init()
        {
            WSADATA data;
            WSAStartup(MAKEWORD(2, 2), &data);
        }
        ~winsock_init()
        {
            WSACleanup();
        }
    };
    static winsock_init init;
#endif
}

// 关闭原生描述符：Winsock 必须用 closesocket()，POSIX 用 close()
inline int raw_close_socket(int fd)
{
#ifdef _WIN32
    return ::closesocket(static_cast<SOCKET>(fd));
#else
    return ::close(fd);
#endif
}

// 最近一次原生 socket 调用的错误号
inline int last_socket_error()
{
#ifdef _WIN32
    return ::WSAGetLastError();
#else
    return errno;
#endif
}

// 非阻塞 socket 的“暂时不可用，稍后重试”。EINTR 也算在内：调用方统一走
// 重试路径，与迁移前的行为一致。
inline bool socket_would_block(int err)
{
#ifdef _WIN32
    return err == WSAEWOULDBLOCK || err == WSAEINTR;
#else
    return err == EAGAIN || err == EWOULDBLOCK || err == EINTR;
#endif
}

inline bool socket_would_block()
{
    return socket_would_block(last_socket_error());
}

// 非阻塞 connect 仍在进行中
inline bool socket_connection_in_progress(int err)
{
#ifdef _WIN32
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS || err == WSAEALREADY;
#else
    return err == EINPROGRESS || err == EALREADY;
#endif
}

inline bool socket_connection_in_progress()
{
    return socket_connection_in_progress(last_socket_error());
}

// 等待被信号打断
inline bool socket_interrupted(int err)
{
#ifdef _WIN32
    return err == WSAEINTR;
#else
    return err == EINTR;
#endif
}

inline bool socket_interrupted()
{
    return socket_interrupted(last_socket_error());
}

// 把原生的 errno / Winsock 错误号映射到 uasio 的错误枚举。上层（SSL 会话、
// ProtoServer/ProtoClient）是按 asio::error::connection_reset 之类的枚举值做
// 比较的，如果直接把 10054/104 原样放进 error_code，这些比较全部失效，正常的
// 对端断开会走到错误回调，最终在日志里变成“未知错误”。
inline int map_native_socket_error(int e)
{
#ifdef _WIN32
    if (e == WSAEINTR) return uasio::error::operation_aborted.value();
    if (e == WSAECONNABORTED) return uasio::error::connection_aborted.value();
    if (e == WSAECONNRESET || e == WSAENETRESET) return uasio::error::connection_reset.value();
    if (e == WSAECONNREFUSED) return uasio::error::connection_refused.value();
    if (e == WSAENETUNREACH) return uasio::error::network_unreachable.value();
    if (e == WSAEHOSTUNREACH || e == WSAHOST_NOT_FOUND || e == WSANO_DATA)
        return uasio::error::host_unreachable.value();
    if (e == WSATRY_AGAIN) return uasio::error::try_again.value();
    if (e == WSAETIMEDOUT) return uasio::error::timed_out.value();
    if (e == WSAENOTCONN || e == WSAESHUTDOWN) return uasio::error::not_connected.value();
    if (e == WSAEISCONN) return uasio::error::already_connected.value();
    if (e == WSAEADDRINUSE) return uasio::error::address_in_use.value();
    if (e == WSAEWOULDBLOCK) return uasio::error::would_block.value();
    if (e == WSAEINPROGRESS || e == WSAEALREADY) return uasio::error::operation_in_progress.value();
    if (e == WSAENOTSOCK) return uasio::error::bad_file_descriptor.value();
    if (e == WSAEACCES) return uasio::error::access_denied.value();
    if (e == WSAENOBUFS) return uasio::error::no_buffer_space.value();
    if (e == WSAEINVAL) return uasio::error::invalid_argument.value();
    if (e == WSANOTINITIALISED || e == WSAVERNOTSUPPORTED || e == WSASYSNOTREADY)
        return uasio::error::internal_error.value();
    return e;
#else
    if (e == EINTR) return uasio::error::operation_aborted.value();
    if (e == ECONNABORTED) return uasio::error::connection_aborted.value();
    if (e == ECONNRESET || e == ENETRESET) return uasio::error::connection_reset.value();
    if (e == ECONNREFUSED) return uasio::error::connection_refused.value();
    if (e == ENETUNREACH) return uasio::error::network_unreachable.value();
    if (e == EHOSTUNREACH) return uasio::error::host_unreachable.value();
    if (e == ETIMEDOUT) return uasio::error::timed_out.value();
    if (e == ENOTCONN || e == ESHUTDOWN) return uasio::error::not_connected.value();
    if (e == EISCONN) return uasio::error::already_connected.value();
    if (e == EADDRINUSE) return uasio::error::address_in_use.value();
    if (e == EAGAIN || e == EWOULDBLOCK) return uasio::error::would_block.value();
    if (e == EINPROGRESS || e == EALREADY) return uasio::error::operation_in_progress.value();
    if (e == EBADF) return uasio::error::bad_file_descriptor.value();
    if (e == EACCES) return uasio::error::access_denied.value();
    if (e == ENOBUFS) return uasio::error::no_buffer_space.value();
    if (e == EINVAL) return uasio::error::invalid_argument.value();
    if (e == EPIPE) return uasio::error::broken_pipe.value();
    return e;
#endif
}

inline error_code make_socket_error_code(int e)
{
    return uasio::make_error_code(map_native_socket_error(e));
}

// 切换为非阻塞模式
inline bool set_socket_non_blocking(int fd)
{
#ifdef _WIN32
    u_long mode = 1;
    return ::ioctlsocket(static_cast<SOCKET>(fd), FIONBIO, &mode) == 0;
#else
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags == -1)
        return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1;
#endif
}

} // namespace detail
} // namespace uasio

#endif // UASIO_PLATFORM_SOCKET_H
