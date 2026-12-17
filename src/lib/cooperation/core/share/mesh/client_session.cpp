// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "client_session.h"

#include "clipboard_stream.h"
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
    deskmesh::logMessage(deskmesh::LogLevel::Warning, "cooperation client: " + message);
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

bool hasMime(const std::vector<std::string> &mimes, const char *name)
{
    return std::find(mimes.begin(), mimes.end(), name) != mimes.end();
}

int wheelDetents(int value)
{
    if (value == 0)
        return 0;
    const int detents = value / 120;
    if (detents != 0)
        return detents;
    return value > 0 ? 1 : -1;
}

// Closing an fd does not reliably wake another thread blocked in poll();
// shut the socket down first so a blocked reader observes EOF immediately.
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

ClientSession::ClientSession(ClientSessionOptions options, deskmesh::IInputInjector *injector,
                             deskmesh::IClipboard *clipboard)
    : options_(std::move(options)), injector_(injector), clipboard_(clipboard)
{
    clipboardSharing_ = options_.clipboardSharing;
}

ClientSession::~ClientSession()
{
    stop();
}

bool ClientSession::failStart(const std::string &error, std::string *out)
{
    running_ = false;
    connected_ = false;
    wakeAndClose(stream_);
    if (clipboard_)
        clipboard_->setCallback(nullptr);
    setState(SessionState::Closed, error);
    if (out)
        *out = error;
    return false;
}

bool ClientSession::start(std::string *error)
{
    if (state() != SessionState::Idle)
        return fail(error, "session has already been started");
    if (options_.serverHost.empty())
        return failStart("server address is empty", error);
    if (options_.clientName.empty())
        return failStart("client name is empty", error);
    if (!validHelloName(options_.clientName))
        return failStart("client name is too long", error);

    std::string failure;
    if (!requireEncryption(options_.cryptoEnabled, &failure))
        return failStart(failure, error);

    if (options_.tls.certificate.empty()) {
        if (options_.tls.profileDir.empty())
            return failStart("TLS profile is not configured", error);
        if (!prepareTlsProfile(options_.tls.profileDir, options_.tls, &failure))
            return failStart(failure, error);
    }

    tlsContext_ = createTlsContext(false, options_.tls, &failure);
    if (!tlsContext_)
        return failStart(failure, error);

    ioContext_ = std::make_unique<asio::io_context>();
    stream_ = std::make_shared<TlsStream>(*ioContext_, *tlsContext_);

    setState(SessionState::Connecting);
    asio::error_code ec;
    asio::ip::tcp::resolver resolver(*ioContext_);
    const auto results = resolver.resolve(
            asio::ip::tcp::resolver::query(options_.serverHost,
                                           std::to_string(options_.port)),
            ec);
    if (ec)
        return failStart("cannot resolve server address: " + ec.message(), error);
    if (results.begin() == results.end())
        return failStart("server address did not resolve", error);

    const asio::ip::tcp::endpoint endpoint = results.begin()->get_endpoint();
    if (!stream_->next_layer().open(
                endpoint.address().is_ipv4() ? asio::ip::tcp::v4() : asio::ip::tcp::v6(),
                asio::socket_type::stream, ec)) {
        return failStart("cannot open socket: " + ec.message(), error);
    }
    if (!stream_->next_layer().connect(endpoint, ec))
        return failStart("cannot connect to server: " + ec.message(), error);

    setState(SessionState::Handshaking);
    stream_->handshake(asio::ssl::stream_base::client, ec);
    if (ec)
        return failStart("TLS handshake failed: " + ec.message(), error);

    std::string fingerprintLog;
    if (!verifyPeerFingerprint(stream_->native_handle(), options_.tls.trustedServers,
                               &fingerprintLog, &failure)) {
        return failStart(failure, error);
    }
    if (!fingerprintLog.empty())
        deskmesh::logMessage(deskmesh::LogLevel::Info, fingerprintLog);

    Hello hello;
    if (!readHello(*stream_, hello, &failure))
        return failStart("invalid server hello: " + failure, error);
    if (hello.major < kProtocolMajorVersion
        || (hello.major == kProtocolMajorVersion && hello.minor < kProtocolMinorVersion)) {
        return failStart("incompatible server protocol " + std::to_string(hello.major) + "."
                                 + std::to_string(hello.minor) + "; "
                                 + protocolVersionTag() + " is required",
                         error);
    }

    HelloBack helloBack;
    helloBack.major = kProtocolMajorVersion;
    helloBack.minor = kProtocolMinorVersion;
    helloBack.name = options_.clientName;
    const std::string helloBackFrame = encodeHelloBack(helloBack);
    if (helloBackFrame.empty())
        return failStart("cannot encode hello", error);
    if (!writeAll(*stream_, helloBackFrame, writeMutex_, &failure))
        return failStart(failure, error);

    connected_ = true;
    lastReceiveMs_ = nowMs();

    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        screenInfo_ = options_.screenInfo;
    }
    if (options_.screenInfo.w <= 0 || options_.screenInfo.h <= 0) {
        logWarning("local screen size is unavailable; the server cannot map the"
                   " remote pointer until the layout provides one");
    }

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
    try {
        readerThread_ = std::thread(&ClientSession::readLoop, this);
        keepAliveThread_ = std::thread(&ClientSession::keepAliveLoop, this);
        clipboardThread_ = std::thread(&ClientSession::clipboardLoop, this);
    } catch (const std::exception &ex) {
        return failStart(std::string("cannot start session thread: ") + ex.what(), error);
    }

    // The peer may already have closed while the threads were starting.
    if (!connected_) {
        if (error)
            *error = lastError();
        return false;
    }
    setState(SessionState::Connected);
    return true;
}

