// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

// Headless cross-machine/IP-direct end-to-end helper.
//
// Target mode:
//   ipdirect_e2e --role target --direct-port 52596 --session-port 52598 \
//       --device-name E2E-Target --policy allow --prompt accept
//
// Requester mode:
//   ipdirect_e2e --role requester --peer 10.8.15.62 --direct-port 52596 \
//       --session-port 52598 --device-name E2E-Requester --scenario accept
//
// The helper uses the real IpDirect::Coordinator, SessionManager/SessionWorker,
// ProtoServer/ProtoClient and SslCertConf implementations. Each process gets
// its own isolated profile (certificate + trust databases) and emits stable
// E2E_* lines consumed by tests/e2e/run-ipdirect-e2e.sh.

#include "ipdirect_session.h"
#include "sessionmanager.h"
#include "sessionproto.h"
#include "sslcertconf.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>

namespace {

volatile sig_atomic_t g_stop = 0;

void onSignal(int)
{
    g_stop = 1;
}

std::mutex g_outputMutex;

void emitLine(const std::string &line)
{
    std::lock_guard<std::mutex> locker(g_outputMutex);
    std::cout << line << std::endl;
}

QString quoted(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    escaped.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return QStringLiteral("\"") + escaped + QStringLiteral("\"");
}

const char *reasonName(IpDirect::RejectReason reason)
{
    switch (reason) {
    case IpDirect::RejectReason::None: return "None";
    case IpDirect::RejectReason::PolicyDisabled: return "PolicyDisabled";
    case IpDirect::RejectReason::UserRejected: return "UserRejected";
    case IpDirect::RejectReason::Timeout: return "Timeout";
    case IpDirect::RejectReason::Busy: return "Busy";
    case IpDirect::RejectReason::RateLimited: return "RateLimited";
    case IpDirect::RejectReason::UnsupportedVersion: return "UnsupportedVersion";
    case IpDirect::RejectReason::Malformed: return "Malformed";
    case IpDirect::RejectReason::Replay: return "Replay";
    case IpDirect::RejectReason::InvalidState: return "InvalidState";
    case IpDirect::RejectReason::SasMismatch: return "SasMismatch";
    case IpDirect::RejectReason::Canceled: return "Canceled";
    case IpDirect::RejectReason::InternalError: return "InternalError";
    case IpDirect::RejectReason::ConnectionFailed: return "ConnectionFailed";
    }
    return "Unknown";
}

struct Args {
    QString role;
    QString peer;
    QString deviceName;
    QString policy = QStringLiteral("allow");
    QString prompt = QStringLiteral("accept");
    QString scenario = QStringLiteral("accept");
    quint16 directPort = IpDirect::kDefaultPort;
    quint16 sessionPort = 51598;
    int promptTimeoutMs = 30000;
    int runMs = 30000;
    int operationTimeoutMs = 15000;
};

bool parseArgs(const QStringList &arguments, Args *args, QString *error)
{
    for (int i = 1; i < arguments.size(); ++i) {
        const QString &arg = arguments.at(i);
        auto nextValue = [&](QString *out) -> bool {
            if (i + 1 >= arguments.size()) {
                *error = QStringLiteral("missing value for ") + arg;
                return false;
            }
            *out = arguments.at(++i);
            return true;
        };
        if (arg == "--role") {
            if (!nextValue(&args->role))
                return false;
        } else if (arg == "--peer") {
            if (!nextValue(&args->peer))
                return false;
        } else if (arg == "--device-name") {
            if (!nextValue(&args->deviceName))
                return false;
        } else if (arg == "--policy") {
            if (!nextValue(&args->policy))
                return false;
        } else if (arg == "--prompt") {
            if (!nextValue(&args->prompt))
                return false;
        } else if (arg == "--scenario") {
            if (!nextValue(&args->scenario))
                return false;
        } else if (arg == "--direct-port" || arg == "--session-port"
                   || arg == "--prompt-timeout-ms" || arg == "--run-ms"
                   || arg == "--operation-timeout-ms") {
            QString value;
            if (!nextValue(&value))
                return false;
            bool ok = false;
            const int number = value.toInt(&ok);
            if (!ok || number < 0) {
                *error = QStringLiteral("invalid number for ") + arg;
                return false;
            }
            if (arg == "--direct-port")
                args->directPort = static_cast<quint16>(number);
            else if (arg == "--session-port")
                args->sessionPort = static_cast<quint16>(number);
            else if (arg == "--prompt-timeout-ms")
                args->promptTimeoutMs = number;
            else if (arg == "--run-ms")
                args->runMs = number;
            else
                args->operationTimeoutMs = number;
        } else if (arg == "--help" || arg == "-h") {
            *error = QStringLiteral(
                    "usage: ipdirect_e2e --role target|requester [options]\n"
                    "  target options: --direct-port N --session-port N --device-name NAME\n"
                    "                  --policy allow|deny --prompt accept|reject|ignore\n"
                    "                  --prompt-timeout-ms N --run-ms N\n"
                    "  requester options: --peer IP --direct-port N --session-port N\n"
                    "                     --device-name NAME --scenario accept|reject|policy|timeout\n"
                    "                     --operation-timeout-ms N");
            return false;
        } else {
            *error = QStringLiteral("unknown argument: ") + arg;
            return false;
        }
    }
    if (args->role != QStringLiteral("target") && args->role != QStringLiteral("requester")) {
        *error = QStringLiteral("--role must be target or requester");
        return false;
    }
    if (args->deviceName.isEmpty())
        args->deviceName = args->role == QStringLiteral("target")
                ? QStringLiteral("E2E-Target")
                : QStringLiteral("E2E-Requester");
    if (args->role == QStringLiteral("requester") && args->peer.isEmpty()) {
        *error = QStringLiteral("requester requires --peer");
        return false;
    }
    return true;
}

bool waitUntil(const std::function<bool()> &condition, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return condition();
}

void drainEvents(int durationMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < durationMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(10);
    }
}

