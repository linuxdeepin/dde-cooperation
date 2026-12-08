// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "clipboard_codec.h"
#include "clipboard_stream.h"
#include "session.h"

#include <deskmesh/clipboard.h>
#include <deskmesh/input.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace coop {
namespace share {
namespace mesh {

struct ClientSessionOptions {
    std::string serverHost;
    uint16_t port = kDefaultPort;
    std::string clientName = "dde-cooperation";

    TlsProfile tls;
    // Only encrypted sessions are supported. Setting this to false makes
    // start() fail instead of falling back to plaintext.
    bool cryptoEnabled = true;

    bool clipboardSharing = true;

    // Geometry reported to the server through DINF. width/height == 0 skips
    // the initial report until setScreenInfo() is called.
    ScreenInfo screenInfo;
};

// Secondary-screen side of protocol 1.6. Owns the TCP/TLS connection, the
// reader thread, keepalive and clipboard workers. Input and clipboard
// objects are borrowed; they may be nullptr for headless use.
class ClientSession : public Session {
public:
    ClientSession(ClientSessionOptions options, deskmesh::IInputInjector *injector,
                  deskmesh::IClipboard *clipboard);
    ~ClientSession() override;

    // Connects, performs TLS with fingerprint verification, exchanges the
    // protocol hello and starts the worker threads. Blocking; on failure the
    // session is Closed and `error` describes why.
    bool start(std::string *error = nullptr);

    void stop() override;

    // Publish `payload` as clipboard data (CCLP + DCLP stream).
    bool sendClipboard(ClipboardId id, const ClipboardPayload &payload,
                       std::string *error = nullptr);

    // Read the local deskmesh clipboard, marshal it and send it. Used by the
    // clipboard worker and exposed for tests.
    bool sendLocalClipboard(std::string *error = nullptr);

    // Report a new local screen geometry (DINF), e.g. after a resolution
    // change.
    bool sendScreenInfo(const ScreenInfo &info, std::string *error = nullptr);

    ScreenInfo screenInfo() const;
    uint32_t clipboardSequence() const;

    bool clipboardSharing() const;

private:
    void readLoop();
    void keepAliveLoop();
    void clipboardLoop();

    bool handleMessage(std::string_view message, std::string *error);
    bool applyRemoteClipboard(std::string_view marshalled);
    bool readLocalClipboard(ClipboardPayload &payload, std::string *error);
    bool sendPayload(ClipboardId id, const ClipboardPayload &payload, std::string *error);

    bool send(std::string_view frame, std::string *error);
    void failConnection(const std::string &error);
    bool failStart(const std::string &error, std::string *out);

    void injectKey(uint16_t keyId, bool pressed);
    void injectButton(uint8_t button, bool pressed);
    void releaseAllInput();
    void applyLockMask(uint16_t mask);

    ClientSessionOptions options_;
    deskmesh::IInputInjector *injector_ = nullptr;
    deskmesh::IClipboard *clipboard_ = nullptr;

    std::unique_ptr<asio::io_context> ioContext_;
    std::shared_ptr<asio::ssl::context> tlsContext_;
    std::shared_ptr<TlsStream> stream_;
    std::mutex writeMutex_;
    std::mutex clipboardSendMutex_;

    std::atomic<bool> running_ { false };
    std::atomic<bool> connected_ { false };
    std::atomic<bool> stopping_ { false };
    std::atomic<bool> clipboardDirty_ { false };
    std::atomic<bool> clipboardSharing_ { true };
    std::atomic<uint32_t> clipboardSequence_ { 0 };
    std::atomic<uint32_t> remoteClipboardSequence_ { 0 };
    std::atomic<int64_t> lastReceiveMs_ { 0 };

    std::mutex stopMutex_;
    bool cleanedUp_ = false;
    std::thread readerThread_;
    std::thread keepAliveThread_;
    std::thread clipboardThread_;

    std::mutex clipboardWaitMutex_;
    std::condition_variable clipboardWait_;
    std::mutex keepAliveWaitMutex_;
    std::condition_variable keepAliveWait_;

    mutable std::mutex dataMutex_;
    ScreenInfo screenInfo_;
    ClipboardAccumulator accumulator_;
    std::string lastSentClipboard_;
    std::string lastRemoteClipboard_;

    std::mutex inputMutex_;
    std::set<uint32_t> pressedKeys_;
    std::set<int> pressedButtons_;
    int lastPointerX_ = 0;
    int lastPointerY_ = 0;
};

} // namespace mesh
} // namespace share
} // namespace coop
