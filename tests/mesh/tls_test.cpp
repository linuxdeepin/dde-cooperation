// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "lib/cooperation/core/share/mesh/secure_stream.h"
#include "lib/cooperation/core/share/mesh/session.h"
#include "fingerprintdatabase.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

using namespace coop::share::mesh;
namespace fs = std::filesystem;

namespace {

class TempProfile {
public:
    TempProfile()
    {
        const char *home = std::getenv("HOME");
        const fs::path base = home ? fs::path(home) / "tmp" / "dde-cooperation"
                                   : fs::temp_directory_path();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        static unsigned counter = 0;
        path_ = base / ("barrier-tls-" + std::to_string(stamp) + "-" + std::to_string(counter++));
        std::error_code ec;
        fs::create_directories(path_, ec);
    }

    ~TempProfile()
    {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }

    const fs::path &path() const { return path_; }

private:
    fs::path path_;
};

void trustFingerprint(const fs::path &databasePath, const std::string &dbLine)
{
    sslconf::FingerprintDatabase database;
    database.add_trusted(sslconf::FingerprintDatabase::parse_db_line(dbLine));
    std::error_code ec;
    fs::create_directories(databasePath.parent_path(), ec);
    database.write(databasePath);
}

uint16_t startAcceptor(asio::ip::tcp::acceptor &acceptor, asio::io_context &io,
                       std::string *error)
{
    asio::error_code ec;
    if (!acceptor.open(asio::ip::tcp::v4(), ec)) {
        *error = ec.message();
        return 0;
    }
    if (!acceptor.bind(asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0), ec)) {
        *error = ec.message();
        return 0;
    }
    if (!acceptor.listen(1, ec)) {
        *error = ec.message();
        return 0;
    }
    const uint16_t port = acceptor.local_endpoint(ec).port();
    if (ec) {
        *error = ec.message();
        return 0;
    }
    (void)io;
    return port;
}

} // namespace

TEST(TlsPolicyTest, RejectsPlaintext)
{
    std::string error;
    EXPECT_FALSE(requireEncryption(false, &error));
    EXPECT_NE(error.find("TLS is required"), std::string::npos);
    EXPECT_TRUE(requireEncryption(true, &error));
    EXPECT_TRUE(error.empty());
}

TEST(TlsProfileTest, GeneratesCertificateAndResolvesPaths)
{
    TempProfile dir;
    TlsProfile profile;
    std::string error;
    ASSERT_TRUE(prepareTlsProfile(dir.path().string(), profile, &error)) << error;

    EXPECT_TRUE(fs::exists(profile.certificate));
    EXPECT_EQ(profile.certificate.filename(), "Barrier.pem");
    EXPECT_EQ(profile.trustedServers.filename(), "TrustedServers.txt");
    EXPECT_EQ(profile.trustedClients.filename(), "TrustedClients.txt");
    EXPECT_EQ(profile.localFingerprint.rfind("v2:sha256:", 0), 0u);
}

TEST(TlsContextTest, RejectsMissingCertificate)
{
    TlsProfile profile;
    profile.certificate = "/nonexistent/Barrier.pem";
    std::string error;
    EXPECT_FALSE(createTlsContext(true, profile, &error));
    EXPECT_FALSE(error.empty());
}

