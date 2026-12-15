// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "lib/cooperation/core/share/mesh/client_session.h"
#include "lib/cooperation/core/share/mesh/clipboard_stream.h"
#include "fingerprintdatabase.h"

#include <deskmesh/clipboard.h>
#include <deskmesh/input.h>

#include <asio/asio.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace coop::share::mesh;
namespace fs = std::filesystem;

namespace {

template <typename Predicate>
bool waitFor(Predicate predicate, int timeoutMs = 5000)
{
    const auto deadline = std::chrono::steady_clock::now()
            + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return predicate();
}

class TempProfile {
public:
    TempProfile()
    {
        const char *home = std::getenv("HOME");
        const fs::path base = home ? fs::path(home) / "tmp" / "dde-cooperation"
                                   : fs::temp_directory_path();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        static unsigned counter = 0;
        path_ = base / ("mesh-client-" + std::to_string(stamp) + "-"
                        + std::to_string(counter++));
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

struct Profiles {
    TempProfile serverDir;
    TempProfile clientDir;
    TlsProfile server;
    TlsProfile client;

    bool init(std::string *error)
    {
        if (!prepareTlsProfile(serverDir.path().string(), server, error))
            return false;
        if (!prepareTlsProfile(clientDir.path().string(), client, error))
            return false;
        trustFingerprint(server.trustedClients, client.localFingerprint);
        trustFingerprint(client.trustedServers, server.localFingerprint);
        return true;
    }
};

struct FakeServerOptions {
    uint16_t major = kProtocolMajorVersion;
    uint16_t minor = kProtocolMinorVersion;
    bool sendEnter = true;
};

class FakeServer {
public:
    using Script = std::function<void(FakeServer &)>;

    FakeServer(TlsProfile profile, FakeServerOptions options, Script script)
        : profile_(std::move(profile)), options_(options), script_(std::move(script))
    {
    }

    ~FakeServer()
    {
        stop();
        join();
    }

    bool start(std::string *error)
    {
        asio::error_code ec;
        if (!acceptor_.open(asio::ip::tcp::v4(), ec)) {
            *error = ec.message();
            return false;
        }
        if (!acceptor_.bind(
                    asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0), ec)) {
            *error = ec.message();
            return false;
        }
        if (!acceptor_.listen(1, ec)) {
            *error = ec.message();
            return false;
        }
        port_ = acceptor_.local_endpoint(ec).port();
        if (ec) {
            *error = ec.message();
            return false;
        }
        thread_ = std::thread(&FakeServer::run, this);
        return true;
    }

    uint16_t port() const { return port_; }

    bool send(std::string_view frame, std::string *error = nullptr)
    {
        if (!stream_) {
            if (error)
                *error = "server stream is not connected";
            return false;
        }
        return writeAll(*stream_, frame, writeMutex_, error);
    }

    bool readMessage(std::string &message, std::string *error = nullptr)
    {
        if (!stream_) {
            if (error)
                *error = "server stream is not connected";
            return false;
        }
        return coop::share::mesh::readMessage(*stream_, message, error);
    }

    bool readUntil(std::string_view code, std::string &message,
                   std::string *error = nullptr, int limit = 64)
    {
        for (int i = 0; i < limit; ++i) {
            if (!readMessage(message, error))
                return false;
            if (message.size() >= 4 && message.compare(0, 4, code) == 0)
                return true;
        }
        if (error)
            *error = "message not received: " + std::string(code);
        return false;
    }

    void stop()
    {
        asio::error_code ec;
        if (stream_)
            stream_->next_layer().close(ec);
        acceptor_.close(ec);
    }

    void join()
    {
        if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id())
            thread_.join();
    }

private:
    void setError(const std::string &error)
    {
        std::lock_guard<std::mutex> lock(errorMutex_);
        error_ = error;
    }

