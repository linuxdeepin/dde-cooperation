// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "waylandclipboard.h"

#include "deskmesh/log.h"

#include <wayland-client.h>

#include <ext-data-control-client-protocol.h>

#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>

namespace deskmesh {
namespace wayland {

namespace {

constexpr int kReplyTimeoutMs = 1000;
constexpr int kReadTimeoutMs = 1500;

bool isTextMime(const std::string &mime)
{
    return mime == "text/plain" || mime == "text/plain;charset=utf-8";
}

std::vector<std::string> advertisedMimes(const std::string &mime)
{
    if (isTextMime(mime))
        return { "text/plain;charset=utf-8", "text/plain" };
    return { mime };
}

bool mimeMatches(const std::string &offered, const std::string &requested)
{
    if (offered == requested)
        return true;
    return isTextMime(offered) && isTextMime(requested);
}

bool writeAll(int fd, const void *data, size_t size)
{
    // A clipboard reader can close the pipe early (read timeout or app exit).
    // Writing to a closed pipe raises SIGPIPE, whose default disposition
    // terminates the whole process; mask it in this worker thread so write()
    // reports EPIPE and the transfer fails cleanly instead.
    sigset_t pipeSet;
    sigemptyset(&pipeSet);
    sigaddset(&pipeSet, SIGPIPE);
    (void)pthread_sigmask(SIG_BLOCK, &pipeSet, nullptr);

    const char *bytes = static_cast<const char *>(data);
    size_t written = 0;
    while (written < size) {
        const ssize_t n = write(fd, bytes + written, size - written);
        if (n <= 0) {
            if (n < 0 && errno == EINTR)
                continue;
            return false;
        }
        written += static_cast<size_t>(n);
    }
    return true;
}

std::string displayFailure(wl_display *display, const char *prefix)
{
    int error = display ? wl_display_get_error(display) : 0;
    if (error == 0)
        error = errno;
    std::string message(prefix);
    if (error != 0) {
        message += ": ";
        message += std::strerror(error);
    }
    return message;
}

} // namespace

WaylandClipboard::WaylandClipboard() = default;

WaylandClipboard::~WaylandClipboard()
{
    stopThread();
}

Status WaylandClipboard::start()
{
    if (m_thread.joinable()) {
        if (m_running)
            return Status();
        stopThread();
    }

    destroyObjects();
    if (m_eventFd >= 0) {
        close(m_eventFd);
        m_eventFd = -1;
    }

    std::string reason;
    if (!m_connection.connect(&reason))
        return Status(StatusCode::Disconnected, reason);

    if (!m_connection.dataControlManager() || !m_connection.seat()) {
        m_connection.disconnect();
        return Status(StatusCode::NotSupported,
                      "ext_data_control_manager_v1 is missing");
    }

    m_device = ext_data_control_manager_v1_get_data_device(
            m_connection.dataControlManager(), m_connection.seat());
    static const ext_data_control_device_v1_listener deviceListener = {
        WaylandClipboard::onDeviceDataOffer,
        WaylandClipboard::onDeviceSelection,
        WaylandClipboard::onDeviceFinished,
        WaylandClipboard::onDevicePrimarySelection,
    };
    ext_data_control_device_v1_add_listener(m_device, &deviceListener, this);

    if (wl_display_roundtrip(m_connection.display()) < 0) {
        const std::string message =
                displayFailure(m_connection.display(), "cannot create the clipboard device");
        destroyObjects();
        return Status(StatusCode::Disconnected, message);
    }

    m_eventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (m_eventFd < 0) {
        destroyObjects();
        return Status(StatusCode::Internal, "eventfd is unavailable");
    }

    m_stop = false;
    m_deviceValid = true;
    m_running = true;
    m_thread = std::thread([this] { run(); });
    return Status();
}

void WaylandClipboard::stop()
{
    stopThread();
}

void WaylandClipboard::stopThread()
{
    if (std::this_thread::get_id() == m_thread.get_id()) {
        m_stop = true;
        return;
    }

    if (m_thread.joinable()) {
        Command command;
        command.type = Command::Type::Stop;
        post(command);
        m_thread.join();
    }

    destroySource();
    destroyObjects();
    failPendingCommands();

    if (m_eventFd >= 0) {
        close(m_eventFd);
        m_eventFd = -1;
    }
    m_running = false;
}

void WaylandClipboard::destroyObjects()
{
    destroySource();

    if (m_device) {
        ext_data_control_device_v1_destroy(m_device);
        m_device = nullptr;
    }
    for (auto &entry : m_offers) {
        if (entry.first)
            ext_data_control_offer_v1_destroy(entry.first);
    }
    m_offers.clear();
    m_offer = nullptr;
    m_sourceData.reset();
    m_ownSelection = false;
    m_ownMimes.clear();

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_mimeTypes.clear();
        ++m_generation;
    }

