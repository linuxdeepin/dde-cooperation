// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "lib/cooperation/core/share/mesh/server_session.h"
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
        path_ = base / ("barrier-server-" + std::to_string(stamp) + "-"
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

struct FakeClientOptions {
    uint16_t major = kProtocolMajorVersion;
    uint16_t minor = kProtocolMinorVersion;
    std::string name = "fake-client";
};

class FakeClient {
public:
    using Script = std::function<void(FakeClient &)>;

    FakeClient(TlsProfile profile, uint16_t port, FakeClientOptions options, Script script)
        : profile_(std::move(profile)), port_(port), options_(std::move(options)),
          script_(std::move(script))
    {
    }

    ~FakeClient()
    {
        stop();
        join();
    }

    bool start(std::string *error)
    {
        (void)error;
        thread_ = std::thread(&FakeClient::run, this);
        return true;
    }

    bool send(std::string_view frame, std::string *error = nullptr)
    {
        if (!stream_) {
            if (error)
                *error = "client stream is not connected";
            return false;
        }
        return writeAll(*stream_, frame, writeMutex_, error);
    }

    bool readMessage(std::string &message, std::string *error = nullptr)
    {
        if (!stream_) {
            if (error)
                *error = "client stream is not connected";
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

    bool waitFinished(int timeoutMs = 3000) const
    {
        return waitFor([this]() { return finished_.load(); }, timeoutMs);
    }

    std::string error() const
    {
        std::lock_guard<std::mutex> lock(errorMutex_);
        return error_;
    }

    void stop()
    {
        if (stream_) {
            asio::error_code ec;
            stream_->next_layer().close(ec);
        }
    }

    void join()
    {
        if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id())
            thread_.join();
    }

private:
    void finish(const std::string &error = {})
    {
        if (!error.empty()) {
            std::lock_guard<std::mutex> lock(errorMutex_);
            error_ = error;
        }
        finished_ = true;
    }

    void run()
    {
        std::string error;
        auto context = createTlsContext(false, profile_, &error);
        if (!context) {
            finish(error);
            return;
        }

        stream_ = std::make_unique<TlsStream>(io_, *context);
        asio::error_code ec;
        if (!stream_->next_layer().open(asio::ip::tcp::v4(), asio::socket_type::stream, ec)) {
            finish("socket open failed: " + ec.message());
            return;
        }
        if (!stream_->next_layer().connect(
                    asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), port_), ec)) {
            finish("connect failed: " + ec.message());
            return;
        }
        stream_->handshake(asio::ssl::stream_base::client, ec);
        if (ec) {
            finish("TLS handshake failed: " + ec.message());
            return;
        }
        std::string fingerprintLog;
        if (!verifyPeerFingerprint(stream_->native_handle(), profile_.trustedServers,
                                   &fingerprintLog, &error)) {
            finish(error);
            return;
        }

        Hello hello;
        if (!readHello(*stream_, hello, &error)) {
            finish("read hello failed: " + error);
            return;
        }
        if (hello.major < kProtocolMajorVersion
            || (hello.major == kProtocolMajorVersion
                && hello.minor < kProtocolMinorVersion)) {
            finish("incompatible server protocol");
            return;
        }

        HelloBack helloBack;
        helloBack.major = options_.major;
        helloBack.minor = options_.minor;
        helloBack.name = options_.name;
        if (!send(encodeHelloBack(helloBack), &error)) {
            finish(error);
            return;
        }

        if (script_)
            script_(*this);
        finish();
    }

    TlsProfile profile_;
    uint16_t port_ = 0;
    FakeClientOptions options_;
    Script script_;
    asio::io_context io_;
    std::unique_ptr<TlsStream> stream_;
    std::thread thread_;
    std::mutex writeMutex_;
    mutable std::mutex errorMutex_;
    std::string error_;
    std::atomic<bool> finished_ { false };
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

void sendClientInfo(FakeClient &client)
{
    std::string error;
    std::string message;
    ASSERT_TRUE(client.readUntil(msg::kQueryInfo, message, &error)) << error;

    ScreenInfo info;
    info.x = 0;
    info.y = 0;
    info.w = 1280;
    info.h = 720;
    info.mouseX = 5;
    info.mouseY = 6;
    ASSERT_TRUE(client.send(encodeScreenInfo(info), &error)) << error;
    ASSERT_TRUE(client.readUntil(msg::kInfoAck, message, &error)) << error;
}

ServerSessionOptions makeOptions(const Profiles &profiles)
{
    ServerSessionOptions options;
    options.listenAddress = "127.0.0.1";
    options.port = 0;
    options.screenName = "server";
    options.tls = profiles.server;
    return options;
}

} // namespace

