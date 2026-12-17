// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cooconfig.h"
#include "sharecooperationservice.h"

#include "mesh/client_session.h"
#include "mesh/edge_switch.h"
#include "mesh/secure_stream.h"
#include "mesh/server_config.h"
#include "mesh/server_session.h"
#include "common/log.h"

#include <common/commonutils.h>

#include <deskmesh/clipboard.h>
#include <deskmesh/factory.h>
#include <deskmesh/input.h>
#include <deskmesh/screenlayout.h>

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSettings>
#include <QTextStream>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using coop::share::mesh::ClientSession;
using coop::share::mesh::ClientSessionOptions;
using coop::share::mesh::ServerConfig;
using coop::share::mesh::ServerSession;
using coop::share::mesh::ServerSessionOptions;
using coop::share::mesh::TlsProfile;

int16_t clamp16(int value)
{
    return static_cast<int16_t>(std::clamp(value, -32768, 32767));
}

bool prepareProfile(const QString &profileDir, TlsProfile &profile, std::string *error)
{
    if (profileDir.isEmpty()) {
        if (error)
            *error = "TLS profile directory is not configured";
        return false;
    }
    QDir().mkpath(profileDir);
    return coop::share::mesh::prepareTlsProfile(profileDir.toStdString(), profile, error);
}

bool parseConfig(const QString &text, std::shared_ptr<ServerConfig> &config,
                 std::string *error)
{
    auto parsed = std::make_shared<ServerConfig>();
    if (!ServerConfig::parse(text.toStdString(), *parsed, error))
        return false;
    config = std::move(parsed);
    return true;
}

} // namespace

// Serializes capture callbacks onto one worker. IInputCapture callbacks run
// on the platform thread and must not block; session writes and grab/ungrab
// are blocking, so they happen here instead.
struct ShareCooperationService::InputPump {
    using Controller = coop::share::mesh::EdgeSwitchController;

    ServerSession *session = nullptr;
    deskmesh::IInputCapture *capture = nullptr;
    std::unique_ptr<Controller> controller;
    std::thread thread;
    std::mutex mutex;
    std::condition_variable cv;

    // Events carry the time they were enqueued so the pump can tell which of
    // them predate the grab/warp that happens on the capture thread while the
    // transition into the remote screen is still in flight.
    struct QueuedEvent {
        deskmesh::InputEvent event;
        std::chrono::steady_clock::time_point enqueued;
    };
    std::deque<QueuedEvent> queue;
    std::atomic<bool> running { false };
    std::atomic<uint64_t> dropped { 0 };

    void configure(const ServerConfig &config, const std::string &localName,
                   const coop::share::mesh::ScreenRect &localRect,
                   deskmesh::IInputGrabber *grabber)
    {
        configStorage = config;
        localNameStorage = localName;
        coop::share::mesh::EdgeSwitchCallbacks callbacks;
        callbacks.enterRemote = [this](int x, int y, std::string *error) {
            const coop::share::mesh::ScreenInfo info =
                    session ? session->clientScreenInfo()
                            : coop::share::mesh::ScreenInfo();
            const bool ok = session && session->enterClient(x, y, error);
            if (ok) {
                LOG << "entered remote screen at" << x << "," << y << "client screen"
                    << info.w << "x" << info.h;
            } else {
                WLOG << "cannot enter remote screen at" << x << "," << y
                     << "client screen" << info.w << "x" << info.h << ":"
                     << (error && !error->empty() ? *error : std::string("unknown error"));
            }
            return ok;
        };
        callbacks.leaveRemote = [this](std::string *error) {
            const bool ok = session && session->leaveClient(error);
            if (!ok)
                WLOG << "cannot leave remote screen:"
                     << (error && !error->empty() ? *error : std::string("unknown error"));
            return ok;
        };
        callbacks.forwardInput = [this](const deskmesh::InputEvent &event,
                                        std::string *error) {
            return session && session->forwardInput(event, error);
        };
        callbacks.clientScreenInfo = [this]() {
            return session ? session->clientScreenInfo()
                           : coop::share::mesh::ScreenInfo();
        };
        controller = std::make_unique<Controller>(config, localName, localRect,
                                                 std::move(callbacks));
        controller->setGrabber(grabber);
    }