    void run()
    {
        std::string error;
        auto context = createTlsContext(true, profile_, &error);
        if (!context) {
            setError(error);
            return;
        }

        stream_ = std::make_unique<TlsStream>(io_, *context);
        asio::error_code ec;
        if (!acceptor_.accept(stream_->next_layer(), ec)) {
            setError("accept failed: " + ec.message());
            return;
        }
        stream_->handshake(asio::ssl::stream_base::server, ec);
        if (ec) {
            setError("TLS handshake failed: " + ec.message());
            return;
        }
        std::string fingerprintLog;
        if (!verifyPeerFingerprint(stream_->native_handle(), profile_.trustedClients,
                                   &fingerprintLog, &error)) {
            setError(error);
            return;
        }

        Hello hello;
        hello.major = options_.major;
        hello.minor = options_.minor;
        if (!send(encodeHello(hello), &error)) {
            setError(error);
            return;
        }

        HelloBack helloBack;
        if (!readHelloBack(*stream_, helloBack, &error)) {
            setError("hello back failed: " + error);
            return;
        }
        clientName_ = helloBack.name;

        // Like the legacy server, ask for screen info right after the
        // handshake; the client answers with DINF.
        if (!send(encodeSimpleMessage(msg::kQueryInfo), &error)) {
            setError(error);
            return;
        }

        if (options_.sendEnter) {
            EnterInfo enter;
            enter.sequence = 0;
            if (!send(encodeEnter(enter), &error)) {
                setError(error);
                return;
            }
        }

        if (script_)
            script_(*this);
    }

    TlsProfile profile_;
    FakeServerOptions options_;
    Script script_;
    asio::io_context io_;
    asio::ip::tcp::acceptor acceptor_ { io_ };
    std::unique_ptr<TlsStream> stream_;
    std::thread thread_;
    std::mutex writeMutex_;
    std::mutex errorMutex_;
    std::string error_;
    uint16_t port_ = 0;
    std::string clientName_;
};

struct InputRecord {
    enum class Kind {
        Key,
        Button,
        Move,
        Wheel,
        Flush,
        LockState,
        ReleaseAll,
    };

    Kind kind = Kind::Key;
    uint32_t keysym = 0;
    int button = 0;
    bool pressed = false;
    int x = 0;
    int y = 0;
    int dx = 0;
    int dy = 0;
};

class FakeInjector : public deskmesh::IInputInjector, public deskmesh::IInputState {
public:
    deskmesh::Status movePointer(int x, int y) override
    {
        record([&](InputRecord &r) {
            r.kind = InputRecord::Kind::Move;
            r.x = x;
            r.y = y;
        });
        return {};
    }

    deskmesh::Status button(int button, bool pressed) override
    {
        record([&](InputRecord &r) {
            r.kind = InputRecord::Kind::Button;
            r.button = button;
            r.pressed = pressed;
        });
        return {};
    }

    deskmesh::Status wheel(int deltaX, int deltaY) override
    {
        record([&](InputRecord &r) {
            r.kind = InputRecord::Kind::Wheel;
            r.dx = deltaX;
            r.dy = deltaY;
        });
        return {};
    }

    deskmesh::Status key(uint32_t keysym, bool pressed) override
    {
        record([&](InputRecord &r) {
            r.kind = InputRecord::Kind::Key;
            r.keysym = keysym;
            r.pressed = pressed;
        });
        return {};
    }

    deskmesh::Status flush() override
    {
        record([](InputRecord &r) { r.kind = InputRecord::Kind::Flush; });
        return {};
    }

    deskmesh::Status releaseAll() override
    {
        record([](InputRecord &r) { r.kind = InputRecord::Kind::ReleaseAll; });
        return {};
    }

    deskmesh::Status setLockState(const deskmesh::LockState &state) override
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lockState_ = state;
            InputRecord record;
            record.kind = InputRecord::Kind::LockState;
            records_.push_back(record);
        }
        cv_.notify_all();
        return {};
    }

    deskmesh::Status setModifierState(uint32_t) override { return {}; }

    deskmesh::PointerState pointerState() override { return {}; }

    std::vector<InputRecord> records() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return records_;
    }

    deskmesh::LockState lockState() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return lockState_;
    }

    template <typename Predicate>
    bool waitFor(Predicate predicate, int timeoutMs = 5000)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        return cv_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                            [&]() { return predicate(records_); });
    }

private:
    template <typename Fill>
    void record(Fill fill)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            InputRecord record;
            fill(record);
            records_.push_back(std::move(record));
        }
        cv_.notify_all();
    }

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<InputRecord> records_;
    deskmesh::LockState lockState_;
};

class FakeClipboard : public deskmesh::IClipboard {
public:
    deskmesh::Status start() override
    {
        started_ = true;
        return {};
    }