TEST(ServerSessionTest, RejectsPlaintext)
{
    ServerSessionOptions options;
    options.cryptoEnabled = false;

    ServerSession session(options, nullptr);
    std::string error;
    EXPECT_FALSE(session.start(&error));
    EXPECT_NE(error.find("TLS is required"), std::string::npos);
    EXPECT_EQ(session.state(), SessionState::Closed);
}

TEST(ServerSessionTest, AcceptsClientAndReportsItsInfo)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    std::atomic<bool> infoSent { false };

    ServerSession session(makeOptions(profiles), nullptr);
    ASSERT_TRUE(session.start(&error)) << error;
    EXPECT_TRUE(session.isListening());
    ASSERT_NE(session.port(), 0);

    FakeClient connectedClient(profiles.client, session.port(), {}, [&](FakeClient &fake) {
        sendClientInfo(fake);
        infoSent = true;
    });
    ASSERT_TRUE(connectedClient.start(&error)) << error;

    EXPECT_TRUE(waitFor([&]() { return session.isClientConnected(); }));
    EXPECT_TRUE(waitFor([&]() { return infoSent.load(); }));
    EXPECT_EQ(session.clientName(), "fake-client");
    EXPECT_TRUE(session.hasClientInfo());
    const ScreenInfo info = session.clientScreenInfo();
    EXPECT_EQ(info.w, 1280);
    EXPECT_EQ(info.h, 720);
    EXPECT_EQ(info.mouseX, 5);
    EXPECT_EQ(info.mouseY, 6);
    EXPECT_EQ(session.state(), SessionState::Connected);
    session.stop();
}

TEST(ServerSessionTest, RejectsUntrustedClient)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;
    // A non-empty but wrong client trust database.
    trustFingerprint(profiles.server.trustedClients, profiles.server.localFingerprint);

    ServerSession session(makeOptions(profiles), nullptr);
    ASSERT_TRUE(session.start(&error)) << error;

    FakeClient untrustedClient(profiles.client, session.port(), {}, [](FakeClient &) {});
    ASSERT_TRUE(untrustedClient.start(&error)) << error;
    EXPECT_TRUE(untrustedClient.waitFinished());
    EXPECT_NE(untrustedClient.error().find("read hello failed"), std::string::npos);
    EXPECT_FALSE(session.isClientConnected());
    EXPECT_TRUE(session.isListening());
    session.stop();
}

TEST(ServerSessionTest, RejectsIncompatibleProtocol)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    FakeClientOptions clientOptions;
    clientOptions.minor = 5;

    ServerSession session(makeOptions(profiles), nullptr);
    ASSERT_TRUE(session.start(&error)) << error;

    FakeClient oldClient(profiles.client, session.port(), clientOptions, [](FakeClient &) {});
    ASSERT_TRUE(oldClient.start(&error)) << error;
    EXPECT_TRUE(oldClient.waitFinished());

    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_FALSE(session.isClientConnected());
    EXPECT_TRUE(session.isListening());
    session.stop();
}

