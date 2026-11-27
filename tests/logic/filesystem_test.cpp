// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "common/filesystem.h"

#include <cstdio>
#include <fstream>
#include <string>

namespace fs = deepin_cross::fs;

// ---------------------------------------------------------------------------
// open_utf8_path with ifstream (read)
// ---------------------------------------------------------------------------

TEST(FilesystemTest, IfstreamRead)
{
    std::string path = "filesystem_test_ifstream.txt";
    {
        std::ofstream out(path);
        out << "hello fs";
    }

    std::ifstream in;
    deepin_cross::open_utf8_path(in, fs::path(path));
    ASSERT_TRUE(in.is_open());
    std::string content((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
    EXPECT_EQ(content, "hello fs");
    in.close();
    std::remove(path.c_str());
}

// ---------------------------------------------------------------------------
// open_utf8_path with ofstream (write)
// ---------------------------------------------------------------------------

TEST(FilesystemTest, OfstreamWrite)
{
    std::string path = "filesystem_test_ofstream.txt";

    std::ofstream out;
    deepin_cross::open_utf8_path(out, fs::path(path));
    ASSERT_TRUE(out.is_open());
    out << "write test";
    out.close();

    std::ifstream in;
    deepin_cross::open_utf8_path(in, fs::path(path));
    std::string content((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
    EXPECT_EQ(content, "write test");
    in.close();
    std::remove(path.c_str());
}

// ---------------------------------------------------------------------------
// open_utf8_path with fstream (read+write)
// ---------------------------------------------------------------------------

TEST(FilesystemTest, FstreamReadWrite)
{
    std::string path = "filesystem_test_fstream.txt";

    // Write initial content.
    {
        std::ofstream out;
        deepin_cross::open_utf8_path(out, fs::path(path));
        out << "initial";
        out.close();
    }

    // Open with fstream for read+write.
    std::fstream fs_io;
    deepin_cross::open_utf8_path(fs_io, fs::path(path),
                                 std::ios_base::in | std::ios_base::out);
    ASSERT_TRUE(fs_io.is_open());
    std::string content((std::istreambuf_iterator<char>(fs_io)),
                        std::istreambuf_iterator<char>());
    EXPECT_EQ(content, "initial");
    fs_io.close();
    std::remove(path.c_str());
}

// ---------------------------------------------------------------------------
// std::filesystem path operations via deepin_cross::fs alias
// ---------------------------------------------------------------------------

TEST(FilesystemTest, PathOperations)
{
    fs::path p = fs::path("/tmp") / "test_file" ;
    EXPECT_FALSE(p.empty());
    EXPECT_EQ(p.filename(), "test_file");
    EXPECT_EQ(p.parent_path(), "/tmp");
}

TEST(FilesystemTest, PathConcat)
{
    fs::path base = "/home/user";
    fs::path full = base / "docs" / "file.txt";
    EXPECT_EQ(full.string(), "/home/user/docs/file.txt");
    EXPECT_EQ(full.extension(), ".txt");
    EXPECT_EQ(full.stem(), "file");
}

// ---------------------------------------------------------------------------
// Directory iteration
// ---------------------------------------------------------------------------

TEST(FilesystemTest, DirectoryIteration)
{
    std::string dirPath = "filesystem_test_dir";
    fs::create_directory(fs::path(dirPath));

    // Create a couple of files.
    for (const char *name : {"a.txt", "b.txt"}) {
        std::ofstream out;
        deepin_cross::open_utf8_path(out, fs::path(dirPath) / name);
        out << "x";
        out.close();
    }

    int count = 0;
    for (auto &entry : fs::directory_iterator(fs::path(dirPath))) {
        (void)entry;
        ++count;
    }
    EXPECT_EQ(count, 2);

    fs::remove_all(fs::path(dirPath));
}

// ---------------------------------------------------------------------------
// Non-existent file open fails
// ---------------------------------------------------------------------------

TEST(FilesystemTest, OpenNonExistentFails)
{
    std::ifstream in;
    deepin_cross::open_utf8_path(in, fs::path("nonexistent_file_xyz_123.txt"));
    EXPECT_FALSE(in.is_open());
}