TEST(TlsHandshakeTest, VerifiesTrustedFingerprintsAndTransfersData)
{
    TempProfile serverDir;
    TempProfile clientDir;

    TlsProfile serverProfile;
    TlsProfile clientProfile;
    std::string error;
    ASSERT_TRUE(prepareTlsProfile(serverDir.path().string(), serverProfile, &error)) << error;
    ASSERT_TRUE(prepareTlsProfile(clientDir.path().string(), clientProfile, &error)) << error;

    trustFingerprint(serverProfile.trustedClients, clientProfile.localFingerprint);
    trustFingerprint(clientProfile.trustedServers, serverProfile.localFingerprint);
    // A non-empty but wrong database for the mismatch assertion below.
    trustFingerprint(clientProfile.trustedClients, clientProfile.localFingerprint);

    asio::io_context io;
    asio::ip::tcp::acceptor acceptor(io);
    std::string acceptorError;
    const uint16_t port = startAcceptor(acceptor, io, &acceptorError);
    ASSERT_NE(port, 0) << acceptorError;

    bool serverVerified = false;
    std::string serverFingerprintLog;
    std::string serverError;
    char received = 0;
    std::thread server([&]() {
        asio::error_code ec;
        auto context = createTlsContext(true, serverProfile, &serverError);
        if (!context)
            return;

        TlsStream stream(io, *context);
        if (!acceptor.accept(stream.next_layer(), ec)) {
            serverError = ec.message();
            return;
        }
        stream.handshake(asio::ssl::stream_base::server, ec);
        if (ec) {
            serverError = ec.message();
            return;
        }
        serverVerified = verifyPeerFingerprint(stream.native_handle(), serverProfile.trustedClients,
                                               &serverFingerprintLog, &serverError);
        if (!serverVerified)
            return;

        if (stream.read_some(&received, 1, ec) != 1) {
            serverError = ec.message();
            return;
        }
        const char reply = 'k';
        if (stream.write_some(&reply, 1, ec) != 1)
            serverError = ec.message();
    });

    asio::error_code ec;
    auto clientContext = createTlsContext(false, clientProfile, &error);
    ASSERT_TRUE(clientContext) << error;
    TlsStream client(io, *clientContext);
    ASSERT_TRUE(client.next_layer().open(asio::ip::tcp::v4(), asio::socket_type::stream, ec))
            << ec.message();
    ASSERT_TRUE(client.next_layer().connect(
            asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), port), ec))
            << ec.message();
    client.handshake(asio::ssl::stream_base::client, ec);
    ASSERT_FALSE(ec) << ec.message();

    std::string clientFingerprintLog;
    EXPECT_TRUE(verifyPeerFingerprint(client.native_handle(), clientProfile.trustedServers,
                                      &clientFingerprintLog, &error))
            << error;
    EXPECT_NE(clientFingerprintLog.find("peer fingerprint (SHA1)"), std::string::npos);

    // A database that does not contain the server fingerprint must fail.
    std::string mismatchError;
    EXPECT_FALSE(verifyPeerFingerprint(client.native_handle(), clientProfile.trustedClients, nullptr,
                                       &mismatchError));
    EXPECT_NE(mismatchError.find("not trusted"), std::string::npos);

    const char payload = 'c';
    EXPECT_EQ(client.write_some(&payload, 1, ec), 1u) << ec.message();
    char reply = 0;
    EXPECT_EQ(client.read_some(&reply, 1, ec), 1u) << ec.message();
    EXPECT_EQ(reply, 'k');

    server.join();
    EXPECT_TRUE(serverVerified) << serverError;
    EXPECT_EQ(received, 'c');
    EXPECT_NE(serverFingerprintLog.find("peer fingerprint"), std::string::npos);
}

TEST(SessionFrameTest, UsesLegacyPacketStreamFilterLengthPrefixForHello)
{
    TempProfile serverDir;
    TempProfile clientDir;

    TlsProfile serverProfile;
    TlsProfile clientProfile;
    std::string error;
    ASSERT_TRUE(prepareTlsProfile(serverDir.path().string(), serverProfile, &error)) << error;
    ASSERT_TRUE(prepareTlsProfile(clientDir.path().string(), clientProfile, &error)) << error;
    trustFingerprint(serverProfile.trustedClients, clientProfile.localFingerprint);
    trustFingerprint(clientProfile.trustedServers, serverProfile.localFingerprint);

    asio::io_context io;
    asio::ip::tcp::acceptor acceptor(io);
    std::string acceptorError;
    const uint16_t port = startAcceptor(acceptor, io, &acceptorError);
    ASSERT_NE(port, 0) << acceptorError;

    std::string serverError;
    std::string serverClientName;
    std::thread server([&]() {
        asio::error_code ec;
        auto context = createTlsContext(true, serverProfile, &serverError);
        if (!context)
            return;
        TlsStream stream(io, *context);
        if (!acceptor.accept(stream.next_layer(), ec)) {
            serverError = ec.message();
            return;
        }
        stream.handshake(asio::ssl::stream_base::server, ec);
        if (ec) {
            serverError = ec.message();
            return;
        }
        std::mutex writeMutex;
        if (!writeAll(stream, encodeHello({ 1, 6 }), writeMutex, &serverError))
            return;
        HelloBack helloBack;
        if (!readHelloBack(stream, helloBack, &serverError))
            return;
        serverClientName = helloBack.name;
    });

    auto clientContext = createTlsContext(false, clientProfile, &error);
    ASSERT_TRUE(clientContext) << error;
    TlsStream client(io, *clientContext);
    asio::error_code ec;
    ASSERT_TRUE(client.next_layer().open(asio::ip::tcp::v4(), asio::socket_type::stream, ec))
            << ec.message();
    ASSERT_TRUE(client.next_layer().connect(
            asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), port), ec))
            << ec.message();
    client.handshake(asio::ssl::stream_base::client, ec);
    ASSERT_FALSE(ec) << ec.message();

    // Legacy PacketStreamFilter prefixes the 11-byte Hello payload with a
    // 4-byte big-endian length, so old peers see 00 00 00 0b first.
    std::string raw;
    ASSERT_TRUE(readExact(client, raw, 15, &error)) << error;
    const std::string expected = std::string("\x00\x00\x00\x0b", 4) + encodeHello({ 1, 6 });
    EXPECT_EQ(raw, expected);

    std::mutex writeMutex;
    ASSERT_TRUE(writeAll(client, encodeHelloBack({ 1, 6, "legacy-peer" }), writeMutex, &error))
            << error;
    server.join();
    EXPECT_TRUE(serverError.empty()) << serverError;
    EXPECT_EQ(serverClientName, "legacy-peer");
}