    m_connection.disconnect();
}

void WaylandClipboard::destroySource()
{
    if (m_source) {
        ext_data_control_source_v1_destroy(m_source);
        m_source = nullptr;
    }
    m_sourceData.reset();
}

void WaylandClipboard::failPendingCommands()
{
    std::deque<Command> commands;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        commands.swap(m_queue);
    }
    for (Command &command : commands) {
        if (command.fd >= 0) {
            close(command.fd);
            command.fd = -1;
        }
        if (command.promise) {
            try {
                command.promise->set_value(false);
            } catch (...) {
            }
        }
    }
}

void WaylandClipboard::setCallback(std::function<void()> callback)
{
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_callback = std::move(callback);
}

std::vector<std::string> WaylandClipboard::mimeTypes() const
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    return m_mimeTypes;
}

std::vector<uint8_t> WaylandClipboard::read(const std::string &mime)
{
    if (!m_running || !m_deviceValid)
        return {};

    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        generation = m_generation;
    }
    if (generation == 0)
        return {};

    int fds[2] = { -1, -1 };
    if (pipe2(fds, O_CLOEXEC) < 0)
        return {};

    const bool onEventThread = std::this_thread::get_id() == m_thread.get_id();
    if (onEventThread) {
        if (!m_offer) {
            close(fds[0]);
            close(fds[1]);
            return {};
        }
        ext_data_control_offer_v1_receive(m_offer, mime.c_str(), fds[1]);
        close(fds[1]);
        wl_display_flush(m_connection.display());
    } else {
        auto promise = std::make_shared<std::promise<bool>>();
        auto future = promise->get_future();
        Command command;
        command.type = Command::Type::Receive;
        command.generation = generation;
        command.mime = mime;
        command.fd = fds[1];
        command.promise = promise;
        post(command);

        if (future.wait_for(std::chrono::milliseconds(kReplyTimeoutMs))
            != std::future_status::ready) {
            close(fds[0]);
            return {};
        }
        if (!future.get()) {
            close(fds[0]);
            return {};
        }
    }

    std::vector<uint8_t> data;
    const auto deadline = std::chrono::steady_clock::now()
            + std::chrono::milliseconds(kReadTimeoutMs);
    while (true) {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
        if (remaining.count() <= 0)
            break;

        pollfd descriptor { fds[0], POLLIN, 0 };
        const int result = poll(&descriptor, 1, static_cast<int>(remaining.count()));
        if (result < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (result == 0)
            break;

        uint8_t buffer[8192];
        const ssize_t n = ::read(fds[0], buffer, sizeof(buffer));
        if (n == 0)
            break;
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            break;
        }
        data.insert(data.end(), buffer, buffer + n);
    }

    close(fds[0]);
    return data;
}

