// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include "co/tcp.h"

#include <thread>
#include <chrono>
#include <cstring>
#include <atomic>

TEST(TcpTest, EchoServerClient) {
    const char* ip = "127.0.0.1";
    const int port = 18923;
    std::atomic<bool> server_ready(false);
    std::atomic<bool> got_data(false);

    tcp::Server server;
    server.on_connection([&](tcp::Connection conn) {
        char buf[128] = {0};
        int64 n = conn.recv(buf, sizeof(buf) - 1, 3000);
        if (n > 0) {
            got_data = true;
            conn.send(buf, static_cast<int>(n), 3000);
        }
    });
    server.start(ip, port);

    // Give the server a brief moment to start listening.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    server_ready = true;

    tcp::Client client(ip, port);
    ASSERT_TRUE(client.connect(3000));

    const char* msg = "hello tcp";
    int64 sent = client.send(msg, static_cast<int>(std::strlen(msg)), 3000);
    EXPECT_EQ(static_cast<int64>(std::strlen(msg)), sent);

    char buf[128] = {0};
    int64 received = client.recv(buf, sizeof(buf) - 1, 3000);
    EXPECT_GT(received, 0);
    EXPECT_STREQ(msg, buf);

    client.disconnect();
    server.exit();
    EXPECT_TRUE(got_data);
}

TEST(TcpTest, ClientConnectFail) {
    // Port 1 is privileged and almost certainly not listening.
    tcp::Client client("127.0.0.1", 1);
    EXPECT_FALSE(client.connect(500));
    EXPECT_FALSE(client.connected());
}