    void stop() override { started_ = false; }

    std::vector<std::string> mimeTypes() const override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return mimes_;
    }

    std::vector<uint8_t> read(const std::string &mime) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = data_.find(mime);
        if (it == data_.end())
            return {};
        return it->second;
    }

    deskmesh::Status write(const std::string &mime,
                           const std::vector<uint8_t> &data) override
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            mimes_ = { mime };
            data_.clear();
            data_[mime] = data;
            writes_.push_back({ mime, data });
        }
        cv_.notify_all();
        return {};
    }

    void setCallback(std::function<void()> callback) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        callback_ = std::move(callback);
    }

    void setLocal(const std::string &mime, const std::string &data)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        mimes_ = { mime };
        data_.clear();
        data_[mime] = std::vector<uint8_t>(data.begin(), data.end());
    }

    void triggerCallback()
    {
        std::function<void()> callback;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            callback = callback_;
        }
        if (callback)
            callback();
    }

    std::vector<std::pair<std::string, std::vector<uint8_t>>> writes() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return writes_;
    }

    template <typename Predicate>
    bool waitForWrites(Predicate predicate, int timeoutMs = 3000)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        return cv_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                            [&]() { return predicate(writes_); });
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<std::string> mimes_;
    std::map<std::string, std::vector<uint8_t>> data_;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> writes_;
    std::function<void()> callback_;
    bool started_ = false;
};

ClientSessionOptions makeOptions(const TlsProfile &profile, uint16_t port)
{
    ClientSessionOptions options;
    options.serverHost = "127.0.0.1";
    options.port = port;
    options.clientName = "dde-cooperation-test";
    options.tls = profile;
    return options;
}

} // namespace

TEST(ClientSessionTest, RejectsPlaintext)
{
    ClientSessionOptions options;
    options.serverHost = "127.0.0.1";
    options.cryptoEnabled = false;

    ClientSession session(options, nullptr, nullptr);
    std::string error;
    EXPECT_FALSE(session.start(&error));
    EXPECT_NE(error.find("TLS is required"), std::string::npos);
    EXPECT_EQ(session.state(), SessionState::Closed);
}

TEST(ClientSessionTest, ConnectsAndReportsScreenInfo)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    std::atomic<bool> sawInfo { false };
    ScreenInfo received;

    FakeServer server(profiles.server, {}, [&](FakeServer &fake) {
        std::string message;
        if (!fake.readUntil(msg::kInfo, message, &error)) {
            ADD_FAILURE() << error;
            return;
        }
        ASSERT_TRUE(decodeScreenInfo(message, received, &error)) << error;
        sawInfo = true;
    });

    ASSERT_TRUE(server.start(&error)) << error;

    ClientSessionOptions options = makeOptions(profiles.client, server.port());
    options.screenInfo.x = 0;
    options.screenInfo.y = 0;
    options.screenInfo.w = 1920;
    options.screenInfo.h = 1080;
    options.screenInfo.mouseX = 10;
    options.screenInfo.mouseY = 20;

    ClientSession session(options, nullptr, nullptr);
    ASSERT_TRUE(session.start(&error)) << error;
    EXPECT_TRUE(waitFor([&]() { return sawInfo.load(); }));
    EXPECT_EQ(received.w, 1920);
    EXPECT_EQ(received.h, 1080);
    EXPECT_EQ(received.mouseX, 10);
    EXPECT_EQ(received.mouseY, 20);
    EXPECT_TRUE(session.isConnected());
    session.stop();
}