void ClientSession::stop()
{
    std::unique_lock<std::mutex> lock(stopMutex_);
    stopping_ = true;
    running_ = false;
    connected_ = false;
    clipboardWait_.notify_all();
    keepAliveWait_.notify_all();
    wakeAndClose(stream_);
    lock.unlock();

    auto joinThread = [](std::thread &thread) {
        if (thread.joinable() && thread.get_id() != std::this_thread::get_id())
            thread.join();
    };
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
        stream_.reset();
        tlsContext_.reset();
        ioContext_.reset();
    }
    const std::string previousError = lastError();
    const SessionState current = state();
    lock.unlock();

    if (current != SessionState::Closed)
        reportClosed(previousError.empty() ? "session stopped" : previousError);
}

bool ClientSession::send(std::string_view frame, std::string *error)
{
    if (!connected_)
        return fail(error, "session is not connected");
    const auto stream = stream_;
    if (!stream)
        return fail(error, "session stream is unavailable");
    return writeAll(*stream, frame, writeMutex_, error);
}

void ClientSession::failConnection(const std::string &error)
{
    running_ = false;
    connected_ = false;
    wakeAndClose(stream_);
    clipboardWait_.notify_all();
    keepAliveWait_.notify_all();
    reportClosed(error);
}

void ClientSession::readLoop()
{
    const auto stream = stream_;
    if (!stream)
        return;

    while (running_) {
        std::string message;
        std::string error;
        if (!readMessage(*stream, message, &error)) {
            if (running_)
                failConnection(error);
            break;
        }
        lastReceiveMs_ = nowMs();

        if (!handleMessage(message, &error)) {
            if (running_)
                failConnection(error);
            break;
        }
    }
    running_ = false;
    connected_ = false;
}

void ClientSession::keepAliveLoop()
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

        const int64_t last = lastReceiveMs_;
        if (last > 0 && nowMs() - last > deadline.count()) {
            failConnection("server is not responding");
            break;
        }

        std::string error;
        if (!send(encodeSimpleMessage(msg::kKeepAlive), &error)) {
            failConnection(error);
            break;
        }
    }
}

void ClientSession::clipboardLoop()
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

