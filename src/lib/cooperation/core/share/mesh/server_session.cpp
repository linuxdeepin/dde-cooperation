// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "server_session.h"

#include "edge_switch.h"
#include "keymap.h"

#include <deskmesh/log.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <utility>

#ifdef _WIN32
#    include <winsock2.h>
#else
#    include <sys/socket.h>
#endif

namespace coop {
namespace share {
namespace mesh {

namespace {

using Clock = std::chrono::steady_clock;

int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
                   Clock::now().time_since_epoch())
            .count();
}

bool fail(std::string *error, std::string message)
{
    if (error)
        *error = std::move(message);
    return false;
}

void logWarning(const std::string &message)
{
    deskmesh::logMessage(deskmesh::LogLevel::Warning, "cooperation server: " + message);
}

bool hasMime(const std::vector<std::string> &mimes, const char *name)
{
    return std::find(mimes.begin(), mimes.end(), name) != mimes.end();
}

std::string normalizeNewlines(std::string text)
{
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            result.push_back('\n');
            if (i + 1 < text.size() && text[i + 1] == '\n')
                ++i;
        } else {
            result.push_back(text[i]);
        }
    }
    return result;
}

int16_t clamp16(int value)
{
    return static_cast<int16_t>(std::clamp(value, -32768, 32767));
}

int16_t wheelDelta(int detents)
{
    return clamp16(detents * 120);
}

uint16_t lockMaskFor(const deskmesh::LockState &state)
{
    uint16_t mask = 0;
    if (state.capsLock)
        mask |= kModifierCapsLock;
    if (state.numLock)
        mask |= kModifierNumLock;
    if (state.scrollLock)
        mask |= kModifierScrollLock;
    return mask;
}

uint16_t modifierMaskFor(uint32_t modifiers, const deskmesh::LockState &state)
{
    uint16_t mask = static_cast<uint16_t>(
            modifiers & (kModifierShift | kModifierControl | kModifierAlt | kModifierMeta
                         | kModifierSuper | kModifierAltGr));
    return static_cast<uint16_t>(mask | lockMaskFor(state));
}

void wakeAndClose(const std::shared_ptr<TlsStream> &stream)
{
    if (!stream)
        return;
    const int fd = stream->next_layer().fd();
    if (fd >= 0) {
#ifdef _WIN32
        ::shutdown(static_cast<SOCKET>(fd), SD_BOTH);
#else
        ::shutdown(fd, SHUT_RDWR);
#endif
    }
    asio::error_code ec;
    stream->next_layer().close(ec);
}

} // namespace

ServerSession::ServerSession(ServerSessionOptions options, deskmesh::IClipboard *clipboard)
    : options_(std::move(options)), clipboard_(clipboard)
{
    clipboardSharing_ = options_.clipboardSharing;
}

ServerSession::~ServerSession()
{
    stop();
}

bool ServerSession::failStart(const std::string &error, std::string *out)
{
    running_ = false;
    listening_ = false;
    if (acceptor_) {
        asio::error_code ec;
        acceptor_->close(ec);
    }
    if (clipboard_)
        clipboard_->setCallback(nullptr);
    setState(SessionState::Closed, error);
    if (out)
        *out = error;
    return false;
}