TEST(ClientSessionTest, InjectsRemoteInput)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    FakeServer server(profiles.server, {}, [&](FakeServer &fake) {
        ASSERT_TRUE(fake.send(encodeSimpleMessage(msg::kResetOptions), &error)) << error;
        KeyInfo key;
        key.key = 0x61; // 'a'
        ASSERT_TRUE(fake.send(encodeKeyDown(key), &error)) << error;
        ASSERT_TRUE(fake.send(encodeKeyUp(key), &error)) << error;

        KeyRepeatInfo repeat;
        repeat.key = 0x62; // 'b'
        repeat.count = 2;
        ASSERT_TRUE(fake.send(encodeKeyRepeat(repeat), &error)) << error;

        Position position;
        position.x = 100;
        position.y = 200;
        ASSERT_TRUE(fake.send(encodeMouseMove(position), &error)) << error;

        WheelDelta relative;
        relative.dx = 5;
        relative.dy = -5;
        ASSERT_TRUE(fake.send(encodeMouseRelMove(relative), &error)) << error;

        ASSERT_TRUE(fake.send(encodeMouseButton(msg::kMouseDown, 1), &error)) << error;
        ASSERT_TRUE(fake.send(encodeMouseButton(msg::kMouseUp, 1), &error)) << error;

        WheelDelta wheel;
        wheel.dx = 120;
        wheel.dy = -120;
        ASSERT_TRUE(fake.send(encodeMouseWheel(wheel), &error)) << error;
    });
    ASSERT_TRUE(server.start(&error)) << error;

    FakeInjector injector;
    ClientSessionOptions options = makeOptions(profiles.client, server.port());
    ClientSession session(options, &injector, nullptr);
    ASSERT_TRUE(session.start(&error)) << error;

    EXPECT_TRUE(waitFor([&]() {
        return injector.waitFor([](const std::vector<InputRecord> &records) {
            int keys = 0;
            int buttons = 0;
            int wheels = 0;
            for (const auto &record : records) {
                if (record.kind == InputRecord::Kind::Key)
                    ++keys;
                if (record.kind == InputRecord::Kind::Button)
                    ++buttons;
                if (record.kind == InputRecord::Kind::Wheel)
                    ++wheels;
            }
            return keys >= 6 && buttons == 2 && wheels == 1;
        }, 50);
    }));

    const auto records = injector.records();
    std::vector<std::pair<uint32_t, bool>> keys;
    std::vector<std::pair<int, int>> moves;
    std::vector<std::pair<int, bool>> buttons;
    std::vector<std::pair<int, int>> wheels;
    for (const auto &record : records) {
        switch (record.kind) {
        case InputRecord::Kind::Key:
            keys.push_back({ record.keysym, record.pressed });
            break;
        case InputRecord::Kind::Move:
            moves.push_back({ record.x, record.y });
            break;
        case InputRecord::Kind::Button:
            buttons.push_back({ record.button, record.pressed });
            break;
        case InputRecord::Kind::Wheel:
            wheels.push_back({ record.dx, record.dy });
            break;
        default:
            break;
        }
    }

    ASSERT_GE(keys.size(), 6u);
    EXPECT_EQ(keys[0], std::make_pair(0x61u, true));
    EXPECT_EQ(keys[1], std::make_pair(0x61u, false));
    EXPECT_EQ(keys[2], std::make_pair(0x62u, true));
    EXPECT_EQ(keys[3], std::make_pair(0x62u, false));
    EXPECT_EQ(keys[4], std::make_pair(0x62u, true));
    EXPECT_EQ(keys[5], std::make_pair(0x62u, false));

    ASSERT_GE(moves.size(), 3u); // CINN (0,0), DMMV, DMRM
    EXPECT_EQ(moves[1], std::make_pair(100, 200));
    EXPECT_EQ(moves[2], std::make_pair(105, 195));

    ASSERT_EQ(buttons.size(), 2u);
    EXPECT_EQ(buttons[0], std::make_pair(1, true));
    EXPECT_EQ(buttons[1], std::make_pair(1, false));

    ASSERT_EQ(wheels.size(), 1u);
    EXPECT_EQ(wheels[0], std::make_pair(1, -1));

    session.stop();
}

TEST(ClientSessionTest, AppliesRemoteClipboard)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    ClipboardPayload payload;
    payload.hasText = true;
    payload.text = "remote text";
    const std::string marshalled = marshalClipboard(payload);

    FakeServer server(profiles.server, {}, [&](FakeServer &fake) {
        ClipboardAnnounce announce;
        announce.id = 0;
        announce.sequence = 0;
        ASSERT_TRUE(fake.send(encodeClipboardAnnounce(announce), &error)) << error;
        for (const auto &packet : chunkClipboardData(marshalled, ClipboardId::Clipboard, 0)) {
            ASSERT_TRUE(fake.send(encodeClipboardData(packet), &error)) << error;
        }
    });
    ASSERT_TRUE(server.start(&error)) << error;

    FakeClipboard clipboard;
    ClientSessionOptions options = makeOptions(profiles.client, server.port());
    ClientSession session(options, nullptr, &clipboard);
    ASSERT_TRUE(session.start(&error)) << error;

    EXPECT_TRUE(clipboard.waitForWrites([](const auto &writes) { return !writes.empty(); }));
    const auto writes = clipboard.writes();
    ASSERT_FALSE(writes.empty());
    EXPECT_EQ(writes.front().first, "text/plain;charset=utf-8");
    EXPECT_EQ(std::string(writes.front().second.begin(), writes.front().second.end()),
              "remote text");
    session.stop();
}