bool ClientSession::handleMessage(std::string_view message, std::string *error)
{
    if (message.size() < 4)
        return fail(error, "message is too short");
    const std::string_view code = message.substr(0, 4);

    if (code == msg::kNoop || code == msg::kInfoAck || code == msg::kResetOptions)
        return true;

    if (code == msg::kClose)
        return fail(error, "server closed the connection");

    if (code == msg::kKeepAlive) {
        // The read loop already refreshed lastReceiveMs_. Echoing the
        // keepalive back makes both sides answer each other forever and
        // saturates the session with tiny frames.
        return true;
    }

    if (code == msg::kEnter) {
        EnterInfo info;
        if (!decodeEnter(message, info, error))
            return false;
        clipboardSequence_ = info.sequence;
        applyLockMask(info.mask);
        lastPointerX_ = info.x;
        lastPointerY_ = info.y;
        if (injector_) {
            const deskmesh::Status status = injector_->movePointer(info.x, info.y);
            if (!status)
                logWarning("pointer move failed: " + status.message);
            injector_->flush();
        }
        return true;
    }

    if (code == msg::kLeave) {
        releaseAllInput();
        return true;
    }

    if (code == msg::kKeyDown || code == msg::kKeyUp) {
        KeyInfo info;
        if (code == msg::kKeyDown) {
            if (!decodeKeyDown(message, info, error))
                return false;
        } else if (!decodeKeyUp(message, info, error)) {
            return false;
        }
        injectKey(info.key, code == msg::kKeyDown);
        if (injector_)
            injector_->flush();
        return true;
    }

    if (code == msg::kKeyRepeat) {
        KeyRepeatInfo info;
        if (!decodeKeyRepeat(message, info, error))
            return false;
        const uint32_t keysym = keyIdToKeysym(info.key);
        if (injector_ && keysym != 0) {
            for (uint16_t i = 0; i < info.count; ++i) {
                injector_->key(keysym, true);
                injector_->key(keysym, false);
            }
            injector_->flush();
        }
        return true;
    }

    if (code == msg::kMouseDown || code == msg::kMouseUp) {
        uint8_t button = 0;
        if (!decodeMouseButton(code, message, button, error))
            return false;
        injectButton(button, code == msg::kMouseDown);
        if (injector_)
            injector_->flush();
        return true;
    }

    if (code == msg::kMouseMove) {
        Position position;
        if (!decodeMouseMove(message, position, error))
            return false;
        lastPointerX_ = position.x;
        lastPointerY_ = position.y;
        if (injector_) {
            const deskmesh::Status status = injector_->movePointer(position.x, position.y);
            if (!status)
                logWarning("pointer move failed: " + status.message);
            injector_->flush();
        }
        return true;
    }

    if (code == msg::kMouseRelMove) {
        WheelDelta delta;
        if (!decodeMouseRelMove(message, delta, error))
            return false;
        lastPointerX_ += delta.dx;
        lastPointerY_ += delta.dy;
        if (injector_) {
            const deskmesh::Status status =
                    injector_->movePointer(lastPointerX_, lastPointerY_);
            if (!status)
                logWarning("relative pointer move failed: " + status.message);
            injector_->flush();
        }
        return true;
    }

    if (code == msg::kMouseWheel) {
        WheelDelta delta;
        if (!decodeMouseWheel(message, delta, error))
            return false;
        if (injector_) {
            const deskmesh::Status status =
                    injector_->wheel(wheelDetents(delta.dx), wheelDetents(delta.dy));
            if (!status)
                logWarning("wheel failed: " + status.message);
            injector_->flush();
        }
        return true;
    }

    if (code == msg::kClipboardAnnounce) {
        ClipboardAnnounce announce;
        if (!decodeClipboardAnnounce(message, announce, error))
            return false;
        if (announce.id >= 2)
            return fail(error, "invalid clipboard id");
        remoteClipboardSequence_ = announce.sequence;
        return true;
    }

    if (code == msg::kClipboardData) {
        ClipboardPacket packet;
        if (!decodeClipboardData(message, packet, error))
            return false;

        std::string completed;
        std::string streamError;
        bool finished = false;
        {
            std::lock_guard<std::mutex> lock(dataMutex_);
            if (!accumulator_.feed(packet, &completed, &finished, &streamError)) {
                accumulator_.reset();
                return fail(error, streamError);
            }
        }
        if (finished) {
            applyRemoteClipboard(completed);
            std::lock_guard<std::mutex> lock(dataMutex_);
            accumulator_.reset();
        }
        return true;
    }

    if (code == msg::kQueryInfo) {
        ScreenInfo info;
        {
            std::lock_guard<std::mutex> lock(dataMutex_);
            info = screenInfo_;
        }
        return sendScreenInfo(info, error);
    }

    if (code == msg::kSetOptions) {
        std::vector<uint32_t> options;
        if (!decodeSetOptions(message, options, error))
            return false;
        for (std::size_t i = 0; i + 1 < options.size(); i += 2) {
            // "CLPS" (clipboard sharing) alternates option/value pairs.
            if (options[i] == 0x434C5053u)
                clipboardSharing_ = options[i + 1] != 0;
        }
        return true;
    }

    if (code == msg::kScreenSaver) {
        uint8_t state = 0;
        return decodeScreenSaver(message, state, error);
    }

    if (code == msg::kFileTransfer) {
        FileTransferPacket packet;
        return decodeFileTransfer(message, packet, error);
    }

    if (code == msg::kDragInfo) {
        DragInfoPacket packet;
        return decodeDragInfo(message, packet, error);
    }

    if (code == msg::kIncompatible) {
        VersionError version;
        if (!decodeVersionError(message, version, error))
            return false;
        return fail(error, "server rejected protocol " + std::to_string(version.major) + "."
                                 + std::to_string(version.minor));
    }

    if (code == msg::kBad || code == msg::kUnknown || code == msg::kBusy)
        return fail(error, "server rejected the connection: " + std::string(code));

    if (code == msg::kInfo) {
        // Servers do not normally send screen info; ignore it rather than
        // breaking an otherwise valid session.
        ScreenInfo ignored;
        return decodeScreenInfo(message, ignored, error);
    }

    return fail(error, "unsupported message: " + std::string(code));
}

bool ClientSession::applyRemoteClipboard(std::string_view marshalled)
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