    bool start()
    {
        if (!capture || !controller)
            return false;

        deskmesh::ScreenEdgeConfig edges;
        const auto &config = controllerConfig();
        edges.left = !config.neighbor(localName(), coop::share::mesh::Direction::Left).empty();
        edges.right = !config.neighbor(localName(), coop::share::mesh::Direction::Right).empty();
        edges.top = !config.neighbor(localName(), coop::share::mesh::Direction::Top).empty();
        edges.bottom = !config.neighbor(localName(), coop::share::mesh::Direction::Bottom).empty();
        edges.thickness = 1;
        edges.cornerSize = 0;

        running = true;
        thread = std::thread([this]() { loop(); });
        capture->setCallback([this](const deskmesh::InputEvent &event) { enqueue(event); });
        const deskmesh::Status edgeStatus = capture->setScreenEdge(edges);
        if (!edgeStatus)
            DLOG << "cannot configure screen edges: " << edgeStatus.message;
        const deskmesh::Status status = capture->start();
        if (!status) {
            WLOG << "input capture unavailable: " << status.message;
            stop();
            return false;
        }
        return true;
    }

    void stop()
    {
        const bool wasRunning = running.exchange(false);
        if (capture) {
            capture->setCallback(nullptr);
            capture->stop();
        }
        cv.notify_all();
        if (thread.joinable() && thread.get_id() != std::this_thread::get_id())
            thread.join();
        (void)wasRunning;
    }

    void leaveRemote()
    {
        if (!controller || !controller->isRemote())
            return;
        std::string error;
        if (!controller->leaveRemote(&error) && !error.empty())
            WLOG << "cannot leave remote screen: " << error;
    }

    void enqueue(const deskmesh::InputEvent &event)
    {
        if (!running)
            return;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (event.type == deskmesh::InputEvent::Type::PointerMotion
                && !queue.empty()
                && queue.back().event.type == deskmesh::InputEvent::Type::PointerMotion) {
                // Coalesce consecutive motions: the peer only needs the
                // accumulated delta, and one frame per pump wake keeps the
                // latency bounded when the network write is slow.
                deskmesh::InputEvent &merged = queue.back().event;
                merged.deltaX += event.deltaX;
                merged.deltaY += event.deltaY;
                merged.x = event.x;
                merged.y = event.y;
                merged.timestampUs = event.timestampUs;
                merged.modifiers = event.modifiers;
                merged.lockState = event.lockState;
            } else {
                if (queue.size() >= 256) {
                    queue.pop_front();
                    ++dropped;
                }
                queue.push_back({ event, std::chrono::steady_clock::now() });
            }
        }
        cv.notify_one();
    }

    void loop()
    {
        using Clock = std::chrono::steady_clock;
        const auto msSince = [](Clock::time_point start, Clock::time_point end) {
            return std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
                    .count();
        };

        std::vector<QueuedEvent> sinceEnter;
        Clock::time_point enteredAt{};
        while (true) {
            QueuedEvent queued;
            {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait(lock, [this]() { return !running || !queue.empty(); });
                if (!running && queue.empty())
                    break;
                queued = queue.front();
                queue.pop_front();
            }
            if (!controller)
                continue;

            const deskmesh::InputEvent &event = queued.event;
            const bool wasRemote = controller->isRemote();
            std::string error;
            if (!controller->handleEvent(event, &error) && !error.empty())
                WLOG << "cannot switch input:" << error;
            const bool isRemote = controller->isRemote();

            if (!wasRemote && isRemote) {
                sinceEnter.clear();
                enteredAt = Clock::now();
                // The grab and the warp to the screen centre run on the
                // capture thread, which may already have queued motion
                // captured while the local pointer was still sitting on the
                // edge. Those deltas describe local movement that happened
                // before the switch; applying them to the remote pointer
                // jumps it by up to a full screen width. Keys and buttons are
                // kept so a chord held across the switch is not lost.
                std::lock_guard<std::mutex> lock(mutex);
                const size_t before = queue.size();
                queue.erase(std::remove_if(queue.begin(), queue.end(),
                                           [](const QueuedEvent &pending) {
                                               return pending.event.type
                                                       == deskmesh::InputEvent::Type::PointerMotion;
                                           }),
                            queue.end());
                if (before != queue.size())
                    DLOG << "dropped" << (before - queue.size())
                         << "motion events queued before entering the remote screen";
            } else if (isRemote) {
                if (sinceEnter.size() >= 32)
                    sinceEnter.erase(sinceEnter.begin());
                sinceEnter.push_back(queued);
            }
            if (wasRemote && !isRemote) {
                int maxAbsDelta = 0;
                for (const auto &entry : sinceEnter) {
                    maxAbsDelta = std::max({ maxAbsDelta, std::abs(entry.event.deltaX),
                                             std::abs(entry.event.deltaY) });
                }
                maxAbsDelta = std::max({ maxAbsDelta, std::abs(event.deltaX),
                                         std::abs(event.deltaY) });
                LOG << "left remote screen after" << sinceEnter.size()
                    << "events in" << msSince(enteredAt, Clock::now())
                    << "ms; leaving event"
                    << deskmesh::inputEventTypeName(event.type) << "x" << event.x
                    << "y" << event.y << "dx" << event.deltaX << "dy"
                    << event.deltaY << "max|delta|" << maxAbsDelta;
                // The per-event trace is only useful when debugging a switch
                // problem; keep it out of the default warning log.
                DLOG << "remote screen event trace (" << sinceEnter.size() << " events):";
                for (const auto &entry : sinceEnter) {
                    DLOG << "  +" << msSince(enteredAt, entry.enqueued) << "ms"
                         << deskmesh::inputEventTypeName(entry.event.type) << "x"
                         << entry.event.x << "y" << entry.event.y << "dx"
                         << entry.event.deltaX << "dy" << entry.event.deltaY;
                }
            }
        }
    }

    const ServerConfig &controllerConfig() const { return configStorage; }
    const std::string &localName() const { return localNameStorage; }

    ServerConfig configStorage;
    std::string localNameStorage;
};