TEST(ClientSessionTest, SendsLocalClipboard)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    std::atomic<bool> done { false };
    std::string remoteText;

    FakeServer server(profiles.server, {}, [&](FakeServer &fake) {
        std::string message;
        if (!fake.readUntil(msg::kClipboardAnnounce, message, &error)) {
            ADD_FAILURE() << error;
            return;
        }
        ClipboardAnnounce announce;
        ASSERT_TRUE(decodeClipboardAnnounce(message, announce, &error)) << error;
        EXPECT_EQ(announce.id, 0);

        ClipboardAccumulator accumulator;
        std::string completed;
        bool finished = false;
        while (!finished) {
            if (!fake.readMessage(message, &error)) {
                ADD_FAILURE() << error;
                return;
            }
            if (message.compare(0, 4, msg::kClipboardData) != 0)
                continue;
            ClipboardPacket packet;
            ASSERT_TRUE(decodeClipboardData(message, packet, &error)) << error;
            ASSERT_TRUE(accumulator.feed(packet, &completed, &finished, &error)) << error;
        }

        ClipboardPayload payload;
        ASSERT_TRUE(unmarshalClipboard(completed, payload, &error)) << error;
        remoteText = payload.text;
        done = true;
    });
    ASSERT_TRUE(server.start(&error)) << error;

    FakeClipboard clipboard;
    clipboard.setLocal("text/plain;charset=utf-8", "local text");

    ClientSessionOptions options = makeOptions(profiles.client, server.port());
    ClientSession session(options, nullptr, &clipboard);
    ASSERT_TRUE(session.start(&error)) << error;
    ASSERT_TRUE(session.sendLocalClipboard(&error)) << error;

    EXPECT_TRUE(waitFor([&]() { return done.load(); }));
    EXPECT_EQ(remoteText, "local text");
    session.stop();
}

TEST(ClientSessionTest, RejectsUntrustedServer)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    // Replace the trust database with a non-empty entry that does not match
    // the server certificate.
    trustFingerprint(profiles.client.trustedServers, profiles.client.localFingerprint);

    FakeServer server(profiles.server, {}, [](FakeServer &) {});
    ASSERT_TRUE(server.start(&error)) << error;

    ClientSessionOptions options = makeOptions(profiles.client, server.port());
    ClientSession session(options, nullptr, nullptr);
    EXPECT_FALSE(session.start(&error));
    EXPECT_NE(error.find("not trusted"), std::string::npos);
    EXPECT_EQ(session.state(), SessionState::Closed);
}

TEST(ClientSessionTest, RejectsOldProtocol)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    FakeServerOptions serverOptions;
    serverOptions.minor = 5;
    serverOptions.sendEnter = false;
    FakeServer server(profiles.server, serverOptions, [](FakeServer &) {});
    ASSERT_TRUE(server.start(&error)) << error;

    ClientSessionOptions options = makeOptions(profiles.client, server.port());
    ClientSession session(options, nullptr, nullptr);
    EXPECT_FALSE(session.start(&error));
    EXPECT_NE(error.find("incompatible server protocol"), std::string::npos);
}

TEST(ClientSessionTest, StopIsIdempotent)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    FakeServer server(profiles.server, {}, [&](FakeServer &fake) {
        std::string message;
        while (fake.readMessage(message, &error))
            ; // Wait for the client to disconnect.
    });
    ASSERT_TRUE(server.start(&error)) << error;

    ClientSessionOptions options = makeOptions(profiles.client, server.port());
    ClientSession session(options, nullptr, nullptr);
    ASSERT_TRUE(session.start(&error)) << error;

    session.stop();
    session.stop();
    EXPECT_EQ(session.state(), SessionState::Closed);
}