bool ServerSession::start(std::string *error)
{
    if (state() != SessionState::Idle)
        return fail(error, "session has already been started");

    std::string failure;
    if (!requireEncryption(options_.cryptoEnabled, &failure))
        return failStart(failure, error);

    if (options_.tls.certificate.empty()) {
        if (options_.tls.profileDir.empty())
            return failStart("TLS profile is not configured", error);
        if (!prepareTlsProfile(options_.tls.profileDir, options_.tls, &failure))
            return failStart(failure, error);
    }

    tlsContext_ = createTlsContext(true, options_.tls, &failure);
    if (!tlsContext_)
        return failStart(failure, error);

    ioContext_ = std::make_unique<asio::io_context>();
    acceptor_ = std::make_unique<asio::ip::tcp::acceptor>(*ioContext_);
    asio::error_code ec;
    const std::string address =
            options_.listenAddress.empty() ? std::string("0.0.0.0")
                                           : options_.listenAddress;
    const asio::ip::address bindAddress = asio::ip::address::from_string(address, ec);
    if (ec)
        return failStart("invalid listen address: " + address, error);
    if (!acceptor_->open(bindAddress.is_v4() ? asio::ip::tcp::v4() : asio::ip::tcp::v6(),
                         ec)) {
        return failStart("cannot open listener: " + ec.message(), error);
    }
    if (!acceptor_->bind(asio::ip::tcp::endpoint(bindAddress, options_.port), ec))
        return failStart("cannot bind listener: " + ec.message(), error);
    if (!acceptor_->listen(16, ec))
        return failStart("cannot listen: " + ec.message(), error);

    port_ = acceptor_->local_endpoint(ec).port();
    if (ec)
        return failStart("cannot query listener port: " + ec.message(), error);
    const std::string bindText = bindAddress.to_string();
    connectAddress_ = (bindText == "0.0.0.0")
            ? asio::ip::address::from_string("127.0.0.1")
            : ((bindText == "::") ? asio::ip::address::from_string("::1") : bindAddress);

    if (clipboard_) {
        const deskmesh::Status status = clipboard_->start();
        if (!status) {
            logWarning("clipboard unavailable: " + status.message);
        } else {
            clipboard_->setCallback([this]() {
                clipboardDirty_ = true;
                clipboardWait_.notify_one();
            });
        }
    }

    running_ = true;
    listening_ = true;
    try {
        acceptThread_ = std::thread(&ServerSession::acceptLoop, this);
        keepAliveThread_ = std::thread(&ServerSession::keepAliveLoop, this);
        clipboardThread_ = std::thread(&ServerSession::clipboardLoop, this);
    } catch (const std::exception &ex) {
        stop();
        if (error)
            *error = std::string("cannot start session thread: ") + ex.what();
        return false;
    }

    setState(SessionState::Listening);
    return true;
}

void ServerSession::stop()
{
    std::unique_lock<std::mutex> lock(stopMutex_);
    running_ = false;
    listening_ = false;
    active_ = false;
    clipboardWait_.notify_all();
    keepAliveWait_.notify_all();

    std::shared_ptr<TlsStream> client;
    std::shared_ptr<TlsStream> pending;
    {
        std::lock_guard<std::mutex> clientLock(clientMutex_);
        client = clientStream_;
        clientStream_.reset();
        pending = pendingStream_;
        pendingStream_.reset();
        clientConnected_ = false;
        clientName_.clear();
        clientInfoValid_ = false;
    }
    wakeAndClose(client);
    wakeAndClose(pending);
    wakeAcceptor();
    lock.unlock();

    auto joinThread = [](std::thread &thread) {
        if (thread.joinable() && thread.get_id() != std::this_thread::get_id())
            thread.join();
    };
    joinThread(acceptThread_);
    joinThread(readerThread_);
    joinThread(keepAliveThread_);
    joinThread(clipboardThread_);

    lock.lock();
    if (!cleanedUp_) {
        cleanedUp_ = true;
        if (clipboard_) {
            clipboard_->setCallback(nullptr);
            clipboard_->stop();
        }
        if (acceptor_) {
            asio::error_code ec;
            acceptor_->close(ec);
        }
        acceptor_.reset();
        tlsContext_.reset();
        ioContext_.reset();
    }
    {
        std::lock_guard<std::mutex> clientLock(clientMutex_);
        clientConnected_ = false;
        active_ = false;
    }
    const std::string previousError = lastError();
    const SessionState current = state();
    lock.unlock();

    if (current != SessionState::Closed)
        reportClosed(previousError.empty() ? "session stopped" : previousError);
}

bool ServerSession::isListening() const
{
    return listening_;
}

bool ServerSession::isClientConnected() const
{
    return clientConnected_;
}

bool ServerSession::isActive() const
{
    return active_ && clientConnected_;
}

bool ServerSession::hasClientInfo() const
{
    std::lock_guard<std::mutex> lock(clientMutex_);
    return clientInfoValid_;
}

std::string ServerSession::clientName() const
{
    std::lock_guard<std::mutex> lock(clientMutex_);
    return clientName_;
}

ScreenInfo ServerSession::clientScreenInfo() const
{
    std::lock_guard<std::mutex> lock(clientMutex_);
    return clientInfo_;
}

uint16_t ServerSession::port() const
{
    return port_;
}