bool setupProfile(const QString &role)
{
    const QString profile = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (profile.isEmpty()) {
        emitLine("E2E_ERROR profile path is empty");
        return false;
    }
    if (!SslCertConf::ins()->generateCertificate(profile.toStdString())) {
        emitLine("E2E_ERROR certificate generation failed for " + profile.toStdString());
        return false;
    }
    emitLine("E2E_INFO role=" + role.toStdString()
             + " profile=" + quoted(profile).toStdString()
             + " fingerprint=" + quoted(QString::fromStdString(SslCertConf::ins()->getFingerPrint())).toStdString());
    return true;
}

int runTarget(const Args &args)
{
    if (!setupProfile(args.role))
        return 1;

    SessionManager sessionManager;
    std::atomic<int> loginCount { 0 };
    QObject::connect(&sessionManager, &SessionManager::notifyConnection,
                     [&loginCount](int result, QString reason) {
                         if (result == LOGIN_SUCCESS) {
                             const int index = loginCount.fetch_add(1) + 1;
                             emitLine("E2E_TARGET_LOGIN index=" + std::to_string(index)
                                      + " success=1 name=" + quoted(reason).toStdString());
                         } else if (result == LOGIN_DENIED) {
                             emitLine("E2E_TARGET_LOGIN success=0 name="
                                      + quoted(reason).toStdString());
                         }
                     });
    sessionManager.sessionListen(args.sessionPort);

    IpDirect::Coordinator::Options options;
    options.port = args.directPort;
    options.deviceName = args.deviceName;
    options.promptTimeoutMs = args.promptTimeoutMs;
    options.responseTimeoutMs = 5000;
    options.decisionTimeoutMs = std::max(args.promptTimeoutMs + 5000, 35000);

    auto coordinator = std::make_shared<IpDirect::Coordinator>(options);
    const bool allowPolicy = args.policy == QStringLiteral("allow");
    coordinator->setPolicyHandler([allowPolicy]() { return allowPolicy; });

    std::atomic<int> promptCount { 0 };
    std::atomic<int> resolvedCount { 0 };
    coordinator->setPromptHandler([&](const IpDirect::Coordinator::PromptInfo &info) {
        const int index = promptCount.fetch_add(1) + 1;
        emitLine("E2E_TARGET_PROMPT index=" + std::to_string(index)
                 + " source_ip=" + quoted(info.sourceIp).toStdString()
                 + " device_name=" + quoted(info.deviceName).toStdString()
                 + " sas=" + quoted(info.sas).toStdString());
        if (args.prompt == QStringLiteral("accept")) {
            const bool ok = coordinator->respond(info.requestId, true);
            emitLine("E2E_TARGET_RESPOND index=" + std::to_string(index)
                     + " accept=1 ok=" + (ok ? "1" : "0"));
        } else if (args.prompt == QStringLiteral("reject")) {
            const bool ok = coordinator->respond(info.requestId, false);
            emitLine("E2E_TARGET_RESPOND index=" + std::to_string(index)
                     + " accept=0 ok=" + (ok ? "1" : "0"));
        }
        // "ignore" leaves the pending request to time out on the server.
    });
    coordinator->setPromptResolvedHandler(
            [&](const IpDirect::Coordinator::PromptInfo &, bool accepted,
                IpDirect::RejectReason reason) {
                const int index = resolvedCount.fetch_add(1) + 1;
                emitLine("E2E_TARGET_RESOLVED index=" + std::to_string(index)
                         + " accepted=" + (accepted ? "1" : "0")
                         + " reason=" + quoted(QString::fromLatin1(reasonName(reason))).toStdString());
            });

    if (!coordinator->startServer()) {
        emitLine("E2E_ERROR target coordinator failed to start");
        return 1;
    }
    emitLine("E2E_TARGET_READY direct_port=" + std::to_string(args.directPort)
             + " session_port=" + std::to_string(args.sessionPort)
             + " device_name=" + quoted(args.deviceName).toStdString());

    QElapsedTimer runTimer;
    runTimer.start();
    while (!g_stop && runTimer.elapsed() < args.runMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(10);
    }

    emitLine("E2E_TARGET_STOP prompts=" + std::to_string(promptCount.load())
             + " resolved=" + std::to_string(resolvedCount.load())
             + " logins=" + std::to_string(loginCount.load()));

    coordinator->stopServer();
    coordinator.reset();
    return 0;
}

