// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include <QTemporaryDir>
#include <QDir>
#include <QCoreApplication>
#include <QSignalSpy>
#include "lib/cooperation/core/share/sharecooperationservice.h"
#include "lib/cooperation/core/share/sharecooperationservicemanager.h"
#include "lib/cooperation/core/discover/deviceinfo.h"
#include "sslcertconf.h"

#include <chrono>
#include <functional>
#include <thread>

namespace {

bool waitUntil(const std::function<bool()> &predicate, int timeoutMs = 5000)
{
    const auto deadline = std::chrono::steady_clock::now()
            + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return predicate();
}

} // namespace

using ::ShareCooperationService;
using ::ShareCooperationServiceManager;
using ::MeshType;
using ::ShareServerConfig;
using ::DeviceInfoPointer;
using cooperation_core::DeviceInfo;

// ============ ShareCooperationService ============
// Manager 构造时:client()->setMeshType(Client),server()->setMeshType(Server)。
// 单例由 Manager 持有 QSharedPointer,经 client()/server() 取得。

// getter:client 实例为 Client,server 实例为 Server(覆盖 meshType + Manager 装配)。
TEST(ShareCooperationServiceTest, ClientInstanceIsClientType)
{
    EXPECT_EQ(ShareCooperationServiceManager::instance()->client()->meshType(), MeshType::Client);
}

TEST(ShareCooperationServiceTest, ServerInstanceIsServerType)
{
    EXPECT_EQ(ShareCooperationServiceManager::instance()->server()->meshType(), MeshType::Server);
}

// setMeshType 往返(注意:内部会调 terminateLegacyProcesses 跑 pkill,同步快速返回)。
TEST(ShareCooperationServiceTest, SetMeshTypeRoundTrip)
{
    auto svc = ShareCooperationServiceManager::instance()->server();
    svc->setMeshType(MeshType::Server);
    EXPECT_EQ(svc->meshType(), MeshType::Server);
    svc->setMeshType(MeshType::Client);
    EXPECT_EQ(svc->meshType(), MeshType::Client);
    svc->setMeshType(MeshType::Server);  // 还原,保持 server 实例语义
    EXPECT_EQ(svc->meshType(), MeshType::Server);
}

// 无进程时 isRunning() 必为 false。
TEST(ShareCooperationServiceTest, IsRunningInitiallyFalse)
{
    EXPECT_FALSE(ShareCooperationServiceManager::instance()->server()->isRunning());
}

// 只有 Connected -> 其它 的状态跳变才发 sessionDisconnected;初始 listening 和
// 重复的 closed 通知不能误报。
TEST(ShareCooperationServiceTest, SessionDisconnectedSignalOnlyOnConnectedEdge)
{
    auto svc = ShareCooperationServiceManager::instance()->server();
    QSignalSpy spy(svc.data(), &ShareCooperationService::sessionDisconnected);

    svc->trackSessionState(false);  // 初始 listening
    svc->trackSessionState(true);   // 对端已连接
    EXPECT_EQ(spy.count(), 0);

    svc->trackSessionState(false);  // 对端掉线
    EXPECT_EQ(spy.count(), 1);

    svc->trackSessionState(false);  // 重复的 closed 通知
    EXPECT_EQ(spy.count(), 1);
}

// 纯 setter:委托给 CooConfig,不崩即可。
TEST(ShareCooperationServiceTest, SetClientTargetIpDoesNotCrash)
{
    ShareCooperationServiceManager::instance()->client()->setClientTargetIp("10.0.0.1");
    SUCCEED();
}

TEST(ShareCooperationServiceTest, SetEnableCryptoDoesNotCrash)
{
    auto svc = ShareCooperationServiceManager::instance()->client();
    svc->setEnableCrypto(true);
    svc->setEnableCrypto(false);
    SUCCEED();
}

// setMeshProfile 传入不存在的深层子目录,触发 pdir.exists()==false → mkpath 分支。
TEST(ShareCooperationServiceTest, SetMeshProfileCreatesNonExistentDir)
{
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    QString deep = tmp.path() + "/sub/deep";  // 不存在
    ShareCooperationServiceManager::instance()->server()->setMeshProfile(deep);
    EXPECT_TRUE(QDir(deep).exists());
}