ShareCooperationService::ShareCooperationService(QObject *parent)
    : QObject(parent)
{
    DLOG << "ShareCooperationService constructor";

    _meshType = MeshType::Server;   // default start as server.

    QSettings *settings = new QSettings();
    _cooConfig = new CooConfig(settings);
    QString ipName = QString::fromStdString(deepin_cross::CommonUitls::getFirstIp());
    _cooConfig->setScreenName(ipName);
    DLOG << "ShareCooperationService initialized, IP:" << ipName.toStdString();
}

ShareCooperationService::~ShareCooperationService()
{
    DLOG << "ShareCooperationService destructor";
    stopMesh();
}

void ShareCooperationService::setMeshType(MeshType type)
{
    DLOG << "Setting cooperation type:" << static_cast<int>(type);
    {
        std::lock_guard<std::mutex> lock(_lifecycleMutex);
        if (_meshType != type && _expectedRunning)
            stopSessions();
        _meshType = type;
    }
    terminateLegacyProcesses();
}

void ShareCooperationService::setServerConfig(const DeviceInfoPointer selfDevice,
                                              const DeviceInfoPointer targetDevice)
{
    DLOG << "Setting server config with self device:" << selfDevice->ipAddress().toStdString()
         << "target device:" << targetDevice->ipAddress().toStdString();
    ShareServerConfig config;
    config.server_screen = selfDevice->ipAddress();
    config.client_screen = targetDevice->ipAddress();

    bool link = selfDevice->linkMode() == cooperation_core::DeviceInfo::LinkMode::RightMode;
    config.screen_left = link ? selfDevice->ipAddress() : targetDevice->ipAddress();
    config.screen_right = link ? targetDevice->ipAddress() : selfDevice->ipAddress();

    config.clipboardSharing = selfDevice->clipboardShared();
    setServerConfig(config);
}

MeshType ShareCooperationService::meshType() const
{
    return _meshType;
}

bool ShareCooperationService::restartMesh()
{
    DLOG << "Restarting cooperation service";
    return startMesh();
}

