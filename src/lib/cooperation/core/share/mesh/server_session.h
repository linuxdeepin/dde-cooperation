// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "clipboard_codec.h"
#include "clipboard_stream.h"
#include "server_config.h"
#include "session.h"

#include <deskmesh/clipboard.h>
#include <deskmesh/input.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace coop {
namespace share {
namespace mesh {

struct ServerSessionOptions {
    std::string listenAddress = "0.0.0.0";
    // 0 selects an ephemeral port; port() reports the bound port.
    uint16_t port = kDefaultPort;
    std::string screenName = "server";
    std::string serverName = "dde-cooperation";

    TlsProfile tls;
    // Only encrypted sessions are supported; false fails start().
    bool cryptoEnabled = true;
    bool clipboardSharing = true;

    ServerConfig config;
    ScreenRect localRect;
    ScreenInfo localScreen;

    // Optional. Used for the lock-state mask in CINN; T9 also uses it for
    // grab/ungrab around screen edge switching.
    deskmesh::IInputGrabber *grabber = nullptr;
};

// Primary-screen side of protocol 1.6. Listens for one secondary at a time,
// performs TLS with fingerprint verification, forwards captured input to the
// active client and bridges clipboards. Edge detection is driven externally
// through enterClient()/leaveClient() (T9 wires the input capture callbacks).
class ServerSession : public Session {
public:
    ServerSession(ServerSessionOptions options, deskmesh::IClipboard *clipboard);
    ~ServerSession() override;

    // Binds, listens and starts the accept thread. Returns immediately; the
    // session state becomes Listening and then Connected once a client has
    // completed the handshake.
    bool start(std::string *error = nullptr);

    void stop() override;

    bool isListening() const;
    bool isClientConnected() const;
    bool isActive() const;
    bool hasClientInfo() const;
    std::string clientName() const;
    ScreenInfo clientScreenInfo() const;
    uint16_t port() const;

    // Enter/leave the remote screen. enterClient() sends CINN with the next
    // clipboard sequence and flushes clipboard data cached while inactive.
    bool enterClient(int x, int y, std::string *error = nullptr);
    bool leaveClient(std::string *error = nullptr);

    // Forward one captured local event while the remote screen is active.
    // Returns false when there is no active client or the frame cannot be
    // written; `error` is only set for the latter.
    bool forwardInput(const deskmesh::InputEvent &event, std::string *error = nullptr);

    bool sendClipboard(ClipboardId id, const ClipboardPayload &payload,
                       std::string *error = nullptr);
    bool sendLocalClipboard(std::string *error = nullptr);
    bool sendScreenSaver(bool activated, std::string *error = nullptr);

private:
    void acceptLoop();
    void clientLoop(const std::shared_ptr<TlsStream> &stream);
    void keepAliveLoop();
    void clipboardLoop();

    bool establishClient(const std::shared_ptr<TlsStream> &stream, std::string *error);
    bool handleMessage(std::string_view message, std::string *error);
    bool applyRemoteClipboard(std::string_view marshalled);
    bool readLocalClipboard(ClipboardPayload &payload, std::string *error);
    bool sendPayload(ClipboardId id, const ClipboardPayload &payload, std::string *error);
    bool sendMarshalled(const std::string &marshalled, std::string *error);

    bool send(std::string_view frame, std::string *error);
    void clientDisconnected(const std::string &error);
    void wakeAcceptor();
    bool failStart(const std::string &error, std::string *out);

    uint16_t currentMask() const;

    ServerSessionOptions options_;
    deskmesh::IClipboard *clipboard_ = nullptr;

    std::unique_ptr<asio::io_context> ioContext_;
    std::shared_ptr<asio::ssl::context> tlsContext_;
    std::unique_ptr<asio::ip::tcp::acceptor> acceptor_;
    asio::ip::address connectAddress_;
    uint16_t port_ = 0;

    std::atomic<bool> running_ { false };
    std::atomic<bool> listening_ { false };
    std::atomic<bool> clientConnected_ { false };
    std::atomic<bool> active_ { false };
    std::atomic<bool> clipboardSharing_ { true };
    std::atomic<bool> clipboardDirty_ { false };
    std::atomic<int64_t> lastReceiveMs_ { 0 };
    std::atomic<uint32_t> enterSequence_ { 0 };

    std::mutex stopMutex_;
    bool cleanedUp_ = false;
    std::thread acceptThread_;
    std::thread readerThread_;
    std::thread keepAliveThread_;
    std::thread clipboardThread_;

    mutable std::mutex clientMutex_;
    std::shared_ptr<TlsStream> clientStream_;
    std::shared_ptr<TlsStream> pendingStream_;
    std::string clientName_;
    ScreenInfo clientInfo_;
    bool clientInfoValid_ = false;
    uint32_t clientClipboardSequence_ = 0;

    std::mutex writeMutex_;
    std::mutex clipboardSendMutex_;

    std::mutex clipboardWaitMutex_;
    std::condition_variable clipboardWait_;
    std::mutex keepAliveWaitMutex_;
    std::condition_variable keepAliveWait_;

    mutable std::mutex dataMutex_;
    ClipboardAccumulator accumulator_;
    std::string pendingClipboard_;
    std::string lastSentClipboard_;
    std::string lastRemoteClipboard_;
};

} // namespace mesh
} // namespace share
} // namespace coop