// setServerConfig(ShareServerConfig) 三分支:
// (a) client 实例(Client 类型)→ 立即 false。
TEST(ShareCooperationServiceTest, SetServerConfigClientReturnsFalse)
{
    ShareServerConfig cfg;
    EXPECT_FALSE(ShareCooperationServiceManager::instance()->client()->setServerConfig(cfg));
}

// (b) server 实例但 screen_left/right 空 → checkParam false → false。
TEST(ShareCooperationServiceTest, SetServerConfigServerEmptyScreensReturnsFalse)
{
    ShareServerConfig cfg;  // screen_left/screen_right 默认空
    EXPECT_FALSE(ShareCooperationServiceManager::instance()->server()->setServerConfig(cfg));
}

// (c) server 实例 + 有效 screen → 写文件成功 → true。
// 连带执行 setScreen/setScreenLink/setScreenOptions(~90 行纯逻辑)。
TEST(ShareCooperationServiceTest, SetServerConfigServerValidWritesFileReturnsTrue)
{
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    auto svc = ShareCooperationServiceManager::instance()->server();
    svc->setMeshProfile(tmp.path());  // 保证 configFilename 落在可写临时目录
    ShareServerConfig cfg;
    cfg.screen_left = "10.0.0.1";
    cfg.screen_right = "10.0.0.2";
    EXPECT_TRUE(svc->setServerConfig(cfg));
}

// setServerConfig(DeviceInfoPointer, DeviceInfoPointer):据设备 linkMode 组装 config 再写文件。
TEST(ShareCooperationServiceTest, SetServerConfigFromDevicesDoesNotCrash)
{
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    auto svc = ShareCooperationServiceManager::instance()->server();
    svc->setMeshProfile(tmp.path());
    DeviceInfoPointer self(new DeviceInfo("10.0.0.1", "Self"));
    DeviceInfoPointer target(new DeviceInfo("10.0.0.2", "Target"));
    EXPECT_NO_FATAL_FAILURE(svc->setServerConfig(self, target));
}

// stopMesh 无进程时走 terminateLegacyProcesses(pkill) 分支。
TEST(ShareCooperationServiceTest, StopMeshNoProcessDoesNotCrash)
{
    EXPECT_NO_FATAL_FAILURE(ShareCooperationServiceManager::instance()->server()->stopMesh());
}

// terminateLegacyProcesses 在无遗留 barrier 进程时同步快速返回。
TEST(ShareCooperationServiceTest, TerminateLegacyProcessesDoesNotCrash)
{
    EXPECT_NO_FATAL_FAILURE(ShareCooperationServiceManager::instance()->server()->terminateLegacyProcesses());
}

// In-process end-to-end: the server service listens on an ephemeral port and
// the client service completes TLS + Protocol 1.6 without spawning a legacy barrier process.
TEST(ShareCooperationServiceTest, InProcessLoopbackConnectsAndStops)
{
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());

    ASSERT_TRUE(SslCertConf::ins()->generateCertificate(tmp.path().toStdString()));
    const std::string fingerprint = SslCertConf::ins()->getFingerPrint();
    ASSERT_FALSE(fingerprint.empty());
    SslCertConf::ins()->writeTrustPrint(true, fingerprint);
    SslCertConf::ins()->writeTrustPrint(false, fingerprint);

    auto server = ShareCooperationServiceManager::instance()->server();
    auto client = ShareCooperationServiceManager::instance()->client();
    server->setMeshProfile(tmp.path());
    client->setMeshProfile(tmp.path());
    server->setEnableCrypto(true);
    client->setEnableCrypto(true);

    ShareServerConfig config;
    config.server_screen = "local";
    config.client_screen = "remote";
    config.screen_left = "local";
    config.screen_right = "remote";
    ASSERT_TRUE(server->setServerConfig(config));

    server->setListenPort(0);
    ASSERT_TRUE(server->startMesh()) << server->sessionError().toStdString();
    const int port = server->serverPort();
    ASSERT_GT(port, 0);
    EXPECT_TRUE(server->isRunning());

    client->setClientTarget(QStringLiteral("127.0.0.1"), port);
    ASSERT_TRUE(client->startMesh()) << client->sessionError().toStdString();

    EXPECT_TRUE(waitUntil([&]() { return server->isClientConnected(); }))
            << server->sessionError().toStdString();
    EXPECT_TRUE(waitUntil([&]() { return client->isSessionConnected(); }))
            << client->sessionError().toStdString();
    EXPECT_TRUE(server->isRunning());
    EXPECT_TRUE(client->isRunning());

    client->stopMesh();
    server->stopMesh();
    EXPECT_FALSE(client->isRunning());
    EXPECT_FALSE(server->isRunning());
}