bool ServerSession::send(std::string_view frame, std::string *error)
{
    if (!clientConnected_)
        return fail(error, "client is not connected");
    std::shared_ptr<TlsStream> stream;
    {
        std::lock_guard<std::mutex> lock(clientMutex_);
        stream = clientStream_;
    }
    if (!stream)
        return fail(error, "client stream is unavailable");
    return writeAll(*stream, frame, writeMutex_, error);
}

uint16_t ServerSession::currentMask() const
{
    if (!options_.grabber)
        return 0;
    return entryMask(options_.config, options_.screenName, options_.grabber->lockState());
}

void ServerSession::clientDisconnected(const std::string &error)
{
    if (!clientConnected_.exchange(false)) {
        active_ = false;
        return;
    }
    active_ = false;

    std::shared_ptr<TlsStream> stream;
    {
        std::lock_guard<std::mutex> lock(clientMutex_);
        stream = clientStream_;
        clientStream_.reset();
        clientName_.clear();
        clientInfoValid_ = false;
    }
    wakeAndClose(stream);

    if (running_)
        setState(SessionState::Listening, "client disconnected: " + error);
}

void ServerSession::acceptLoop()
{
    while (running_) {
        if (!clientConnected_ && readerThread_.joinable()
            && readerThread_.get_id() != std::this_thread::get_id())
            readerThread_.join();

        auto stream = std::make_shared<TlsStream>(*ioContext_, *tlsContext_);
        asio::error_code ec;
        if (!acceptor_->accept(stream->next_layer(), ec)) {
            if (!running_)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        if (!running_) {
            wakeAndClose(stream);
            break;
        }
        if (clientConnected_) {
            // Single secondary: refuse an additional connection.
            wakeAndClose(stream);
            continue;
        }

        {
            std::lock_guard<std::mutex> lock(clientMutex_);
            pendingStream_ = stream;
        }
        std::string error;
        if (!establishClient(stream, &error)) {
            {
                std::lock_guard<std::mutex> lock(clientMutex_);
                if (pendingStream_ == stream)
                    pendingStream_.reset();
            }
            wakeAndClose(stream);
            if (running_) {
                // The peer's reachability probe opens the port and aborts
                // without TLS, so a reset here is routine and not actionable.
                deskmesh::logMessage(deskmesh::LogLevel::Info,
                                     "cooperation server: rejected client: " + error);
            }
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(clientMutex_);
            pendingStream_.reset();
        }

        try {
            readerThread_ = std::thread(&ServerSession::clientLoop, this, stream);
        } catch (const std::exception &ex) {
            clientDisconnected(std::string("cannot start client reader: ") + ex.what());
        }
    }
    listening_ = false;
}

bool ServerSession::establishClient(const std::shared_ptr<TlsStream> &stream,
                                    std::string *error)
{
    asio::error_code ec;
    stream->handshake(asio::ssl::stream_base::server, ec);
    if (ec)
        return fail(error, "TLS handshake failed: " + ec.message());

    std::string fingerprintLog;
    if (!verifyPeerFingerprint(stream->native_handle(), options_.tls.trustedClients,
                               &fingerprintLog, error)) {
        return false;
    }
    if (!fingerprintLog.empty())
        deskmesh::logMessage(deskmesh::LogLevel::Info, fingerprintLog);

    Hello hello;
    const std::string helloFrame = encodeHello(hello);
    if (!writeAll(*stream, helloFrame, writeMutex_, error))
        return false;

    HelloBack helloBack;
    if (!readHelloBack(*stream, helloBack, error))
        return false;
    if (helloBack.major < kProtocolMajorVersion
        || (helloBack.major == kProtocolMajorVersion
            && helloBack.minor < kProtocolMinorVersion)) {
        const std::string reject = encodeVersionError({ kProtocolMajorVersion,
                                                        kProtocolMinorVersion });
        std::string ignored;
        writeAll(*stream, reject, writeMutex_, &ignored);
        return fail(error, "incompatible client protocol "
                                   + std::to_string(helloBack.major) + "."
                                   + std::to_string(helloBack.minor) + "; "
                                   + protocolVersionTag() + " is required");
    }

    {
        std::lock_guard<std::mutex> lock(clientMutex_);
        clientStream_ = stream;
        clientName_ = helloBack.name;
        clientInfo_ = ScreenInfo();
        clientInfoValid_ = false;
        clientClipboardSequence_ = 0;
    }
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        accumulator_.reset();
    }

    if (!writeAll(*stream, encodeSimpleMessage(msg::kQueryInfo), writeMutex_, error))
        return false;

    const std::vector<uint32_t> options {
        0x434C5053u, // "CLPS"
        clipboardSharing_ ? 1u : 0u,
    };
    if (!writeAll(*stream, encodeSetOptions(options), writeMutex_, error))
        return false;

    if (!running_)
        return fail(error, "session stopped during the handshake");

    lastReceiveMs_ = nowMs();
    active_ = false;
    clientConnected_ = true;
    setState(SessionState::Connected);
    return true;
}

