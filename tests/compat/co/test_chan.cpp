// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include "co/chan.h"

#include <thread>
#include <chrono>

TEST(ChanTest, WriteRead) {
    co::chan<int> ch(2);
    ch << 10;
    ch << 20;

    int v = 0;
    ch >> v;
    EXPECT_EQ(10, v);
    ch >> v;
    EXPECT_EQ(20, v);
}

TEST(ChanTest, Close) {
    co::chan<int> ch(1);
    ch << 1;
    ch.close();

    int v = 0;
    ch >> v;
    EXPECT_EQ(1, v);

    // After draining a closed channel, done() should be true.
    EXPECT_TRUE(ch.done());
}

TEST(ChanTest, DoneOnEmpty) {
    co::chan<int> ch(1);
    EXPECT_FALSE(ch.done());
    ch.close();

    // A read from a closed and empty channel fails, so done() is false.
    int v = -1;
    ch >> v;
    EXPECT_EQ(-1, v);
    EXPECT_FALSE(ch.done());
}

TEST(ChanTest, SizeAndEmpty) {
    co::chan<int> ch(4);
    EXPECT_TRUE(ch.empty());
    EXPECT_EQ(0u, ch.size());

    ch << 42;
    EXPECT_FALSE(ch.empty());
    EXPECT_EQ(1u, ch.size());
}

TEST(ChanTest, ProducerConsumer) {
    co::chan<int> ch(4);
    const int N = 100;

    std::thread producer([&]() {
        for (int i = 0; i < N; ++i) {
            ch << i;
        }
        ch.close();
    });

    int sum = 0;
    std::thread consumer([&]() {
        int v;
        while (true) {
            ch >> v;
            if (!ch.done()) break; // read failed: channel closed and drained
            sum += v;
        }
    });

    producer.join();
    consumer.join();
    EXPECT_EQ(N * (N - 1) / 2, sum);
}

TEST(ChanTest, TimeoutWrite) {
    // capacity 1, timeout 50 ms
    co::chan<int> ch(1, 50);
    ch << 1;
    // Buffer is full; a second write within timeout should silently drop.
    ch << 2;
    // The first item should still be there.
    int v = 0;
    ch >> v;
    EXPECT_EQ(1, v);
}

TEST(ChanTest, TimeoutRead) {
    co::chan<int> ch(1, 50);
    int v = -1;
    // Nothing to read; timeout should leave v unchanged.
    ch >> v;
    EXPECT_EQ(-1, v);
}
