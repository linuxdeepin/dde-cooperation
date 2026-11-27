// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_SOCK_H
#define CO_SOCK_H

#include "co/def.h"
#include "co/fastring.h"

#if defined(_WIN32) || defined(__WIN32__) || defined(WIN32)
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  pragma comment(lib, "ws2_32.lib")
   typedef SOCKET sock_t;
#  define CO_INVALID_SOCKET (INVALID_SOCKET)
#else
#  include <sys/socket.h>
#  include <netinet/in.h>
#  include <arpa/inet.h>
#  include <unistd.h>
#  include <errno.h>
#  include <string.h>
   typedef int sock_t;
#  define CO_INVALID_SOCKET (-1)
#endif

namespace co {

sock_t udp_socket();
sock_t socket(int domain, int type, int protocol);
int bind(sock_t fd, const void* addr, int addrlen);
int close(sock_t fd);
int sendto(sock_t fd, const void* buf, int n, const void* dst_addr, int addrlen);
int recvfrom(sock_t fd, void* buf, int n, void* src_addr, int* addrlen);
int setsockopt(sock_t fd, int level, int optname, const void* optval,
               int optlen);
void set_reuseaddr(sock_t fd);
bool init_addr(struct sockaddr_in* addr, const char* ip, int port);
fastring addr2str(const struct sockaddr_in* addr);
fastring addr2str(const struct sockaddr_in6* addr);
fastring addr2str(const void* addr, int len);
fastring strerror();

} // namespace co

#endif // CO_SOCK_H