TEST(ServerSessionTest, ForwardsInputWhileActive)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    struct Captured {
        EnterInfo enter;
        bool sawEnter = false;
        KeyInfo keyDown;
        KeyInfo keyUp;
        Position move;
        uint8_t buttonDown = 0;
        uint8_t buttonUp = 0;
        WheelDelta wheel;
        std::atomic<bool> sawLeave { false };
        std::atomic<bool> done { false };
    } captured;

    ServerSession session(makeOptions(profiles), nullptr);
    ASSERT_TRUE(session.start(&error)) << error;
    FakeClient connectedClient(profiles.client, session.port(), {}, [&](FakeClient &fake) {
        sendClientInfo(fake);
        std::string message;
        if (!fake.readUntil(msg::kEnter, message, &error)) {
            ADD_FAILURE() << error;
            return;
        }
        ASSERT_TRUE(decodeEnter(message, captured.enter, &error)) << error;
        captured.sawEnter = true;

        ASSERT_TRUE(fake.readUntil(msg::kKeyDown, message, &error)) << error;
        ASSERT_TRUE(decodeKeyDown(message, captured.keyDown, &error)) << error;
        ASSERT_TRUE(fake.readUntil(msg::kKeyUp, message, &error)) << error;
        ASSERT_TRUE(decodeKeyUp(message, captured.keyUp, &error)) << error;
        ASSERT_TRUE(fake.readUntil(msg::kMouseMove, message, &error)) << error;
        ASSERT_TRUE(decodeMouseMove(message, captured.move, &error)) << error;
        ASSERT_TRUE(fake.readUntil(msg::kMouseDown, message, &error)) << error;
        ASSERT_TRUE(decodeMouseButton(msg::kMouseDown, message, captured.buttonDown, &error))
                << error;
        ASSERT_TRUE(fake.readUntil(msg::kMouseUp, message, &error)) << error;
        ASSERT_TRUE(decodeMouseButton(msg::kMouseUp, message, captured.buttonUp, &error))
                << error;
        ASSERT_TRUE(fake.readUntil(msg::kMouseWheel, message, &error)) << error;
        ASSERT_TRUE(decodeMouseWheel(message, captured.wheel, &error)) << error;
        ASSERT_TRUE(fake.readUntil(msg::kLeave, message, &error)) << error;
        captured.sawLeave = true;
        captured.done = true;
    });
    ASSERT_TRUE(connectedClient.start(&error)) << error;

    EXPECT_TRUE(waitFor([&]() { return session.isClientConnected(); }));
    EXPECT_TRUE(waitFor([&]() { return session.hasClientInfo(); }));
    ASSERT_TRUE(session.enterClient(10, 20, &error)) << error;
    EXPECT_TRUE(session.isActive());

    deskmesh::InputEvent event;
    event.type = deskmesh::InputEvent::Type::KeyPress;
    event.keysym = 0x61;
    event.modifiers = deskmesh::ModifierShift;
    event.lockState.capsLock = true;
    ASSERT_TRUE(session.forwardInput(event, &error)) << error;

    event.type = deskmesh::InputEvent::Type::KeyRelease;
    ASSERT_TRUE(session.forwardInput(event, &error)) << error;

    event = {};
    event.type = deskmesh::InputEvent::Type::PointerMotion;
    event.x = 110;
    event.y = 220;
    ASSERT_TRUE(session.forwardInput(event, &error)) << error;

    event = {};
    event.type = deskmesh::InputEvent::Type::ButtonPress;
    event.button = 1;
    ASSERT_TRUE(session.forwardInput(event, &error)) << error;
    event.type = deskmesh::InputEvent::Type::ButtonRelease;
    ASSERT_TRUE(session.forwardInput(event, &error)) << error;

    event = {};
    event.type = deskmesh::InputEvent::Type::Wheel;
    event.deltaX = 1;
    event.deltaY = -1;
    ASSERT_TRUE(session.forwardInput(event, &error)) << error;

    ASSERT_TRUE(session.leaveClient(&error)) << error;

    EXPECT_TRUE(waitFor([&]() { return captured.done.load(); }));
    EXPECT_TRUE(captured.sawEnter);
    EXPECT_EQ(captured.enter.x, 10);
    EXPECT_EQ(captured.enter.y, 20);
    EXPECT_EQ(captured.enter.sequence, 1u);
    EXPECT_EQ(captured.enter.mask, 0);
    EXPECT_EQ(captured.keyDown.key, 0x61);
    EXPECT_EQ(captured.keyDown.mask, 0x1001);
    EXPECT_EQ(captured.keyDown.button, 0x61);
    EXPECT_EQ(captured.keyUp.key, 0x61);
    EXPECT_EQ(captured.move.x, 110);
    EXPECT_EQ(captured.move.y, 220);
    EXPECT_EQ(captured.buttonDown, 1);
    EXPECT_EQ(captured.buttonUp, 1);
    EXPECT_EQ(captured.wheel.dx, 120);
    EXPECT_EQ(captured.wheel.dy, -120);
    EXPECT_FALSE(session.isActive());
    session.stop();
}

TEST(ServerSessionTest, AppliesRemoteClipboard)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    ClipboardPayload payload;
    payload.hasText = true;
    payload.text = "from client";
    const std::string marshalled = marshalClipboard(payload);

    FakeClipboard clipboard;
    ServerSession session(makeOptions(profiles), &clipboard);
    ASSERT_TRUE(session.start(&error)) << error;
    FakeClient connectedClient(profiles.client, session.port(), {}, [&](FakeClient &fake) {
        sendClientInfo(fake);
        ClipboardAnnounce announce;
        announce.id = 0;
        announce.sequence = 0;
        ASSERT_TRUE(fake.send(encodeClipboardAnnounce(announce), &error)) << error;
        for (const auto &packet : chunkClipboardData(marshalled, ClipboardId::Clipboard, 0))
            ASSERT_TRUE(fake.send(encodeClipboardData(packet), &error)) << error;
    });
    ASSERT_TRUE(connectedClient.start(&error)) << error;

    EXPECT_TRUE(clipboard.waitForWrites([](const auto &writes) { return !writes.empty(); }));
    const auto writes = clipboard.writes();
    ASSERT_FALSE(writes.empty());
    EXPECT_EQ(writes.front().first, "text/plain;charset=utf-8");
    EXPECT_EQ(std::string(writes.front().second.begin(), writes.front().second.end()),
              "from client");
    session.stop();
}

