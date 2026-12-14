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

// 关闭原生描述符：Winsock 必须用 closesocket()，POSIX 用 close()
inline int raw_close_socket(int fd)
{
#ifdef _WIN32
    return ::closesocket(static_cast<SOCKET>(fd));
#else
    return ::close(fd);
#endif
}

// 非阻塞 socket 的“暂时不可用，稍后重试”。EINTR 也算在内：调用方统一走
// 重试路径，与迁移前的行为一致。
inline bool socket_would_block()
{
#ifdef _WIN32
    const int err = ::WSAGetLastError();
    return err == WSAEWOULDBLOCK || err == WSAEINTR;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

// 非阻塞 connect 仍在进行中
inline bool socket_connection_in_progress()
{
#ifdef _WIN32
    const int err = ::WSAGetLastError();
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS || err == WSAEALREADY;
#else
    return errno == EINPROGRESS || errno == EALREADY;
#endif
}

// 等待被信号打断
inline bool socket_interrupted()
{
#ifdef _WIN32
    return ::WSAGetLastError() == WSAEINTR;
#else
    return errno == EINTR;
#endif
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