void ServerSession::clientLoop(const std::shared_ptr<TlsStream> &stream)
{
    while (running_ && clientConnected_) {
        std::string message;
        std::string error;
        if (!readMessage(*stream, message, &error)) {
            if (clientConnected_)
                clientDisconnected(error);
            break;
        }
        lastReceiveMs_ = nowMs();

        if (!handleMessage(message, &error)) {
            if (clientConnected_)
                clientDisconnected(error);
            break;
        }
    }
}

void ServerSession::keepAliveLoop()
{
    const auto interval = std::chrono::milliseconds(
            static_cast<int>(kKeepAliveRate * 1000.0));
    const auto deadline = std::chrono::milliseconds(
            static_cast<int>(kKeepAliveRate * kKeepAlivesUntilDeath * 1000.0));

    while (running_) {
        std::unique_lock<std::mutex> lock(keepAliveWaitMutex_);
        if (keepAliveWait_.wait_for(lock, interval, [this]() { return !running_; }))
            break;
        lock.unlock();
        if (!running_)
            break;
        if (!clientConnected_)
            continue;

        const int64_t last = lastReceiveMs_;
        if (last > 0 && nowMs() - last > deadline.count()) {
            clientDisconnected("client is not responding");
            continue;
        }

        std::string error;
        if (!send(encodeSimpleMessage(msg::kKeepAlive), &error))
            clientDisconnected(error);
    }
}

void ServerSession::clipboardLoop()
{
    while (running_) {
        std::unique_lock<std::mutex> lock(clipboardWaitMutex_);
        clipboardWait_.wait_for(lock, std::chrono::milliseconds(250), [this]() {
            return !running_ || clipboardDirty_.load();
        });
        if (!running_)
            break;
        if (!clipboardDirty_.exchange(false))
            continue;
        lock.unlock();

        if (!clipboardSharing_ || !clipboard_)
            continue;

        std::string error;
        if (!sendLocalClipboard(&error) && !error.empty())
            logWarning(error);
    }
}

bool ServerSession::enterClient(int x, int y, std::string *error)
{
    if (!clientConnected_)
        return fail(error, "client is not connected");
    bool infoValid = false;
    {
        std::lock_guard<std::mutex> lock(clientMutex_);
        infoValid = clientInfoValid_;
    }
    if (!infoValid)
        logWarning("client screen info is not available; entering anyway");

    EnterInfo info;
    info.x = clamp16(x);
    info.y = clamp16(y);
    info.sequence = ++enterSequence_;
    info.mask = currentMask();
    if (!send(encodeEnter(info), error))
        return false;

    active_ = true;

    std::string pending;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        pending = pendingClipboard_;
        pendingClipboard_.clear();
    }
    if (!pending.empty() && !sendMarshalled(pending, error))
        return false;
    return true;
}

bool ServerSession::leaveClient(std::string *error)
{
    if (!active_)
        return true;
    active_ = false;
    return send(encodeSimpleMessage(msg::kLeave), error);
}

