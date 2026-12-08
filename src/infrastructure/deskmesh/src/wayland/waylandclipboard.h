// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "deskmesh/clipboard.h"

#include "waylandconnection.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ext_data_control_device_v1;
struct ext_data_control_source_v1;
struct ext_data_control_offer_v1;

namespace deskmesh {
namespace wayland {

// Clipboard through ext-data-control-v1.
//
// Reading uses the offer/receive pair and a pipe with a bounded wait; writing
// creates a data source and serves the payload from a short-lived writer
// thread so a slow consumer cannot block the protocol thread.
class WaylandClipboard final : public IClipboard
{
public:
    WaylandClipboard();
    ~WaylandClipboard() override;

    WaylandClipboard(const WaylandClipboard &) = delete;
    WaylandClipboard &operator=(const WaylandClipboard &) = delete;

    // IClipboard
    Status start() override;
    void stop() override;
    std::vector<std::string> mimeTypes() const override;
    std::vector<uint8_t> read(const std::string &mime) override;
    Status write(const std::string &mime, const std::vector<uint8_t> &data) override;
    void setCallback(std::function<void()> callback) override;

private:
    struct SourceData {
        std::string mime;
        std::vector<std::string> offeredMimes;
        std::vector<uint8_t> payload;
    };

    struct Command {
        enum class Type {
            Receive,
            SetSelection,
            Stop,
        };

        Type type { Type::Receive };
        uint64_t generation { 0 };
        std::string mime;
        int fd { -1 };
        std::shared_ptr<std::promise<bool>> promise;
        std::shared_ptr<SourceData> source;
    };

    void post(const Command &command);
    void run();
    void drainWakePipe();
    void handleCommand(const Command &command);
    void stopThread();
    void destroyObjects();
    void failPendingCommands();

    bool applySelection(const std::shared_ptr<SourceData> &data);
    void destroySource();

    void handleDataOffer(ext_data_control_offer_v1 *offer);
    void handleSelection(ext_data_control_offer_v1 *offer);
    void handleOfferMime(ext_data_control_offer_v1 *offer, const std::string &mime);
    void handleSend(const std::string &mime, int fd);
    void handleCancelled();

    static void onDeviceDataOffer(void *data, ext_data_control_device_v1 *device,
                                  ext_data_control_offer_v1 *offer);
    static void onDeviceSelection(void *data, ext_data_control_device_v1 *device,
                                  ext_data_control_offer_v1 *offer);
    static void onDeviceFinished(void *data, ext_data_control_device_v1 *device);
    static void onDevicePrimarySelection(void *data, ext_data_control_device_v1 *device,
                                         ext_data_control_offer_v1 *offer);
    static void onOfferMime(void *data, ext_data_control_offer_v1 *offer,
                            const char *mime);
    static void onSourceSend(void *data, ext_data_control_source_v1 *source,
                             const char *mime, int fd);
    static void onSourceCancelled(void *data, ext_data_control_source_v1 *source);

    WaylandConnection m_connection;
    ext_data_control_device_v1 *m_device { nullptr };
    ext_data_control_source_v1 *m_source { nullptr };
    ext_data_control_offer_v1 *m_offer { nullptr };

    std::thread m_thread;
    std::mutex m_mutex;
    std::deque<Command> m_queue;
    int m_eventFd { -1 };
    std::atomic<bool> m_running { false };
    std::atomic<bool> m_stop { false };
    bool m_deviceValid { true };

    mutable std::mutex m_stateMutex;
    std::vector<std::string> m_mimeTypes;
    uint64_t m_generation { 0 };

    // Event-thread state.
    std::map<ext_data_control_offer_v1 *, std::vector<std::string>> m_offers;
    std::shared_ptr<SourceData> m_sourceData;
    bool m_ownSelection { false };
    std::vector<std::string> m_ownMimes;
    std::chrono::steady_clock::time_point m_suppressUntil;

    std::mutex m_callbackMutex;
    std::function<void()> m_callback;
};

} // namespace wayland
} // namespace deskmesh
