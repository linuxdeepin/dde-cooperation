// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_TCP_H
#define CO_TCP_H

#include "def.h"
#include "fastring.h"

#include <functional>

namespace tcp {

class Connection {
  public:
    Connection() : _fd(-1) {}
    explicit Connection(int fd) : _fd(fd) {}
    Connection(Connection&& o) noexcept : _fd(o._fd) { o._fd = -1; }
    Connection& operator=(Connection&& o) noexcept {
        if (this != &o) {
            close();
            _fd = o._fd;
            o._fd = -1;
        }
        return *this;
    }
    ~Connection() { close(); }

    DISALLOW_COPY_AND_ASSIGN(Connection);

    int64 recv(void* buf, int n, int ms);
    int64 send(const void* buf, int n, int ms);
    void close(int ms = -1);
    void reset(int ms = -1);
    int socket() const { return _fd; }
    fastring strerror();

  private:
    int _fd;
};

class Server {
  public:
    Server() : _p(nullptr) {}
    ~Server();

    DISALLOW_COPY_AND_ASSIGN(Server);

    typedef std::function<void(Connection)> ConnectionCallback;
    typedef std::function<void()> ExitCallback;

    void on_connection(ConnectionCallback cb);
    template <typename T>
    void on_connection(void (T::*f)(Connection), T* o) {
        on_connection(std::bind(f, o, std::placeholders::_1));
    }
    void on_exit(ExitCallback cb);
    void start(const char* ip, int port, const char* key = nullptr,
               const char* ca = nullptr);
    void exit();

    int conn_num() const;
    const char* addressIP() const;
    int addressPort() const;

    void* _p;
};

class Client {
  public:
    Client(const char* ip, int port, bool use_ssl = false);
    Client(const Client&) = default;
    Client& operator=(const Client&) = default;
    ~Client();

    bool connect(int ms = -1);
    bool connected() const { return _connected; }
    int64 recv(void* buf, int n, int ms = -1);
    int64 send(const void* buf, int n, int ms = -1);
    void disconnect();
    void close();
    fastring strerror();
    int socket() const { return _fd; }
    void bind(const char* ip, int port);

  private:
    int _fd{-1};
    bool _connected{false};
    bool _use_ssl{false};
    std::string _ip;
    int _port{0};
};

} // namespace tcp

#endif // CO_TCP_H