bool ServerSession::forwardInput(const deskmesh::InputEvent &event, std::string *error)
{
    if (!clientConnected_ || !active_)
        return false;

    const uint16_t mask = modifierMaskFor(event.modifiers, event.lockState);
    std::string frame;

    switch (event.type) {
    case deskmesh::InputEvent::Type::KeyPress: {
        const uint16_t key = static_cast<uint16_t>(keysymToKeyId(event.keysym));
        if (key == 0) {
            logWarning("cannot map keysym " + std::to_string(event.keysym));
            return false;
        }
        if (event.isRepeat) {
            KeyRepeatInfo info;
            info.key = key;
            info.mask = mask;
            info.count = 1;
            info.button = key;
            frame = encodeKeyRepeat(info);
        } else {
            KeyInfo info;
            info.key = key;
            info.mask = mask;
            info.button = key;
            frame = encodeKeyDown(info);
        }
        break;
    }
    case deskmesh::InputEvent::Type::KeyRelease: {
        const uint16_t key = static_cast<uint16_t>(keysymToKeyId(event.keysym));
        if (key == 0)
            return false;
        KeyInfo info;
        info.key = key;
        info.mask = mask;
        info.button = key;
        frame = encodeKeyUp(info);
        break;
    }
    case deskmesh::InputEvent::Type::ButtonPress:
    case deskmesh::InputEvent::Type::ButtonRelease: {
        if (event.button <= 0 || event.button > 255) {
            logWarning("invalid mouse button " + std::to_string(event.button));
            return false;
        }
        frame = encodeMouseButton(
                event.type == deskmesh::InputEvent::Type::ButtonPress
                        ? msg::kMouseDown
                        : msg::kMouseUp,
                static_cast<uint8_t>(event.button));
        break;
    }
    case deskmesh::InputEvent::Type::PointerMotion: {
        // While the local pointer is grabbed the capture recenters it after
        // every move, so its absolute x/y oscillates around the center and
        // must not be used as the remote cursor position (see
        // IInputGrabber). The deltas are the real pointer movement.
        const bool grabbed = options_.grabber && options_.grabber->isGrabbed();
        if (options_.config.relativeMouseMoves || grabbed) {
            WheelDelta delta;
            delta.dx = clamp16(event.deltaX);
            delta.dy = clamp16(event.deltaY);
            frame = encodeMouseRelMove(delta);
        } else {
            ScreenInfo info;
            {
                std::lock_guard<std::mutex> lock(clientMutex_);
                info = clientInfo_;
            }
            Position position;
            position.x = clamp16(event.x - info.x);
            position.y = clamp16(event.y - info.y);
            frame = encodeMouseMove(position);
        }
        break;
    }
    case deskmesh::InputEvent::Type::Wheel: {
        WheelDelta delta;
        delta.dx = wheelDelta(event.deltaX);
        delta.dy = wheelDelta(event.deltaY);
        frame = encodeMouseWheel(delta);
        break;
    }
    case deskmesh::InputEvent::Type::ScreenEdge:
        return false;
    }

    if (frame.empty())
        return false;
    return send(frame, error);
}

bool ServerSession::readLocalClipboard(ClipboardPayload &payload, std::string *error)
{
    if (!clipboard_)
        return fail(error, "clipboard is unavailable");

    const std::vector<std::string> mimes = clipboard_->mimeTypes();
    bool found = false;

    const char *textMime = hasMime(mimes, "text/plain;charset=utf-8")
            ? "text/plain;charset=utf-8"
            : (hasMime(mimes, "text/plain") ? "text/plain" : nullptr);
    if (textMime) {
        const std::vector<uint8_t> data = clipboard_->read(textMime);
        payload.hasText = true;
        payload.text = normalizeNewlines(std::string(data.begin(), data.end()));
        found = true;
    }

    if (hasMime(mimes, "text/html")) {
        const std::vector<uint8_t> data = clipboard_->read("text/html");
        payload.hasHtml = true;
        payload.html = std::string(data.begin(), data.end());
        found = true;
    }

    {
        std::string dib;
        std::string conversionError;
        if (readPlatformBitmap(*clipboard_, mimes, dib, &conversionError)) {
            payload.hasBitmap = true;
            payload.bitmap = std::move(dib);
            found = true;
        } else if (!conversionError.empty()) {
            logWarning("cannot convert local clipboard image: " + conversionError);
        }
    }

    if (!found)
        return fail(error, "clipboard has no supported formats");
    return true;
}