bool ShareCooperationService::setServerConfig(const ShareServerConfig &config)
{
    if (MeshType::Server != _meshType) {
        ELOG << "not the brrier server !!!!!!!";
        return false;
    }
    if (!checkParam(config))
        return false;

    QString text;
    QTextStream stream(&text);
    setScreen(config, &stream);
    setScreenLink(config, &stream);
    setScreenOptions(config, &stream);
    stream.flush();

    const auto path = configFilename();
    QFile file(path);
    if (file.open(QFileDevice::OpenModeFlag::Truncate | QFileDevice::OpenModeFlag::WriteOnly)) {
        file.write(text.toUtf8());
        file.flush();
        file.close();
    } else {
        ELOG << "open server config error, path = " << path.toStdString() << ", case : "
             << file.errorString().toStdString();
        return false;
    }

    std::shared_ptr<ServerConfig> parsed;
    std::string parseError;
    if (!parseConfig(text, parsed, &parseError))
        WLOG << "generated cooperation config cannot be parsed: " << parseError;

    std::lock_guard<std::mutex> lock(_sessionMutex);
    _shareServerConfig = config;
    _hasServerConfig = true;
    _serverConfigText = text;
    _serverConfig = std::move(parsed);
    return true;
}

void ShareCooperationService::setClientTargetIp(const QString &ip)
{
    DLOG << "Setting client target IP:" << ip.toStdString();
    _clientTargetIp = ip;
    _clientTargetPort = UNI_SHARE_SERVER_PORT;
}

void ShareCooperationService::setClientTarget(const QString &ip, int port)
{
    DLOG << "Setting client target:" << ip.toStdString() << "port:" << port;
    _clientTargetIp = ip;
    _clientTargetPort = port;
}

void ShareCooperationService::setEnableCrypto(bool enable)
{
    DLOG << "Setting crypto enabled:" << enable;
    cooConfig().setCryptoEnabled(enable);
}

void ShareCooperationService::setMeshProfile(const QString &dir)
{
    DLOG << "Setting cooperation profile directory:" << dir.toStdString();
    QDir pdir(dir);
    if (!pdir.exists())
        pdir.mkpath(pdir.absolutePath());
    cooConfig().setProfileDir(dir);
}

bool ShareCooperationService::isRunning()
{
    std::lock_guard<std::mutex> lock(_sessionMutex);
    if (!_sessionRunning)
        return false;

    if (_meshType == MeshType::Client) {
        if (!_clientSession)
            return false;
        const auto state = _clientSession->state();
        return state != coop::share::mesh::SessionState::Idle
                && state != coop::share::mesh::SessionState::Closed;
    }

    if (!_serverSession)
        return false;
    const auto state = _serverSession->state();
    return state == coop::share::mesh::SessionState::Listening
            || state == coop::share::mesh::SessionState::Connected;
}

bool ShareCooperationService::isClientConnected() const
{
    std::lock_guard<std::mutex> lock(_sessionMutex);
    return _serverSession && _serverSession->isClientConnected();
}

bool ShareCooperationService::isSessionConnected() const
{
    std::lock_guard<std::mutex> lock(_sessionMutex);
    if (_clientSession)
        return _clientSession->isConnected();
    if (_serverSession)
        return _serverSession->isConnected();
    return false;
}

QString ShareCooperationService::sessionError() const
{
    std::lock_guard<std::mutex> lock(_sessionMutex);
    return _lastError;
}

void ShareCooperationService::setListenPort(int port)
{
    std::lock_guard<std::mutex> lock(_sessionMutex);
    _listenPort = port;
}

int ShareCooperationService::listenPort() const
{
    std::lock_guard<std::mutex> lock(_sessionMutex);
    return _listenPort >= 0 ? _listenPort : _cooConfig->port();
}

int ShareCooperationService::serverPort() const
{
    std::lock_guard<std::mutex> lock(_sessionMutex);
    return _serverSession ? _serverSession->port() : 0;
}

void ShareCooperationService::terminateLegacyProcesses()
{
#if defined(Q_OS_WIN)
    QProcess::execute("taskkill", QStringList() << "/F" << "/IM" << "barrier*.exe");
    LOG << "Attempted to terminate legacy barrier processes on Windows.";
#else
    QProcess::execute("pkill", QStringList() << "barrierc");
    QProcess::execute("pkill", QStringList() << "barriers");
    LOG << "Attempted to terminate legacy barrier processes on Linux.";
#endif
}