TEST(ShareCooperationServiceTest, StartClientWithoutTargetReturnsFalse)
{
    auto client = ShareCooperationServiceManager::instance()->client();
    client->setEnableCrypto(true);
    client->setClientTargetIp(QString());
    EXPECT_FALSE(client->startMesh());
    EXPECT_FALSE(client->isRunning());
}

TEST(ShareCooperationServiceTest, RejectsStartWhenCryptoDisabled)
{
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());

    auto server = ShareCooperationServiceManager::instance()->server();
    server->setMeshProfile(tmp.path());
    server->setEnableCrypto(false);

    ShareServerConfig config;
    config.screen_left = "local";
    config.screen_right = "remote";
    ASSERT_TRUE(server->setServerConfig(config));

    EXPECT_FALSE(server->startMesh());
    EXPECT_FALSE(server->isRunning());
    EXPECT_NE(server->sessionError().toStdString().find("TLS is required"), std::string::npos);
    server->setEnableCrypto(true);
}

// ============ ShareCooperationServiceManager ============

TEST(ShareCooperationServiceManagerTest, InstanceReturnsSameSingleton)
{
    EXPECT_EQ(ShareCooperationServiceManager::instance(), ShareCooperationServiceManager::instance());
}

TEST(ShareCooperationServiceManagerTest, ClientReturnsNonNull)
{
    EXPECT_NE(ShareCooperationServiceManager::instance()->client(), nullptr);
}

TEST(ShareCooperationServiceManagerTest, ServerReturnsNonNull)
{
    EXPECT_NE(ShareCooperationServiceManager::instance()->server(), nullptr);
}

TEST(ShareCooperationServiceManagerTest, MeshProfileReturnsNonEmpty)
{
    EXPECT_FALSE(ShareCooperationServiceManager::instance()->meshProfile().isEmpty());
}

// stop():同步执行 client->stopMesh + setClientTargetIp("") + emit stopShareServer(queued)。
// 紧接 processEvents 触发排队槽 handleStopShareSever → _server->stopMesh(pkill,无进程安全)。
// 关键:此测试必须排在 StartServer 测试之前,否则 pending 的 startShareServer 会被一并触发。
TEST(ShareCooperationServiceManagerTest, StopAndProcessEventsCoverHandleStopShareSever)
{
    EXPECT_NO_FATAL_FAILURE(ShareCooperationServiceManager::instance()->stop());
    QCoreApplication::processEvents();  // flush 排队的 stopShareServer → handleStopShareSever
    SUCCEED();
}

// stopServer() 仅 emit(queued)。
TEST(ShareCooperationServiceManagerTest, StopServerDoesNotCrash)
{
    EXPECT_NO_FATAL_FAILURE(ShareCooperationServiceManager::instance()->stopServer());
}

// startServer():同步 emit startShareServer(queued) + return true。
// 排队槽 handleStartShareSever 会 spawn 进程,故本测试排在最后且不 spin 事件循环,
// pending 事件在进程退出时被安全丢弃(gtest 不跑 Qt 事件循环)。
TEST(ShareCooperationServiceManagerTest, StartServerEmitsAndReturnsTrue)
{
    EXPECT_TRUE(ShareCooperationServiceManager::instance()->startServer("msg"));
}