TEST(ServerSessionTest, SendsLocalClipboard)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    std::atomic<bool> done { false };
    std::string remoteText;

    FakeClipboard clipboard;
    clipboard.setLocal("text/plain;charset=utf-8", "from server");

    ServerSession session(makeOptions(profiles), &clipboard);
    ASSERT_TRUE(session.start(&error)) << error;
    FakeClient connectedClient(profiles.client, session.port(), {}, [&](FakeClient &fake) {
        sendClientInfo(fake);
        std::string message;
        ASSERT_TRUE(fake.readUntil(msg::kClipboardAnnounce, message, &error)) << error;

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
    ASSERT_TRUE(connectedClient.start(&error)) << error;

    EXPECT_TRUE(waitFor([&]() { return session.isClientConnected(); }));
    EXPECT_TRUE(waitFor([&]() { return session.hasClientInfo(); }));
    ASSERT_TRUE(session.enterClient(0, 0, &error)) << error;
    ASSERT_TRUE(session.sendLocalClipboard(&error)) << error;

    EXPECT_TRUE(waitFor([&]() { return done.load(); }));
    EXPECT_EQ(remoteText, "from server");
    session.stop();
}

namespace {

class FakeGrabber final : public deskmesh::IInputGrabber {
public:
    deskmesh::Status grab(const deskmesh::GrabOptions &) override
    {
        grabbed = true;
        return {};
    }
    deskmesh::Status ungrab(int, int) override
    {
        grabbed = false;
        return {};
    }
    bool isGrabbed() const override { return grabbed; }
    deskmesh::Status warpPointer(int, int) override { return {}; }
    deskmesh::LockState lockState() const override { return {}; }
    deskmesh::PointerState pointerState() const override { return {}; }
    void setGrabCallback(
            std::function<void(deskmesh::GrabState, const deskmesh::Status &)> callback) override
    {
        grabCallback = std::move(callback);
    }

    std::atomic<bool> grabbed { true };
    std::function<void(deskmesh::GrabState, const deskmesh::Status &)> grabCallback;
};

} // namespace

// While grabbed, the capture recenters the local cursor, so only the deltas
// describe the remote movement. Sending the absolute position makes the remote
// pointer oscillate around the center (jitter) and jump on large moves.
TEST(ServerSessionTest, ForwardsGrabbedMotionAsRelativeMove)
{
    Profiles profiles;
    std::string error;
    ASSERT_TRUE(profiles.init(&error)) << error;

    FakeGrabber grabber;

    struct Captured {
        WheelDelta relative;
        bool sawRelative = false;
        std::atomic<bool> done { false };
    } captured;

    ServerSessionOptions options = makeOptions(profiles);
    options.grabber = &grabber;
    ServerSession session(options, nullptr);
    ASSERT_TRUE(session.start(&error)) << error;

    FakeClient connectedClient(profiles.client, session.port(), {}, [&](FakeClient &fake) {
        sendClientInfo(fake);
        std::string message;
        if (!fake.readUntil(msg::kEnter, message, &error)) {
            ADD_FAILURE() << error;
            return;
        }
        if (!fake.readUntil(msg::kMouseRelMove, message, &error)) {
            ADD_FAILURE() << error;
            return;
        }
        EXPECT_TRUE(decodeMouseRelMove(message, captured.relative, &error)) << error;
        captured.sawRelative = true;
        fake.readUntil(msg::kLeave, message, &error);
        captured.done = true;
    });
    ASSERT_TRUE(connectedClient.start(&error)) << error;

    EXPECT_TRUE(waitFor([&]() { return session.isClientConnected(); }));
    EXPECT_TRUE(waitFor([&]() { return session.hasClientInfo(); }));
    ASSERT_TRUE(session.enterClient(10, 20, &error)) << error;

    deskmesh::InputEvent event;
    event.type = deskmesh::InputEvent::Type::PointerMotion;
    event.x = 500;
    event.y = 500;
    event.deltaX = 7;
    event.deltaY = -3;
    ASSERT_TRUE(session.forwardInput(event, &error)) << error;

    ASSERT_TRUE(session.leaveClient(&error)) << error;
    EXPECT_TRUE(waitFor([&]() { return captured.done.load(); }));
    EXPECT_TRUE(captured.sawRelative);
    EXPECT_EQ(captured.relative.dx, 7);
    EXPECT_EQ(captured.relative.dy, -3);
    session.stop();
}