Status WaylandClipboard::write(const std::string &mime,
                               const std::vector<uint8_t> &data)
{
    if (!m_running || !m_deviceValid)
        return Status(StatusCode::Disconnected, "clipboard is not running");
    if (mime.empty())
        return Status(StatusCode::InvalidArgument, "MIME type must not be empty");

    auto source = std::make_shared<SourceData>();
    source->mime = mime;
    source->offeredMimes = advertisedMimes(mime);
    source->payload = data;

    if (std::this_thread::get_id() == m_thread.get_id())
        return applySelection(source) ? Status()
                                      : Status(StatusCode::Internal,
                                               "cannot publish the clipboard selection");

    auto promise = std::make_shared<std::promise<bool>>();
    auto future = promise->get_future();
    Command command;
    command.type = Command::Type::SetSelection;
    command.promise = promise;
    command.source = source;
    post(command);

    if (future.wait_for(std::chrono::milliseconds(kReplyTimeoutMs))
        != std::future_status::ready) {
        return Status(StatusCode::Internal, "clipboard selection timed out");
    }
    return future.get() ? Status()
                        : Status(StatusCode::Internal,
                                 "cannot publish the clipboard selection");
}

void WaylandClipboard::post(const Command &command)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.push_back(command);
    }
    if (m_eventFd >= 0) {
        const uint64_t one = 1;
        const ssize_t ignored = ::write(m_eventFd, &one, sizeof(one));
        (void)ignored;
    }
}

void WaylandClipboard::drainWakePipe()
{
    if (m_eventFd < 0)
        return;
    uint64_t value = 0;
    while (::read(m_eventFd, &value, sizeof(value)) > 0)
        ;
}

void WaylandClipboard::handleCommand(const Command &command)
{
    switch (command.type) {
    case Command::Type::Receive: {
        bool ok = false;
        if (m_offer) {
            uint64_t generation = 0;
            {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                generation = m_generation;
            }
            if (generation == command.generation) {
                ext_data_control_offer_v1_receive(m_offer, command.mime.c_str(),
                                                  command.fd);
                ok = true;
            }
        }
        if (command.fd >= 0)
            close(command.fd);
        if (command.promise) {
            try {
                command.promise->set_value(ok);
            } catch (...) {
            }
        }
        break;
    }
    case Command::Type::SetSelection: {
        const bool ok = applySelection(command.source);
        if (command.promise) {
            try {
                command.promise->set_value(ok);
            } catch (...) {
            }
        }
        break;
    }
    case Command::Type::Stop:
        m_stop = true;
        break;
    }
}

bool WaylandClipboard::applySelection(const std::shared_ptr<SourceData> &data)
{
    if (!m_device || !data)
        return false;

    destroySource();

    m_source = ext_data_control_manager_v1_create_data_source(
            m_connection.dataControlManager());
    if (!m_source)
        return false;

    static const ext_data_control_source_v1_listener sourceListener = {
        WaylandClipboard::onSourceSend,
        WaylandClipboard::onSourceCancelled,
    };
    ext_data_control_source_v1_add_listener(m_source, &sourceListener, this);

    for (const std::string &mime : data->offeredMimes)
        ext_data_control_source_v1_offer(m_source, mime.c_str());

    m_sourceData = data;
    m_ownMimes = data->offeredMimes;
    m_ownSelection = true;
    m_suppressUntil = std::chrono::steady_clock::now() + std::chrono::seconds(2);

    ext_data_control_device_v1_set_selection(m_device, m_source);
    if (wl_display_flush(m_connection.display()) < 0)
        return false;
    return true;
}

void WaylandClipboard::handleDataOffer(ext_data_control_offer_v1 *offer)
{
    if (!offer)
        return;

    static const ext_data_control_offer_v1_listener offerListener = {
        WaylandClipboard::onOfferMime,
    };
    ext_data_control_offer_v1_add_listener(offer, &offerListener, this);
    m_offers.emplace(offer, std::vector<std::string>());
}

void WaylandClipboard::handleSelection(ext_data_control_offer_v1 *offer)
{
    if (m_offer && m_offer != offer) {
        m_offers.erase(m_offer);
        ext_data_control_offer_v1_destroy(m_offer);
    }
    m_offer = offer;

    std::vector<std::string> mimes;
    if (offer) {
        const auto it = m_offers.find(offer);
        if (it != m_offers.end())
            mimes = it->second;
    }

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_mimeTypes = mimes;
        ++m_generation;
    }

    if (!offer)
        return;

    // The compositor may echo our own selection back; suppress that one
    // notification while still exposing the offer for read().
    if (m_ownSelection && std::chrono::steady_clock::now() < m_suppressUntil
        && mimes == m_ownMimes) {
        m_ownSelection = false;
        return;
    }

    std::function<void()> callback;
    {
        std::lock_guard<std::mutex> lock(m_callbackMutex);
        callback = m_callback;
    }
    if (!callback)
        return;
    try {
        callback();
    } catch (...) {
        logMessage(LogLevel::Error, "clipboard callback threw an exception");
    }
}