bool ServerSession::applyRemoteClipboard(std::string_view marshalled)
{
    ClipboardPayload payload;
    std::string error;
    if (!unmarshalClipboard(marshalled, payload, &error)) {
        logWarning("invalid remote clipboard: " + error);
        return false;
    }
    if (!clipboard_ || !clipboardSharing_)
        return true;

    deskmesh::Status status;
    if (payload.hasText) {
        status = clipboard_->write("text/plain;charset=utf-8",
                                   std::vector<uint8_t>(payload.text.begin(),
                                                        payload.text.end()));
    } else if (payload.hasHtml) {
        status = clipboard_->write("text/html",
                                   std::vector<uint8_t>(payload.html.begin(),
                                                        payload.html.end()));
    } else if (payload.hasBitmap) {
        std::string conversionError;
        status = writePlatformBitmap(*clipboard_, payload.bitmap, &conversionError);
        if (!status && !conversionError.empty())
            status = deskmesh::Status(status.code, conversionError);
    } else {
        return true;
    }

    if (!status) {
        logWarning("cannot write local clipboard: " + status.message);
        return false;
    }

    std::lock_guard<std::mutex> lock(dataMutex_);
    lastRemoteClipboard_ = std::string(marshalled);
    return true;
}

bool ServerSession::sendMarshalled(const std::string &marshalled, std::string *error)
{
    if (marshalled.size() > kMaxClipboardSize)
        return fail(error, "clipboard data exceeds the maximum size");

    std::lock_guard<std::mutex> lock(clipboardSendMutex_);

    ClipboardAnnounce announce;
    announce.id = static_cast<uint8_t>(ClipboardId::Clipboard);
    announce.sequence = 0; // the legacy server always sends zero
    if (!send(encodeClipboardAnnounce(announce), error))
        return false;

    for (const ClipboardPacket &packet :
         chunkClipboardData(marshalled, ClipboardId::Clipboard, 0)) {
        if (!send(encodeClipboardData(packet), error))
            return false;
    }

    std::lock_guard<std::mutex> dataLock(dataMutex_);
    lastSentClipboard_ = marshalled;
    return true;
}

bool ServerSession::sendPayload(ClipboardId id, const ClipboardPayload &payload,
                                std::string *error)
{
    if (id != ClipboardId::Clipboard && id != ClipboardId::Selection)
        return fail(error, "invalid clipboard id");
    if (!payload.hasText && !payload.hasHtml && !payload.hasBitmap)
        return fail(error, "clipboard payload is empty");

    const std::string marshalled = marshalClipboard(payload);
    // Mirror the clipboard for as long as the client is connected. Pointer
    // activity (active_) only gates input forwarding: keeping it here cached
    // Linux copies until the pointer entered the peer screen.
    if (!clientConnected_) {
        std::lock_guard<std::mutex> lock(dataMutex_);
        pendingClipboard_ = marshalled;
        return true;
    }
    return sendMarshalled(marshalled, error);
}

bool ServerSession::sendClipboard(ClipboardId id, const ClipboardPayload &payload,
                                  std::string *error)
{
    return sendPayload(id, payload, error);
}

bool ServerSession::sendLocalClipboard(std::string *error)
{
    if (!clipboardSharing_)
        return fail(error, "clipboard sharing is disabled");
    if (!clipboard_)
        return fail(error, "clipboard is unavailable");

    ClipboardPayload payload;
    if (!readLocalClipboard(payload, error))
        return false;

    const std::string marshalled = marshalClipboard(payload);
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (!lastSentClipboard_.empty() && lastSentClipboard_ == marshalled)
            return true;
    }
    // Mirror while the client is connected; active_ only gates input.
    if (!clientConnected_) {
        std::lock_guard<std::mutex> lock(dataMutex_);
        pendingClipboard_ = marshalled;
        return true;
    }
    return sendMarshalled(marshalled, error);
}

bool ServerSession::sendScreenSaver(bool activated, std::string *error)
{
    return send(encodeScreenSaver(activated ? 1 : 0), error);
}

