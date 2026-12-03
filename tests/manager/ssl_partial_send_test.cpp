// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// Regression test for the async TLS write path used by every cooperation
// session: a short ::send() must not make the SSL layer lose the rest of the
// encrypted record. Before the fix the peer decrypted only a few 4KB records
// and then failed with "bad record mac"/"decryption failed", which showed up
// as a file transfer aborting after ~80-200KB.

#include <gtest/gtest.h>

#include "asio/asio.h"
#include "manager/secureconfig.h"
#include "sslcertconf.h"

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

#include <QStandardPaths>

namespace {

constexpr size_t kTotal = 512 * 1024;
constexpr size_t kChunk = 4096;

void fillPattern(std::vector<char> &data)
{
    for (size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<char>((i * 131 + 7) & 0xff);
}

std::string ensureCertificate()
{
    const std::string profile =
            QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation).toStdString();
    if (!SslCertConf::ins()->generateCertificate(profile))
        return {};
    return SslCertConf::ins()->getCertificatePath();
}

// A plain OpenSSL peer that deliberately stops reading after the handshake.
// This fills the client's send buffer so its non-blocking ::send() completes
// partially, which is the condition the uasio SSL flush must handle.
int runStallingServer(int listenFd, const std::string &certFile,
                      std::atomic<int> *result)
{
    int fd = ::accept(listenFd, nullptr, nullptr);
    if (fd < 0) {
        *result = -1;
        return -1;
    }

    // Do not let a broken client keep the test running forever.
    timeval tv {};
    tv.tv_sec = 15;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx) {
        *result = -1;
        ::close(fd);
        return -1;
    }
    SSL_CTX_use_certificate_chain_file(ctx, certFile.c_str());
    SSL_CTX_use_PrivateKey_file(ctx, certFile.c_str(), SSL_FILETYPE_PEM);

    SSL *ssl = SSL_new(ctx);
    SSL_set_fd(ssl, fd);

    if (SSL_accept(ssl) <= 0) {
        *result = -2;
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        ::close(fd);
        return -2;
    }

    // Keep the client's read side busy with small records while it writes.
    // SSL_read can complete during an active write flush; the client must not
    // start a second flush of the same write BIO, or the TLS records are
    // interleaved on the wire.
    std::vector<char> keepalive(256, 'k');
    for (int i = 0; i < 60; ++i) {
        if (SSL_write(ssl, keepalive.data(), static_cast<int>(keepalive.size())) <= 0)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    // Give the writer enough time to fill both the socket send buffer and the
    // receiver window.
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    std::vector<char> expected(kTotal);
    fillPattern(expected);

    size_t total = 0;
    std::vector<char> buffer(64 * 1024);
    while (total < kTotal) {
        const int n = SSL_read(ssl, buffer.data(), static_cast<int>(buffer.size()));
        if (n <= 0)
            break;
        const size_t take = std::min<size_t>(static_cast<size_t>(n), kTotal - total);
        if (std::memcmp(buffer.data(), expected.data() + total, take) != 0)
            break;
        total += take;
    }

    *result = total == kTotal ? 1 : 0;

    SSL_shutdown(ssl);
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ::close(fd);
    return *result;
}

}   // namespace

TEST(SslAsyncWriteTest, PartialSendKeepsTlsStreamIntact)
{
    const std::string certFile = ensureCertificate();
    ASSERT_FALSE(certFile.empty());

    const int listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(listenFd, 0);
    int one = 1;
    ::setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    ASSERT_EQ(::bind(listenFd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)), 0);
    socklen_t addrLen = sizeof(addr);
    ASSERT_EQ(::getsockname(listenFd, reinterpret_cast<sockaddr *>(&addr), &addrLen), 0);
    ASSERT_EQ(::listen(listenFd, 1), 0);

    std::atomic<int> serverResult {-1};
    std::thread serverThread(runStallingServer, listenFd, certFile, &serverResult);

    asio::io_context io;
    asio::ssl::context sslContext(asio::ssl::method::tls_client);
    asio::error_code ec;
    sslContext.set_verify_mode(asio::ssl::verify_mode::none, ec);

    asio::ssl::stream<asio::socket> stream(io, sslContext);
    stream.next_layer().open(asio::address_family::ipv4, asio::socket_type::stream, ec);
    ASSERT_FALSE(ec) << ec.message();

    // A small send buffer makes the short-write path deterministic.
    int sendBuffer = 4096;
    stream.next_layer().setsockopt(SOL_SOCKET, SO_SNDBUF, &sendBuffer, sizeof(sendBuffer), ec);

    const asio::endpoint endpoint(
            asio::ip_address::from_string("127.0.0.1", ec), ntohs(addr.sin_port));
    stream.next_layer().connect(endpoint, ec);
    ASSERT_FALSE(ec) << ec.message();

    stream.handshake(asio::ssl::stream_base::client, ec);
    ASSERT_FALSE(ec) << ec.message();

    std::vector<char> payload(kChunk);
    fillPattern(payload);

    std::thread ioThread([&io] { io.run(); });

    // Mirror the real session: a read operation stays in flight the whole
    // time, so read completions interleave with the write flush.
    auto readBuffer = std::make_shared<std::array<char, 4096>>();
    std::atomic<size_t> received {0};
    std::function<void()> readStep;
    readStep = [&]() {
        stream.async_read_some(readBuffer->data(), readBuffer->size(),
            [&](const asio::error_code &readEc, size_t n) {
                if (readEc)
                    return;
                received += n;
                readStep();
            });
    };
    readStep();

    std::atomic<bool> done {false};
    std::atomic<bool> failed {false};
    size_t sent = 0;

    std::function<void()> step;
    step = [&]() {
        if (sent >= kTotal) {
            done = true;
            return;
        }
        stream.async_write_some(payload.data(), payload.size(),
            [&](const asio::error_code &writeEc, size_t written) {
                if (writeEc) {
                    failed = true;
                    done = true;
                    return;
                }
                sent += written;
                step();
            });
    };
    step();

    // 20s upper bound: the server only stalls for about one second, everything
    // else is local loopback traffic.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!done && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));

    io.stop();
    ioThread.join();
    serverThread.join();
    ::close(listenFd);

    EXPECT_TRUE(done) << "client write did not finish in time";
    EXPECT_FALSE(failed) << "TLS write failed: " << (sent < kTotal ? "truncated" : "error");
    EXPECT_EQ(sent, kTotal);
    EXPECT_GT(received.load(), 0u) << "read side never became active";
    EXPECT_EQ(serverResult.load(), 1) << "peer saw a corrupted TLS stream";
}