bool ClientSession::readLocalClipboard(ClipboardPayload &payload, std::string *error)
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
        payload.text = normalizeNewlines(
                std::string(data.begin(), data.end()));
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

bool ClientSession::sendPayload(ClipboardId id, const ClipboardPayload &payload,
                                std::string *error)
{
    if (id != ClipboardId::Clipboard && id != ClipboardId::Selection)
        return fail(error, "invalid clipboard id");
    if (!payload.hasText && !payload.hasHtml && !payload.hasBitmap)
        return fail(error, "clipboard payload is empty");

    const std::string data = marshalClipboard(payload);
    if (data.size() > kMaxClipboardSize)
        return fail(error, "clipboard data exceeds the maximum size");

    const uint32_t sequence = clipboardSequence_;
    std::lock_guard<std::mutex> lock(clipboardSendMutex_);

    ClipboardAnnounce announce;
    announce.id = static_cast<uint8_t>(id);
    announce.sequence = sequence;
    if (!send(encodeClipboardAnnounce(announce), error))
        return false;

    for (const ClipboardPacket &packet : chunkClipboardData(data, id, sequence)) {
        if (!send(encodeClipboardData(packet), error))
            return false;
    }

    std::lock_guard<std::mutex> dataLock(dataMutex_);
    lastSentClipboard_ = data;
    return true;
}

bool ClientSession::sendClipboard(ClipboardId id, const ClipboardPayload &payload,
                                  std::string *error)
{
    return sendPayload(id, payload, error);
}

bool ClientSession::sendLocalClipboard(std::string *error)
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
    return sendPayload(ClipboardId::Clipboard, payload, error);
}

bool ClientSession::sendScreenInfo(const ScreenInfo &info, std::string *error)
{
    const std::string frame = encodeScreenInfo(info);
    if (frame.empty())
        return fail(error, "cannot encode screen info");
    if (!send(frame, error))
        return false;
    std::lock_guard<std::mutex> lock(dataMutex_);
    screenInfo_ = info;
    return true;
}

ScreenInfo ClientSession::screenInfo() const
{
    std::lock_guard<std::mutex> lock(dataMutex_);
    return screenInfo_;
}

uint32_t ClientSession::clipboardSequence() const
{
    return clipboardSequence_;
}

bool ClientSession::clipboardSharing() const
{
    return clipboardSharing_;
}

void ClientSession::injectKey(uint16_t keyId, bool pressed)
{
    const uint32_t keysym = keyIdToKeysym(keyId);
    if (keysym == 0) {
        logWarning("unknown key id 0x" + std::to_string(keyId));
        return;
    }
    if (!injector_)
        return;

    const deskmesh::Status status = injector_->key(keysym, pressed);
    if (!status) {
        logWarning("key injection failed: " + status.message);
        return;
    }

    std::lock_guard<std::mutex> lock(inputMutex_);
    if (pressed)
        pressedKeys_.insert(keysym);
    else
        pressedKeys_.erase(keysym);
}

void ClientSession::injectButton(uint8_t button, bool pressed)
{
    if (!injector_ || button == 0)
        return;
    const deskmesh::Status status = injector_->button(button, pressed);
    if (!status) {
        logWarning("button injection failed: " + status.message);
        return;
    }

    std::lock_guard<std::mutex> lock(inputMutex_);
    if (pressed)
        pressedButtons_.insert(button);
    else
        pressedButtons_.erase(button);
}

void ClientSession::releaseAllInput()
{
    if (!injector_)
        return;

    if (auto *state = deskmesh::asInputState(injector_)) {
        state->releaseAll();
    } else {
        std::set<uint32_t> keys;
        std::set<int> buttons;
        {
            std::lock_guard<std::mutex> lock(inputMutex_);
            keys = pressedKeys_;
            buttons = pressedButtons_;
            pressedKeys_.clear();
            pressedButtons_.clear();
        }
        for (uint32_t keysym : keys)
            injector_->key(keysym, false);
        for (int button : buttons)
            injector_->button(button, false);
    }

    {
        std::lock_guard<std::mutex> lock(inputMutex_);
        pressedKeys_.clear();
        pressedButtons_.clear();
    }
    injector_->flush();
}

void ClientSession::applyLockMask(uint16_t mask)
{
    auto *state = deskmesh::asInputState(injector_);
    if (!state)
        return;

    deskmesh::LockState lockState;
    lockState.capsLock = (mask & kModifierCapsLock) != 0;
    lockState.numLock = (mask & kModifierNumLock) != 0;
    lockState.scrollLock = (mask & kModifierScrollLock) != 0;
    const deskmesh::Status status = state->setLockState(lockState);
    if (!status)
        logWarning("cannot apply lock state: " + status.message);
}

} // namespace mesh
} // namespace share
} // namespace coop