bool ShareCooperationService::startMesh()
{
    std::lock_guard<std::mutex> lock(_lifecycleMutex);
    stopSessions();
    terminateLegacyProcesses();

    std::string error;
    const bool ok = meshType() == MeshType::Server ? startServer(&error)
                                                         : startClient(&error);
    if (!ok) {
        setSessionError(QString::fromStdString(error));
        ELOG << "cooperation session failed to start: " << error;
        destroyBackend();
        return false;
    }
    return true;
}

void ShareCooperationService::stopMesh()
{
    std::lock_guard<std::mutex> lock(_lifecycleMutex);
    stopSessions();
}

void ShareCooperationService::stopSessions()
{
    _expectedRunning = false;
    stopInputForwarding();

    ClientSession *client = nullptr;
    ServerSession *server = nullptr;
    {
        std::lock_guard<std::mutex> lock(_sessionMutex);
        _sessionRunning = false;
        client = _clientSession.get();
        server = _serverSession.get();
    }

    if (client)
        client->stop();
    if (server)
        server->stop();

    if (_clientStartThread.joinable()
        && _clientStartThread.get_id() != std::this_thread::get_id())
        _clientStartThread.join();

    {
        std::lock_guard<std::mutex> lock(_sessionMutex);
        _clientSession.reset();
        _serverSession.reset();
    }
    destroyBackend();
}

void ShareCooperationService::setSessionError(const QString &error)
{
    if (error.isEmpty())
        return;
    std::lock_guard<std::mutex> lock(_sessionMutex);
    _lastError = error;
}

void ShareCooperationService::trackSessionState(bool connected)
{
    if (connected) {
        _sessionConnected = true;
        return;
    }

    // Only the Connected -> other edge matters: the initial Listening state
    // and repeated Closed notifications must not look like a disconnect.
    if (_sessionConnected.exchange(false)) {
        DLOG << "mesh session left the connected state, notifying listeners";
        Q_EMIT sessionDisconnected();
    }
}

void ShareCooperationService::createBackend()
{
    if (_backend)
        return;

    _backend = deskmesh::createBackend();
    if (!_backend) {
        WLOG << "no deskmesh backend available";
        return;
    }

    _clipboard = _backend->createClipboard();
    _screenLayout = _backend->createScreenLayout();
    if (meshType() == MeshType::Client) {
        _injector = _backend->createInputInjector();
        if (!_injector) {
            WLOG << "input injection is unavailable; remote input will be ignored:"
                 << deskmesh::backendSelectionReason();
        }
    } else {
        _capture = _backend->createInputCapture();
        _grabber = deskmesh::asInputGrabber(_capture.get());
        if (!_capture) {
            WLOG << "input capture is unavailable; server edge switching is disabled:"
                 << deskmesh::backendSelectionReason();
        }
    }
    DLOG << "deskmesh backend:" << _backend->name();
}

void ShareCooperationService::destroyBackend()
{
    _clientSession.reset();
    _serverSession.reset();
    _grabber = nullptr;
    _capture.reset();
    _injector.reset();
    _clipboard.reset();
    _screenLayout.reset();
    _backend.reset();
}

void ShareCooperationService::localScreenGeometry(int &x, int &y, int &width, int &height)
{
    x = y = width = height = 0;
    if (!_screenLayout)
        return;

    const auto screens = _screenLayout->screens();
    if (screens.empty())
        return;

    int minX = INT_MAX;
    int minY = INT_MAX;
    int maxX = INT_MIN;
    int maxY = INT_MIN;
    for (const auto &screen : screens) {
        minX = std::min(minX, screen.x);
        minY = std::min(minY, screen.y);
        maxX = std::max(maxX, screen.x + screen.width);
        maxY = std::max(maxY, screen.y + screen.height);
    }
    x = minX;
    y = minY;
    width = maxX - minX;
    height = maxY - minY;
}