bool ServerSession::handleMessage(std::string_view message, std::string *error)
{
    if (message.size() < 4)
        return fail(error, "message is too short");
    const std::string_view code = message.substr(0, 4);

    if (code == msg::kNoop || code == msg::kInfoAck || code == msg::kResetOptions
        || code == msg::kLeave || code == msg::kEnter)
        return true;

    if (code == msg::kClose)
        return fail(error, "client closed the connection");

    if (code == msg::kKeepAlive) {
        // lastReceiveMs_ was refreshed by the read loop; never echo, or both
        // peers keep answering each other's keepalives in a tight loop.
        return true;
    }

    if (code == msg::kInfo) {
        ScreenInfo info;
        if (!decodeScreenInfo(message, info, error))
            return false;
        {
            std::lock_guard<std::mutex> lock(clientMutex_);
            clientInfo_ = info;
            clientInfoValid_ = true;
        }
        deskmesh::logMessage(deskmesh::LogLevel::Debug,
                             "cooperation server: client screen info: "
                                 + std::to_string(info.w) + "x"
                                 + std::to_string(info.h) + " at "
                                 + std::to_string(info.x) + "," + std::to_string(info.y));
        return send(encodeSimpleMessage(msg::kInfoAck), error);
    }

    if (code == msg::kClipboardAnnounce) {
        ClipboardAnnounce announce;
        if (!decodeClipboardAnnounce(message, announce, error))
            return false;
        if (announce.id >= 2)
            return fail(error, "invalid clipboard id");
        std::lock_guard<std::mutex> lock(clientMutex_);
        clientClipboardSequence_ = announce.sequence;
        return true;
    }

    if (code == msg::kClipboardData) {
        ClipboardPacket packet;
        if (!decodeClipboardData(message, packet, error))
            return false;

        std::string completed;
        bool finished = false;
        {
            std::lock_guard<std::mutex> lock(dataMutex_);
            if (!accumulator_.feed(packet, &completed, &finished, error)) {
                accumulator_.reset();
                return false;
            }
        }
        if (finished) {
            applyRemoteClipboard(completed);
            std::lock_guard<std::mutex> lock(dataMutex_);
            accumulator_.reset();
        }
        return true;
    }

    if (code == msg::kScreenSaver) {
        uint8_t state = 0;
        return decodeScreenSaver(message, state, error);
    }

    if (code == msg::kSetOptions) {
        std::vector<uint32_t> options;
        return decodeSetOptions(message, options, error);
    }

    if (code == msg::kFileTransfer) {
        FileTransferPacket packet;
        return decodeFileTransfer(message, packet, error);
    }

    if (code == msg::kDragInfo) {
        DragInfoPacket packet;
        return decodeDragInfo(message, packet, error);
    }

    if (code == msg::kQueryInfo) {
        ScreenInfo info;
        {
            std::lock_guard<std::mutex> lock(dataMutex_);
            info = options_.localScreen;
        }
        return send(encodeScreenInfo(info), error);
    }

    if (code == msg::kIncompatible) {
        VersionError version;
        if (!decodeVersionError(message, version, error))
            return false;
        return fail(error, "client rejected protocol " + std::to_string(version.major) + "."
                                 + std::to_string(version.minor));
    }

    if (code == msg::kBad || code == msg::kUnknown || code == msg::kBusy)
        return fail(error, "client rejected the connection: " + std::string(code));

    // Input messages are primary->secondary only; validate and discard.
    if (code == msg::kKeyDown) {
        KeyInfo info;
        return decodeKeyDown(message, info, error);
    }
    if (code == msg::kKeyUp) {
        KeyInfo info;
        return decodeKeyUp(message, info, error);
    }
    if (code == msg::kKeyRepeat) {
        KeyRepeatInfo info;
        return decodeKeyRepeat(message, info, error);
    }
    if (code == msg::kMouseDown || code == msg::kMouseUp) {
        uint8_t button = 0;
        return decodeMouseButton(code, message, button, error);
    }
    if (code == msg::kMouseMove) {
        Position position;
        return decodeMouseMove(message, position, error);
    }
    if (code == msg::kMouseRelMove) {
        WheelDelta delta;
        return decodeMouseRelMove(message, delta, error);
    }
    if (code == msg::kMouseWheel) {
        WheelDelta delta;
        return decodeMouseWheel(message, delta, error);
    }

    return fail(error, "unsupported message: " + std::string(code));
}

void ServerSession::wakeAcceptor()
{
    if (!acceptor_ || !acceptor_->is_open())
        return;

    asio::io_context context;
    asio::ip::tcp::socket socket(context);
    asio::error_code ec;
    if (!socket.open(connectAddress_.is_v4() ? asio::ip::tcp::v4()
                                             : asio::ip::tcp::v6(),
                     asio::socket_type::stream, ec))
        return;
    socket.connect(asio::ip::tcp::endpoint(connectAddress_, port_), ec);
    socket.close(ec);
}

} // namespace mesh
} // namespace share
} // namespace coop
