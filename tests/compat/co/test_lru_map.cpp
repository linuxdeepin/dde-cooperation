// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include "co/lru_map.h"

TEST(LruMapTest, InsertAndFind) {
    co::lru_map<int, std::string> m(4);
    m.insert(1, "one");
    m.insert(2, "two");
    m.insert(3, "three");

    auto it = m.find(2);
    ASSERT_NE(m.end(), it);
    EXPECT_EQ("two", it->second);

    it = m.find(99);
    EXPECT_EQ(m.end(), it);
}

TEST(LruMapTest, FindMovesToFront) {
    co::lru_map<int, int> m(4);
    m.insert(1, 10);
    m.insert(2, 20);
    m.insert(3, 30);

    // Access key 1 — it should move to front.
    m.find(1);

    auto it = m.begin();
    EXPECT_EQ(1, it->first);
    EXPECT_EQ(10, it->second);
}

TEST(LruMapTest, CapacityEviction) {
    co::lru_map<int, int> m(2);
    m.insert(1, 10);
    m.insert(2, 20);
    m.insert(3, 30); // evicts LRU (key 1)

    EXPECT_EQ(m.end(), m.find(1));
    ASSERT_NE(m.end(), m.find(2));
    ASSERT_NE(m.end(), m.find(3));
    EXPECT_EQ(2u, m.size());
}

TEST(LruMapTest, EraseByKey) {
    co::lru_map<int, int> m(4);
    m.insert(1, 10);
    m.insert(2, 20);

    m.erase(1);
    EXPECT_EQ(m.end(), m.find(1));
    EXPECT_EQ(1u, m.size());
}

TEST(LruMapTest, EraseByIterator) {
    co::lru_map<int, int> m(4);
    m.insert(1, 10);
    m.insert(2, 20);

    auto it = m.find(2);
    ASSERT_NE(m.end(), it);
    m.erase(it);

    EXPECT_EQ(m.end(), m.find(2));
    EXPECT_EQ(1u, m.size());
}

TEST(LruMapTest, Clear) {
    co::lru_map<int, int> m(4);
    m.insert(1, 10);
    m.insert(2, 20);

    m.clear();
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(0u, m.size());
}

TEST(LruMapTest, UpdateExistingKey) {
    co::lru_map<int, std::string> m(4);
    m.insert(1, "old");
    m.insert(1, "new");

    ASSERT_NE(m.end(), m.find(1));
    EXPECT_EQ("new", m.find(1)->second);
    EXPECT_EQ(1u, m.size());
}