void ShareCooperationService::startInputForwarding(ServerSession *session,
                                                   const ServerConfig &config,
                                                   const std::string &localName,
                                                   const coop::share::mesh::ScreenRect &localRect)
{
    if (!_capture) {
        WLOG << "server edge switching is unavailable: the deskmesh backend does not "
                "provide input capture:"
             << deskmesh::backendSelectionReason();
        return;
    }

    auto pump = std::make_shared<InputPump>();
    pump->session = session;
    pump->capture = _capture.get();
    pump->configure(config, localName, localRect, _grabber);

    session->setStateHandler([this, weak = std::weak_ptr<InputPump>(pump)](
                                     coop::share::mesh::SessionState state,
                                     const std::string &stateError) {
        // This handler replaces the one installed in startServer(), so it must
        // keep the disconnect tracking alive as well.
        trackSessionState(state == coop::share::mesh::SessionState::Connected);
        if (!stateError.empty())
            setSessionError(QString::fromStdString(stateError));
        const char *stateName = coop::share::mesh::sessionStateName(state);
        if (!stateError.empty()) {
            WLOG << "cooperation server state:" << stateName << ":" << stateError;
        } else if (state == coop::share::mesh::SessionState::Connected) {
            LOG << "cooperation server state:" << stateName;
        } else {
            DLOG << "cooperation server state:" << stateName;
        }
        if (state == coop::share::mesh::SessionState::Listening
            || state == coop::share::mesh::SessionState::Closed) {
            if (auto active = weak.lock())
                active->leaveRemote();
        }
    });

    if (!pump->start()) {
        WLOG << "server edge switching is unavailable";
        return;
    }

    std::lock_guard<std::mutex> lock(_pumpMutex);
    _inputPump = std::move(pump);
}

void ShareCooperationService::stopInputForwarding()
{
    std::shared_ptr<InputPump> pump;
    {
        std::lock_guard<std::mutex> lock(_pumpMutex);
        pump = std::move(_inputPump);
    }
    if (pump)
        pump->stop();
}

bool ShareCooperationService::startServer(std::string *error)
{
    std::string failure;
    if (!coop::share::mesh::requireEncryption(cooConfig().getCryptoEnabled(), &failure)) {
        if (error)
            *error = failure;
        return false;
    }

    TlsProfile profile;
    if (!prepareProfile(cooConfig().profileDir(), profile, &failure)) {
        if (error)
            *error = failure;
        return false;
    }

    std::shared_ptr<ServerConfig> config;
    QString configText;
    ShareServerConfig shareConfig;
    bool hasShareConfig = false;
    int listenPortOverride = -1;
    {
        std::lock_guard<std::mutex> lock(_sessionMutex);
        config = _serverConfig;
        configText = _serverConfigText;
        shareConfig = _shareServerConfig;
        hasShareConfig = _hasServerConfig;
        listenPortOverride = _listenPort;
    }

    if (!config) {
        QFile file(configFilename());
        if (!file.open(QFileDevice::OpenModeFlag::ReadOnly)) {
            if (error)
                *error = "server config is missing";
            return false;
        }
        configText = QString::fromUtf8(file.readAll());
        if (!parseConfig(configText, config, &failure)) {
            if (error)
                *error = "cannot parse server config: " + failure;
            return false;
        }
    }

    createBackend();

    std::string localName = cooConfig().screenName().toStdString();
    if (hasShareConfig && !shareConfig.server_screen.isEmpty()) {
        localName = shareConfig.server_screen.toStdString();
    } else if (!config->hasScreen(localName) && !config->screens.empty()) {
        localName = config->screens.begin()->first;
    }

    int x = 0, y = 0, width = 0, height = 0;
    localScreenGeometry(x, y, width, height);

    ServerSessionOptions options;
    options.listenAddress = cooConfig().networkInterface().isEmpty()
            ? std::string("0.0.0.0")
            : cooConfig().networkInterface().toStdString();
    options.port = static_cast<uint16_t>(
            listenPortOverride >= 0 ? listenPortOverride : cooConfig().port());
    options.screenName = localName;
    options.serverName = cooConfig().screenName().toStdString();
    options.tls = profile;
    options.cryptoEnabled = true;
    options.clipboardSharing = hasShareConfig ? shareConfig.clipboardSharing
                                              : config->clipboardSharing;
    options.config = *config;
    options.localRect = { x, y, width, height };
    options.localScreen.x = clamp16(x);
    options.localScreen.y = clamp16(y);
    options.localScreen.w = clamp16(width);
    options.localScreen.h = clamp16(height);
    options.grabber = _grabber;

    auto session = std::make_unique<ServerSession>(options, _clipboard.get());
    session->setStateHandler([this](coop::share::mesh::SessionState state,
                                    const std::string &stateError) {
        trackSessionState(state == coop::share::mesh::SessionState::Connected);
        if (!stateError.empty())
            setSessionError(QString::fromStdString(stateError));
        DLOG << "cooperation server state:" << coop::share::mesh::sessionStateName(state)
             << (stateError.empty() ? std::string() : ": " + stateError);
    });

    if (!session->start(&failure)) {
        if (error)
            *error = failure;
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(_sessionMutex);
        _serverSession = std::move(session);
        _sessionRunning = true;
        _lastError.clear();
    }
    startInputForwarding(_serverSession.get(), *config, localName, options.localRect);
    _expectedRunning = true;
    LOG << "cooperation server listening on port " << listenPort();
    return true;
}