TEST(TlsFingerprintTest, RejectsMissingTrustDatabase)
{
    TempProfile dir;
    TlsProfile profile;
    std::string error;
    ASSERT_TRUE(prepareTlsProfile(dir.path().string(), profile, &error)) << error;

    // Without a handshake there is no peer certificate, so fail closed before
    // the database is even consulted.
    EXPECT_FALSE(verifyPeerFingerprint(nullptr, profile.trustedServers, nullptr, &error));
    EXPECT_FALSE(error.empty());
}

// The barrier sessions read on one thread while the input pump, clipboard and
// keepalive write on others. asio::ssl::stream (and the SSL object below it)
// must not be used concurrently, so this stresses exactly that pattern.
TEST(TlsConcurrencyTest, ConcurrentReadAndWriteStayConsistent)
{
    TempProfile serverDir;
    TempProfile clientDir;

    TlsProfile serverProfile;
    TlsProfile clientProfile;
    std::string error;
    ASSERT_TRUE(prepareTlsProfile(serverDir.path().string(), serverProfile, &error)) << error;
    ASSERT_TRUE(prepareTlsProfile(clientDir.path().string(), clientProfile, &error)) << error;
    trustFingerprint(serverProfile.trustedClients, clientProfile.localFingerprint);
    trustFingerprint(clientProfile.trustedServers, serverProfile.localFingerprint);

    asio::io_context io;
    asio::ip::tcp::acceptor acceptor(io);
    std::string acceptorError;
    const uint16_t port = startAcceptor(acceptor, io, &acceptorError);
    ASSERT_NE(port, 0) << acceptorError;

    std::string serverError;
    std::string clientError;
    std::atomic<int> echoed { 0 };

    std::thread server([&]() {
        asio::error_code ec;
        auto context = createTlsContext(true, serverProfile, &serverError);
        if (!context)
            return;
        TlsStream stream(io, *context);
        if (!acceptor.accept(stream.next_layer(), ec)) {
            serverError = ec.message();
            return;
        }
        stream.handshake(asio::ssl::stream_base::server, ec);
        if (ec) {
            serverError = "handshake: " + ec.message();
            return;
        }

        // Reader thread: blocked in read while the writer below runs.
        std::thread reader([&] {
            char buffer[64];
            int total = 0;
            while (total < 64 * 3000) {
                asio::error_code readEc;
                const std::size_t n = stream.read_some(buffer, sizeof(buffer), readEc);
                if (readEc) {
                    serverError = "read: " + readEc.message();
                    return;
                }
                total += static_cast<int>(n);
            }
        });

        for (int i = 0; i < 3000; ++i) {
            char payload[64] = {};
            asio::error_code writeEc;
            stream.write_some(payload, sizeof(payload), writeEc);
            if (writeEc) {
                serverError = "write: " + writeEc.message();
                break;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        reader.join();
    });

    auto clientContext = createTlsContext(false, clientProfile, &error);
    ASSERT_TRUE(clientContext) << error;
    TlsStream client(io, *clientContext);
    asio::error_code ec;
    ASSERT_TRUE(client.next_layer().open(asio::ip::tcp::v4(), asio::socket_type::stream, ec))
            << ec.message();
    ASSERT_TRUE(client.next_layer().connect(
            asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), port), ec))
            << ec.message();
    client.handshake(asio::ssl::stream_base::client, ec);
    ASSERT_FALSE(ec) << ec.message();

    // Client echoes everything back, like the peer's read/write threads.
    std::thread clientWriter([&] {
        char buffer[64];
        int total = 0;
        while (total < 64 * 3000) {
            asio::error_code readEc;
            const std::size_t n = client.read_some(buffer, sizeof(buffer), readEc);
            if (readEc) {
                clientError = "read: " + readEc.message();
                return;
            }
            total += static_cast<int>(n);
            asio::error_code writeEc;
            client.write_some(buffer, n, writeEc);
            if (writeEc) {
                clientError = "write: " + writeEc.message();
                return;
            }
            ++echoed;
        }
    });

    server.join();
    clientWriter.join();
    EXPECT_TRUE(serverError.empty()) << serverError;
    EXPECT_TRUE(clientError.empty()) << clientError;
    EXPECT_EQ(echoed.load(), 3000);
}