void WaylandClipboard::handleOfferMime(ext_data_control_offer_v1 *offer,
                                       const std::string &mime)
{
    const auto it = m_offers.find(offer);
    if (it == m_offers.end())
        return;
    it->second.push_back(mime);

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (offer == m_offer)
            m_mimeTypes = it->second;
    }
}

void WaylandClipboard::handleSend(const std::string &mime, int fd)
{
    const auto data = m_sourceData;
    if (!data) {
        close(fd);
        return;
    }

    bool matches = false;
    for (const std::string &offered : data->offeredMimes) {
        if (mimeMatches(offered, mime)) {
            matches = true;
            break;
        }
    }
    if (!matches) {
        close(fd);
        return;
    }

    try {
        std::thread([data, fd] {
            writeAll(fd, data->payload.data(), data->payload.size());
            close(fd);
        }).detach();
    } catch (...) {
        close(fd);
    }
}

void WaylandClipboard::handleCancelled()
{
    destroySource();
    m_ownSelection = false;
    m_ownMimes.clear();
}

void WaylandClipboard::run()
{
    while (!m_stop.load()) {
        pollfd fds[2] = {
            { m_connection.fd(), POLLIN, 0 },
            { m_eventFd, POLLIN, 0 },
        };
        const int result = poll(fds, 2, 100);
        if (result < 0) {
            if (errno == EINTR)
                continue;
            break;
        }

        if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))
            break;
        if (fds[0].revents & POLLIN) {
            if (wl_display_dispatch(m_connection.display()) < 0)
                break;
        }

        if (fds[1].revents & POLLIN) {
            drainWakePipe();
            std::deque<Command> commands;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                commands.swap(m_queue);
            }
            for (const Command &command : commands)
                handleCommand(command);
            if (m_connection.display())
                wl_display_flush(m_connection.display());
        }
    }

    failPendingCommands();
    m_running = false;
}

void WaylandClipboard::onDeviceDataOffer(void *data, ext_data_control_device_v1 *,
                                         ext_data_control_offer_v1 *offer)
{
    static_cast<WaylandClipboard *>(data)->handleDataOffer(offer);
}

void WaylandClipboard::onDeviceSelection(void *data, ext_data_control_device_v1 *,
                                         ext_data_control_offer_v1 *offer)
{
    static_cast<WaylandClipboard *>(data)->handleSelection(offer);
}

void WaylandClipboard::onDeviceFinished(void *data, ext_data_control_device_v1 *)
{
    auto *self = static_cast<WaylandClipboard *>(data);
    self->m_deviceValid = false;
    logMessage(LogLevel::Warning, "clipboard device finished by the compositor");
}

void WaylandClipboard::onDevicePrimarySelection(void *, ext_data_control_device_v1 *,
                                                ext_data_control_offer_v1 *)
{
}

void WaylandClipboard::onOfferMime(void *data, ext_data_control_offer_v1 *offer,
                                   const char *mime)
{
    if (mime)
        static_cast<WaylandClipboard *>(data)->handleOfferMime(offer, mime);
}

void WaylandClipboard::onSourceSend(void *data, ext_data_control_source_v1 *,
                                    const char *mime, int fd)
{
    auto *self = static_cast<WaylandClipboard *>(data);
    self->handleSend(mime ? mime : "", fd);
}

void WaylandClipboard::onSourceCancelled(void *data, ext_data_control_source_v1 *)
{
    static_cast<WaylandClipboard *>(data)->handleCancelled();
}

} // namespace wayland
} // namespace deskmesh