int runRequester(const Args &args)
{
    if (!setupProfile(args.role))
        return 1;

    SessionManager sessionManager;
    std::atomic<int> loginResponses { 0 };
    std::atomic<bool> lastLoginAccepted { false };
    QObject::connect(&sessionManager, &SessionManager::notifyAsyncRpcResult,
                     [&](int32_t type, const QString &response) {
                         if (type != REQ_LOGIN)
                             return;
                         bool accepted = false;
                         std::string serverName;
                         try {
                             picojson::value value;
                             const std::string parseError =
                                     picojson::parse(value, response.toStdString());
                             if (parseError.empty()) {
                                 LoginMessage login;
                                 login.from_json(value);
                                 accepted = !login.auth.empty();
                                 serverName = login.name;
                             }
                         } catch (const std::exception &e) {
                             emitLine(std::string("E2E_ERROR login response parse failed: ") + e.what());
                         }
                         const int index = loginResponses.fetch_add(1) + 1;
                         lastLoginAccepted.store(accepted);
                         emitLine("E2E_REQ_LOGIN index=" + std::to_string(index)
                                  + " success=" + (accepted ? "1" : "0")
                                  + " server_name="
                                  + quoted(QString::fromStdString(serverName)).toStdString());
                         if (accepted) {
                             // Mirror NetworkUtil's APPLY_LOGIN handling so the
                             // client session token is bound to this connection.
                             QString ip = QString::fromStdString(serverName);
                             sessionManager.updateLoginStatus(ip, true);
                         }
                     });

    IpDirect::Coordinator::Options options;
    options.deviceName = args.deviceName;
    options.responseTimeoutMs = 5000;
    options.decisionTimeoutMs = args.promptTimeoutMs > 0
            ? std::max(args.promptTimeoutMs + 5000, 35000)
            : 35000;
    auto coordinator = std::make_shared<IpDirect::Coordinator>(options);

    std::atomic<int> challengeCount { 0 };
    std::atomic<bool> resultReceived { false };
    bool accepted = false;
    IpDirect::RejectReason reason = IpDirect::RejectReason::None;
    QString challengeSas;
    QString resultSas;
    QString serverDevice;
    QString targetAddress;

    coordinator->requestConnection(
            args.peer, args.directPort, args.deviceName,
            [&](const QString &, const QString &device, const QString &sas) {
                challengeCount.fetch_add(1);
                challengeSas = sas;
                emitLine("E2E_REQ_CHALLENGE server_device=" + quoted(device).toStdString()
                         + " sas=" + quoted(sas).toStdString());
            },
            [&](const IpDirect::Coordinator::RequestResult &result) {
                accepted = result.accepted;
                reason = result.reason;
                resultSas = result.sas;
                serverDevice = result.serverDeviceName;
                targetAddress = result.targetAddress;
                emitLine("E2E_REQ_RESULT accepted=" + std::to_string(accepted ? 1 : 0)
                         + " reason=" + quoted(QString::fromLatin1(reasonName(reason))).toStdString()
                         + " sas=" + quoted(resultSas).toStdString()
                         + " server_device=" + quoted(serverDevice).toStdString()
                         + " target_address=" + quoted(targetAddress).toStdString());
                resultReceived.store(true);
            });

    if (!waitUntil([&] { return resultReceived.load(); }, args.operationTimeoutMs)) {
        emitLine("E2E_ERROR requester timed out waiting for IP direct result");
        coordinator->cancelRequest();
        return 1;
    }

    if (args.scenario != QStringLiteral("accept")) {
        drainEvents(150);
        emitLine("E2E_REQ_DONE scenario=" + args.scenario.toStdString()
                 + " accepted=" + std::to_string(accepted ? 1 : 0)
                 + " reason=" + quoted(QString::fromLatin1(reasonName(reason))).toStdString()
                 + " challenges=" + std::to_string(challengeCount.load()));
        return accepted ? 1 : 0;
    }

    if (!accepted) {
        emitLine("E2E_ERROR requester expected accepted result");
        return 1;
    }

    auto connectTrusted = [&]() -> int {
        const int baseline = loginResponses.load();
        QElapsedTimer timer;
        timer.start();
        int rc = -1;
        while (!g_stop && timer.elapsed() < args.operationTimeoutMs) {
            rc = sessionManager.sessionConnectTrusted(args.peer, args.sessionPort);
            if (rc == 0)
                break;
            if (rc == 1) {
                // Already logged in from a previous connection; force a clean
                // reconnect so certificate login is actually exercised again.
                sessionManager.sessionDisconnect(args.peer);
            }
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(200);
        }
        if (rc != 0)
            return rc;
        const bool loggedIn = waitUntil([&] {
            return loginResponses.load() > baseline && lastLoginAccepted.load();
        }, args.operationTimeoutMs);
        return loggedIn ? 0 : -2;
    };

    const int firstRc = connectTrusted();
    emitLine("E2E_REQ_CONNECT rc=" + std::to_string(firstRc));
    if (firstRc != 0) {
        emitLine("E2E_ERROR initial trusted certificate login failed");
        return 1;
    }

    sessionManager.sessionDisconnect(args.peer);
    drainEvents(800);

    const int reconnectRc = connectTrusted();
    emitLine("E2E_REQ_RECONNECT rc=" + std::to_string(reconnectRc));
    if (reconnectRc != 0) {
        emitLine("E2E_ERROR trusted reconnect failed");
        return 1;
    }

    drainEvents(250);
    emitLine("E2E_REQ_DONE scenario=accept accepted=1 challenges="
             + std::to_string(challengeCount.load())
             + " sas_match=" + (challengeSas == resultSas ? "1" : "0"));
    return 0;
}

}   // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("deepin"));
    QCoreApplication::setApplicationName(QStringLiteral("dde-cooperation"));

    std::signal(SIGTERM, onSignal);
    std::signal(SIGINT, onSignal);

    Args args;
    QString error;
    if (!parseArgs(QCoreApplication::arguments(), &args, &error)) {
        if (!error.isEmpty())
            emitLine("E2E_ERROR " + error.toStdString());
        return 2;
    }

    return args.role == QStringLiteral("target") ? runTarget(args) : runRequester(args);
}