bool ShareCooperationService::startClient(std::string *error)
{
    std::string failure;
    if (!coop::share::mesh::requireEncryption(cooConfig().getCryptoEnabled(), &failure)) {
        if (error)
            *error = failure;
        return false;
    }
    if (_clientTargetIp.isEmpty()) {
        if (error)
            *error = "client target is not set";
        return false;
    }

    TlsProfile profile;
    if (!prepareProfile(cooConfig().profileDir(), profile, &failure)) {
        if (error)
            *error = failure;
        return false;
    }

    createBackend();

    int x = 0, y = 0, width = 0, height = 0;
    localScreenGeometry(x, y, width, height);

    ClientSessionOptions options;
    options.serverHost = _clientTargetIp.toStdString();
    options.port = static_cast<uint16_t>(_clientTargetPort);
    options.clientName = cooConfig().screenName().toStdString();
    options.tls = profile;
    options.cryptoEnabled = true;
    options.clipboardSharing = true;
    options.screenInfo.x = clamp16(x);
    options.screenInfo.y = clamp16(y);
    options.screenInfo.w = clamp16(width);
    options.screenInfo.h = clamp16(height);
    if (auto *state = deskmesh::asInputState(_injector.get())) {
        const auto pointer = state->pointerState();
        options.screenInfo.mouseX = clamp16(pointer.x - x);
        options.screenInfo.mouseY = clamp16(pointer.y - y);
    }
    WLOG << "cooperation client screen info:" << options.screenInfo.w << "x"
         << options.screenInfo.h << "target" << options.serverHost << ":" << options.port;

    auto session = std::make_unique<ClientSession>(options, _injector.get(), _clipboard.get());
    session->setStateHandler([this](coop::share::mesh::SessionState state,
                                    const std::string &stateError) {
        trackSessionState(state == coop::share::mesh::SessionState::Connected);
        if (!stateError.empty())
            setSessionError(QString::fromStdString(stateError));
        const char *stateName = coop::share::mesh::sessionStateName(state);
        if (!stateError.empty()) {
            WLOG << "cooperation client state:" << stateName << ":" << stateError;
        } else if (state == coop::share::mesh::SessionState::Connected) {
            LOG << "cooperation client state:" << stateName;
        } else {
            DLOG << "cooperation client state:" << stateName;
        }
    });

    ClientSession *raw = session.get();
    {
        std::lock_guard<std::mutex> lock(_sessionMutex);
        _clientSession = std::move(session);
        _sessionRunning = true;
        _lastError.clear();
    }
    _expectedRunning = true;

    try {
        _clientStartThread = std::thread([this, raw]() {
            std::string startError;
            try {
                if (!raw->start(&startError)) {
                    setSessionError(QString::fromStdString(startError));
                    WLOG << "cooperation client start failed: " << startError;
                    _expectedRunning = false;
                }
            } catch (const std::exception &ex) {
                setSessionError(QString::fromStdString(ex.what()));
                _expectedRunning = false;
            }
        });
    } catch (const std::exception &ex) {
        {
            std::lock_guard<std::mutex> lock(_sessionMutex);
            _clientSession.reset();
            _sessionRunning = false;
        }
        if (error)
            *error = std::string("cannot start client thread: ") + ex.what();
        return false;
    }

    LOG << "cooperation client connecting to " << _clientTargetIp.toStdString() << ":"
        << _clientTargetPort;
    return true;
}

bool ShareCooperationService::checkParam(const ShareServerConfig &config)
{
    if (config.screen_left.isEmpty() || config.screen_right.isEmpty()) {
        WLOG << " config's screen left|right  empty!";
        return false;
    }
    return true;
}

