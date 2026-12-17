// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef SHARECOOPERATIONSERVICE_H
#define SHARECOOPERATIONSERVICE_H

#include <QObject>
#include <QString>
#include "discover/deviceinfo.h"

#include <common/constant.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

typedef enum mesh_type_t {
    Server = 555,
    Client = 666
} MeshType;

struct ShareServerConfig
{
    QString server_screen { "" };
    QString client_screen { "" };
    QString screen_left { "" };
    QString screen_right { "" };
    bool left_halfDuplexCapsLock { false };
    bool left_halfDuplexNumLock { false };
    bool left_halfDuplexScrollLock { false };
    bool left_xtestIsXineramaUnaware { false };
    bool left_preserveFocus { false };
    QString left_switchCorners { "none" };
    int left_switchCornerSize { 0 };
    bool right_halfDuplexCapsLock { false };
    bool right_halfDuplexNumLock { false };
    bool right_halfDuplexScrollLock { false };
    bool right_xtestIsXineramaUnaware { false };
    bool right_preserveFocus { false };
    QString right_switchCorners { "none" };
    int right_switchCornerSize { 0 };
    bool relativeMouseMoves { false };
    bool screenSaverSync { true };
    bool win32KeepForeground { false };
    bool clipboardSharing { false };
    QString switchCorners { "none" };
    int switchCornerSize { 0 };
};

class CooConfig;
class QTextStream;

namespace deskmesh {
class IBackend;
class IInputInjector;
class IInputCapture;
class IInputGrabber;
class IClipboard;
class IScreenLayout;
} // namespace deskmesh

namespace coop {
namespace share {
namespace mesh {
class ClientSession;
class ServerSession;
struct ClientSessionOptions;
struct ServerSessionOptions;
struct ServerConfig;
struct ScreenRect;
struct TlsProfile;
} // namespace mesh
} // namespace share
} // namespace coop

// In-process Protocol 1.6 cooperation endpoint. It preserves the historical
// public API (startMesh/stopMesh) but runs the sessions inside this process
// instead of spawning the legacy barrier binaries.
class ShareCooperationService : public QObject
{
    Q_OBJECT
    friend class ShareCooperationServiceManager;

public:
    ~ShareCooperationService() override;

    void setMeshType(MeshType type);
    MeshType meshType() const;

    void setServerConfig(const DeviceInfoPointer selfDevice, const DeviceInfoPointer targetDevice);
    bool setServerConfig(const ShareServerConfig &config);

    void setClientTargetIp(const QString &ip);
    void setClientTarget(const QString &ip, int port);

    void setEnableCrypto(bool enable);
    void setMeshProfile(const QString &dir);

    bool isRunning();
    bool isClientConnected() const;
    bool isSessionConnected() const;
    QString sessionError() const;
    void terminateLegacyProcesses();

    // Integration-test hooks. port == 0 asks the OS for an ephemeral port.
    void setListenPort(int port);
    int listenPort() const;
    int serverPort() const;

public slots:
    bool restartMesh();
    bool startMesh();
    void stopMesh();

signals:
    // Emitted when an established mesh session drops (peer exit, network
    // reset, ...). Listeners use it to clear per-peer UI state.
    void sessionDisconnected();

private:
    explicit ShareCooperationService(QObject *parent = nullptr);

protected:
    CooConfig &cooConfig() { return *_cooConfig; }

    QString configFilename();
    QString address();

    bool checkParam(const ShareServerConfig &config);
    void setScreen(const ShareServerConfig &config, QTextStream *stream);
    void setScreenLink(const ShareServerConfig &config, QTextStream *stream);
    void setScreenOptions(const ShareServerConfig &config, QTextStream *stream);

private:
    struct InputPump;

    bool startServer(std::string *error);
    bool startClient(std::string *error);
    void stopSessions();
    void startInputForwarding(coop::share::mesh::ServerSession *session,
                              const coop::share::mesh::ServerConfig &config,
                              const std::string &localName,
                              const coop::share::mesh::ScreenRect &localRect);
    void stopInputForwarding();
    void setSessionError(const QString &error);
    void trackSessionState(bool connected);
    void createBackend();
    void destroyBackend();
    void localScreenGeometry(int &x, int &y, int &width, int &height);

    CooConfig *_cooConfig { nullptr };
    MeshType _meshType { MeshType::Server };

    // Serializes start/stop. State handlers only take _sessionMutex.
    std::mutex _lifecycleMutex;
    mutable std::mutex _sessionMutex;
    std::unique_ptr<deskmesh::IBackend> _backend;
    std::unique_ptr<deskmesh::IInputInjector> _injector;
    std::unique_ptr<deskmesh::IInputCapture> _capture;
    deskmesh::IInputGrabber *_grabber { nullptr };
    std::unique_ptr<deskmesh::IClipboard> _clipboard;
    std::unique_ptr<deskmesh::IScreenLayout> _screenLayout;

    std::unique_ptr<coop::share::mesh::ClientSession> _clientSession;
    std::unique_ptr<coop::share::mesh::ServerSession> _serverSession;
    std::shared_ptr<InputPump> _inputPump;
    std::mutex _pumpMutex;
    std::thread _clientStartThread;

    std::atomic<bool> _expectedRunning { false };
    std::atomic<bool> _sessionRunning { false };
    // True while the current session is in the Connected state; used to emit
    // sessionDisconnected() exactly once on the Connected -> other edge.
    std::atomic<bool> _sessionConnected { false };
    QString _lastError;

    // Runtime-only client target. The tunnel port is ephemeral and must not
    // be persisted into QSettings.
    QString _clientTargetIp;
    int _clientTargetPort { UNI_SHARE_SERVER_PORT };

    int _listenPort { -1 };
    QString _serverConfigText;
    std::shared_ptr<coop::share::mesh::ServerConfig> _serverConfig;
    ShareServerConfig _shareServerConfig;
    bool _hasServerConfig { false };
};

#endif   // SHARECOOPERATIONSERVICE_H