void ShareCooperationService::setScreen(const ShareServerConfig &config, QTextStream *stream)
{
    *stream << "section: screens" << "\n";
    *stream << "\t" << config.screen_left << ":" << "\n";
    *stream << "\t\t"
            << "halfDuplexCapsLock = "
            << (config.left_halfDuplexCapsLock ? "true" : "false") << "\n";
    *stream << "\t\t"
            << "halfDuplexNumLock = "
            << (config.left_halfDuplexNumLock ? "true" : "false") << "\n";
    *stream << "\t\t"
            << "halfDuplexScrollLock = "
            << (config.left_halfDuplexScrollLock ? "true" : "false") << "\n";
    *stream << "\t\t"
            << "xtestIsXineramaUnaware = "
            << (config.left_xtestIsXineramaUnaware ? "true" : "false") << "\n";
    *stream << "\t\t"
            << "preserveFocus = "
            << (config.left_preserveFocus ? "true" : "false") << "\n";
    *stream << "\t\t"
            << "switchCorners = "
            << (config.left_switchCorners.isEmpty() ? "none" : config.left_switchCorners)
            << "\n";
    *stream << "\t\t"
            << "switchCornerSize = " << config.left_switchCornerSize << "\n";

    *stream << "\t" << config.screen_right << ":" << "\n";
    *stream << "\t\t"
            << "halfDuplexCapsLock = "
            << (config.right_halfDuplexCapsLock ? "true" : "false") << "\n";
    *stream << "\t\t"
            << "halfDuplexNumLock = "
            << (config.right_halfDuplexNumLock ? "true" : "false") << "\n";
    *stream << "\t\t"
            << "halfDuplexScrollLock = "
            << (config.right_halfDuplexScrollLock ? "true" : "false") << "\n";
    *stream << "\t\t"
            << "xtestIsXineramaUnaware = "
            << (config.right_xtestIsXineramaUnaware ? "true" : "false") << "\n";
    *stream << "\t\t"
            << "preserveFocus = "
            << (config.right_preserveFocus ? "true" : "false") << "\n";
    *stream << "\t\t"
            << "switchCorners = "
            << (config.right_switchCorners.isEmpty() ? "none" : config.right_switchCorners)
            << "\n";
    *stream << "\t\t"
            << "switchCornerSize = " << config.right_switchCornerSize << "\n";
    *stream << "end" << "\n\n";

    *stream << "section: aliases" << "\n";
    *stream << "end" << "\n\n";
}

void ShareCooperationService::setScreenLink(const ShareServerConfig &config,
                                            QTextStream *stream)
{
    *stream << "section: links" << "\n";
    *stream << "\t" << config.screen_left << ":" << "\n";
    *stream << "\t\t"
            << "right = " << config.screen_right << "\n";
    *stream << "\t" << config.screen_right << ":" << "\n";
    *stream << "\t\t"
            << "left = " << config.screen_left << "\n";
    *stream << "end" << "\n\n";
}

void ShareCooperationService::setScreenOptions(const ShareServerConfig &config,
                                               QTextStream *stream)
{
    *stream << "section: options" << "\n";
    *stream << "\t"
            << "relativeMouseMoves = "
            << (config.relativeMouseMoves ? "true" : "false") << "\n";
    *stream << "\t"
            << "screenSaverSync = "
            << (config.screenSaverSync ? "true" : "false") << "\n";
    *stream << "\t"
            << "win32KeepForeground = "
            << (config.win32KeepForeground ? "true" : "false") << "\n";
    *stream << "\t"
            << "clipboardSharing = "
            << (config.clipboardSharing ? "true" : "false") << "\n";
    *stream << "\t"
            << "switchCorners = "
            << (config.switchCorners.isEmpty() ? "none" : config.switchCorners) << "\n";
    *stream << "\t"
            << "switchCornerSize = " << config.switchCornerSize << "\n";
    *stream << "end" << "\n\n";
}

QString ShareCooperationService::configFilename()
{
    return cooConfig().profileDir() + "/" + cooConfig().configName();
}

QString ShareCooperationService::address()
{
    QString address = cooConfig().networkInterface();
    if (!address.isEmpty())
        address = "[" + address + "]";
    return address + ":" + QString::number(cooConfig().port());
}
