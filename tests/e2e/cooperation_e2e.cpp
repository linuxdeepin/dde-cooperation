// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// Headless cross-machine cooperation and file-transfer end-to-end helper.
//
// Profile setup:
//   cooperation_e2e profile-init
//   cooperation_e2e profile-trust --role server|client --fingerprint LINE
//
// Cooperation (protocol 1.6 over TLS with real deskmesh X11 backend):
//   cooperation_e2e mesh-server --port 0 [--clipboard-test|--input-test]
//                                --tag TAG --run-ms N
//   cooperation_e2e mesh-client --peer HOST --port N
//                                [--clipboard-test|--input-monitor]
//                                --tag TAG --run-ms N
//
// File transfer (real TransferWorker + FileServer/FileClient over TLS):
//   cooperation_e2e file-send --port N --file PATH [--file PATH...] --run-ms N
//   cooperation_e2e file-recv --peer HOST --port N --token TOKEN
//                                --name NAME [--name NAME...]
//                                --savedir DIR --run-ms N
//
// Every process uses its own XDG config home; the profile is the same
// QStandardPaths::AppConfigLocation used by the product (XDG_CONFIG_HOME/
// deepin/dde-cooperation). Output is a sequence of stable E2E_* lines consumed
// by tests/e2e/run-cooperation-e2e.sh.

#include "sslcertconf.h"
#include "transferworker.h"

#include "mesh/client_session.h"
#include "mesh/edge_switch.h"
#include "mesh/secure_stream.h"
#include "mesh/server_config.h"
#include "mesh/server_session.h"

#include <deskmesh/clipboard.h>
#include <deskmesh/factory.h>
#include <deskmesh/input.h>
#include <deskmesh/screenlayout.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QEventLoop>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(COOP_E2E_HAVE_X11)
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>
// Xlib defines these as macros; undo them before using the C++ enum names.
#ifdef Status
#undef Status
#endif
#ifdef KeyPress
#undef KeyPress
#endif
#ifdef KeyRelease
#undef KeyRelease
#endif
#ifdef ButtonPress
#undef ButtonPress
#endif
#ifdef ButtonRelease
#undef ButtonRelease
#endif
#endif

using namespace coop::share::mesh;

namespace {

volatile sig_atomic_t g_stop = 0;

void onSignal(int)
{
    g_stop = 1;
}

std::mutex g_outputMutex;

void emitLine(const std::string &line)
{
    std::lock_guard<std::mutex> lock(g_outputMutex);
    std::cout << line << std::endl;
}

QString quoted(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    escaped.replace(QLatin1Char('\n'), QLatin1Char(' '));
    escaped.replace(QLatin1Char('\r'), QLatin1Char(' '));
    return QStringLiteral("\"") + escaped + QStringLiteral("\"");
}

std::string quotedStd(const std::string &value)
{
    return quoted(QString::fromStdString(value)).toStdString();
}

struct Args {
    QString mode;
    QString role;
    QString fingerprint;
    QString peer;
    QString savedir;
    QString token;
    QString tag = QStringLiteral("default");
    QStringList files;
    QStringList names;
    int port = 0;
    int runMs = 30000;
    bool clipboardTest = false;
    bool inputTest = false;
    bool inputMonitor = false;
};

bool parseArgs(const QStringList &arguments, Args *args, QString *error)
{
    if (arguments.size() < 2) {
        *error = QStringLiteral("missing mode");
        return false;
    }
    args->mode = arguments.at(1);
    for (int i = 2; i < arguments.size(); ++i) {
        const QString &arg = arguments.at(i);
        auto next = [&](QString *out) -> bool {
            if (i + 1 >= arguments.size()) {
                *error = QStringLiteral("missing value for ") + arg;
                return false;
            }
            *out = arguments.at(++i);
            return true;
        };
        if (arg == "--role") {
            if (!next(&args->role))
                return false;
        } else if (arg == "--fingerprint") {
            if (!next(&args->fingerprint))
                return false;
        } else if (arg == "--peer") {
            if (!next(&args->peer))
                return false;
        } else if (arg == "--savedir") {
            if (!next(&args->savedir))
                return false;
        } else if (arg == "--token") {
            if (!next(&args->token))
                return false;
        } else if (arg == "--tag") {
            if (!next(&args->tag))
                return false;
        } else if (arg == "--file") {
            QString value;
            if (!next(&value))
                return false;
            args->files.append(value);
        } else if (arg == "--name") {
            QString value;
            if (!next(&value))
                return false;
            args->names.append(value);
        } else if (arg == "--port" || arg == "--run-ms") {
            QString value;
            if (!next(&value))
                return false;
            bool ok = false;
            const int number = value.toInt(&ok);
            if (!ok || number < 0) {
                *error = QStringLiteral("invalid number for ") + arg;
                return false;
            }
            if (arg == "--port")
                args->port = number;
            else
                args->runMs = number;
        } else if (arg == "--clipboard-test") {
            args->clipboardTest = true;
        } else if (arg == "--input-test") {
            args->inputTest = true;
        } else if (arg == "--input-monitor") {
            args->inputMonitor = true;
        } else {
            *error = QStringLiteral("unknown argument: ") + arg;
            return false;
        }
    }
    return true;
}

QString profilePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
}

int failLine(const std::string &message)
{
    emitLine("E2E_ERROR " + message);
    return 1;
}

long long elapsedMs(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - start)
            .count();
}

void sleepMs(int ms)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

int clamp16(int value)
{
    return std::clamp(value, -32768, 32767);
}

int cmdProfileInit(const Args &)
{
    const QString profile = profilePath();
    if (profile.isEmpty())
        return failLine("AppConfigLocation is empty");
    if (!SslCertConf::ins()->generateCertificate(profile.toStdString()))
        return failLine("certificate generation failed for " + profile.toStdString());
    const QString fingerprint =
            QString::fromStdString(SslCertConf::ins()->getFingerPrint()).trimmed();
    if (fingerprint.isEmpty())
        return failLine("empty local certificate fingerprint");
    emitLine("E2E_PROFILE profile=" + quotedStd(profile.toStdString())
             + " fingerprint=" + quotedStd(fingerprint.toStdString())
             + " cert="
             + quotedStd(SslCertConf::ins()->getCertificatePath()));
    return 0;
}

int cmdProfileTrust(const Args &args)
{
    if (args.role != QStringLiteral("server") && args.role != QStringLiteral("client"))
        return failLine("--role must be server or client");
    if (args.fingerprint.trimmed().isEmpty())
        return failLine("missing --fingerprint");
    const QString profile = profilePath();
    if (!SslCertConf::ins()->generateCertificate(profile.toStdString()))
        return failLine("cannot load profile certificate");

    // A server verifies clients (TrustedClients); a client verifies servers
    // (TrustedServers). writeTrustPrint(true) writes TrustedServers.
    const bool peerIsServer = args.role == QStringLiteral("client");
    const bool serverDb = peerIsServer;
    SslCertConf::ins()->writeTrustPrint(serverDb, args.fingerprint.toStdString());

    const QString dbPath = profile + QStringLiteral("/SSL/Fingerprints/")
            + (peerIsServer ? QStringLiteral("TrustedServers.txt")
                            : QStringLiteral("TrustedClients.txt"));
    QFile file(dbPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return failLine("trust database was not created: " + dbPath.toStdString());
    }
    const QByteArray content = file.readAll();
    if (!content.contains(args.fingerprint.trimmed().toLatin1())) {
        return failLine("trust database does not contain fingerprint: " + dbPath.toStdString());
    }
    emitLine("E2E_TRUST role=" + quotedStd(args.role.toStdString())
             + " fingerprint=" + quotedStd(args.fingerprint.trimmed().toStdString())
             + " path=" + quotedStd(dbPath.toStdString()) + " ok=\"1\"");
    return 0;
}

struct ScreenGeometry {
    int x = 0;
    int y = 0;
    int width = 1280;
    int height = 800;
};

ScreenGeometry detectGeometry(deskmesh::IScreenLayout *layout)
{
    ScreenGeometry geometry;
    if (!layout)
        return geometry;
    const auto screens = layout->screens();
    if (screens.empty())
        return geometry;
    int minX = screens.front().x;
    int minY = screens.front().y;
    int maxX = minX;
    int maxY = minY;
    for (const auto &screen : screens) {
        minX = std::min(minX, screen.x);
        minY = std::min(minY, screen.y);
        maxX = std::max(maxX, screen.x + screen.width);
        maxY = std::max(maxY, screen.y + screen.height);
    }
    if (maxX > minX && maxY > minY) {
        geometry.x = minX;
        geometry.y = minY;
        geometry.width = maxX - minX;
        geometry.height = maxY - minY;
    }
    return geometry;
}

bool meshConfig(ServerConfig *config, std::string *error)
{
    const std::string text =
            "section: screens\n"
            "\tserver:\n"
            "\tclient:\n"
            "end\n"
            "section: links\n"
            "\tserver:\n"
            "\t\tright = client\n"
            "\tclient:\n"
            "\t\tleft = server\n"
            "end\n"
            "section: options\n"
            "\tclipboardSharing = true\n"
            "end\n";
    return ServerConfig::parse(text, *config, error);
}

// Same topology as ShareCooperationService::InputPump: capture callbacks only
// enqueue, one worker owns the EdgeSwitchController and the grab.
struct ServerInputPump {
    EdgeSwitchController *controller = nullptr;
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<deskmesh::InputEvent> queue;
    std::atomic<bool> running { false };
    std::thread thread;

    void enqueue(const deskmesh::InputEvent &event)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (event.type == deskmesh::InputEvent::Type::PointerMotion && !queue.empty()
                && queue.back().type == deskmesh::InputEvent::Type::PointerMotion) {
                deskmesh::InputEvent &merged = queue.back();
                merged.deltaX += event.deltaX;
                merged.deltaY += event.deltaY;
                merged.x = event.x;
                merged.y = event.y;
                merged.timestampUs = event.timestampUs;
                merged.modifiers = event.modifiers;
                merged.lockState = event.lockState;
            } else if (queue.size() < 256) {
                queue.push_back(event);
            }
        }
        cv.notify_one();
    }

    void loop()
    {
        while (true) {
            deskmesh::InputEvent event;
            {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait(lock, [this]() { return !running.load() || !queue.empty(); });
                if (!running && queue.empty())
                    break;
                event = queue.front();
                queue.pop_front();
            }
            if (!controller)
                continue;

            const bool wasRemote = controller->isRemote();
            std::string error;
            controller->handleEvent(event, &error);
            if (!error.empty())
                emitLine("E2E_INPUT_ERROR " + quotedStd(error));
            const bool isRemote = controller->isRemote();
            if (!wasRemote && isRemote) {
                // Drop motion queued while the pointer was still sitting on
                // the local edge; the grab recentered it.
                std::lock_guard<std::mutex> lock(mutex);
                queue.erase(std::remove_if(queue.begin(), queue.end(),
                                           [](const deskmesh::InputEvent &pending) {
                                               return pending.type
                                                       == deskmesh::InputEvent::Type::PointerMotion;
                                           }),
                            queue.end());
            }
        }
    }

    bool start()
    {
        running = true;
        thread = std::thread([this]() { loop(); });
        return true;
    }

    void stop()
    {
        running = false;
        cv.notify_all();
        if (thread.joinable())
            thread.join();
    }
};

struct InputEvidence {
    std::atomic<bool> entered { false };
    std::atomic<bool> left { false };
    std::atomic<bool> driverDone { false };
    std::atomic<int> enterCount { 0 };
    std::atomic<int> leaveCount { 0 };
    std::atomic<int> forwardedKeys { 0 };
    std::atomic<int> forwardedButtons { 0 };
    std::atomic<int> forwardedMotions { 0 };
    std::atomic<int> forwardedDeltaX { 0 };
    std::atomic<int> forwardedDeltaY { 0 };
};

int cmdMeshServer(const Args &args)
{
    std::string error;
    TlsProfile tls;
    const QString profile = profilePath();
    if (!prepareTlsProfile(profile.toStdString(), tls, &error))
        return failLine("prepareTlsProfile: " + error);

    auto backend = deskmesh::createBackend();
    if (!backend || backend->name() == "null") {
        return failLine("no usable deskmesh backend: " + deskmesh::backendSelectionReason());
    }
    auto clipboard = backend->createClipboard();
    if (!clipboard)
        return failLine("no clipboard backend");
    auto layout = backend->createScreenLayout();
    const ScreenGeometry geometry = detectGeometry(layout.get());

    std::unique_ptr<deskmesh::IInputCapture> capture;
    if (args.inputTest) {
        capture = backend->createInputCapture();
        if (!capture || !deskmesh::asInputGrabber(capture.get()))
            return failLine("no input capture/grabber backend: "
                            + deskmesh::backendSelectionReason());
    }

    ServerConfig config;
    if (!meshConfig(&config, &error))
        return failLine("mesh config parse: " + error);

    ServerSessionOptions options;
    options.listenAddress = "0.0.0.0";
    options.port = static_cast<uint16_t>(args.port);
    options.screenName = "server";
    options.serverName = "coop-e2e-server";
    options.tls = tls;
    options.cryptoEnabled = true;
    options.clipboardSharing = true;
    options.config = config;
    options.localRect = ScreenRect { geometry.x, geometry.y, geometry.width,
                                     geometry.height };
    options.localScreen.x = static_cast<int16_t>(clamp16(geometry.x));
    options.localScreen.y = static_cast<int16_t>(clamp16(geometry.y));
    options.localScreen.w = static_cast<int16_t>(clamp16(geometry.width));
    options.localScreen.h = static_cast<int16_t>(clamp16(geometry.height));
    options.grabber = capture ? deskmesh::asInputGrabber(capture.get()) : nullptr;

    ServerSession session(options, clipboard.get());
    if (!session.start(&error))
        return failLine("server start: " + error);

    emitLine("E2E_MESH_READY role=\"server\" port=\""
             + std::to_string(session.port()) + "\" screen=\""
             + std::to_string(geometry.width) + "x" + std::to_string(geometry.height)
             + "\" profile=" + quotedStd(profile.toStdString()));

    const auto start = std::chrono::steady_clock::now();
    while (!g_stop && elapsedMs(start) < args.runMs && !session.isClientConnected())
        sleepMs(20);
    if (!session.isClientConnected()) {
        session.stop();
        return failLine("client did not connect");
    }

    emitLine("E2E_MESH_CLIENT_CONNECTED role=\"server\" name="
             + quotedStd(session.clientName()) + " screen=\""
             + std::to_string(session.clientScreenInfo().w) + "x"
             + std::to_string(session.clientScreenInfo().h) + "\"");

    ServerInputPump pump;
    std::unique_ptr<EdgeSwitchController> controller;
    InputEvidence inputEvidence;
    std::thread driverThread;
    std::thread clipboardThread;
    std::unique_ptr<deskmesh::IClipboard> clipboardObserver;
    std::atomic<bool> serverClipboardDone { false };

    if (args.inputTest) {
        EdgeSwitchCallbacks callbacks;
        callbacks.enterRemote = [&session, &inputEvidence](int x, int y,
                                                           std::string *err) {
            if (!session.enterClient(x, y, err))
                return false;
            inputEvidence.entered = true;
            ++inputEvidence.enterCount;
            emitLine("E2E_INPUT_ENTER role=\"server\" x=\"" + std::to_string(x)
                     + "\" y=\"" + std::to_string(y) + "\"");
            return true;
        };
        callbacks.leaveRemote = [&session, &inputEvidence](std::string *err) {
            if (!session.leaveClient(err))
                return false;
            inputEvidence.left = true;
            ++inputEvidence.leaveCount;
            emitLine("E2E_INPUT_LEAVE role=\"server\"");
            return true;
        };
        callbacks.forwardInput = [&session, &inputEvidence](const deskmesh::InputEvent &event,
                                                            std::string *err) {
            const bool ok = session.forwardInput(event, err);
            if (ok) {
                if (event.type == deskmesh::InputEvent::Type::KeyPress
                    || event.type == deskmesh::InputEvent::Type::KeyRelease)
                    ++inputEvidence.forwardedKeys;
                else if (event.type == deskmesh::InputEvent::Type::ButtonPress
                         || event.type == deskmesh::InputEvent::Type::ButtonRelease)
                    ++inputEvidence.forwardedButtons;
                else if (event.type == deskmesh::InputEvent::Type::PointerMotion) {
                    ++inputEvidence.forwardedMotions;
                    inputEvidence.forwardedDeltaX += event.deltaX;
                    inputEvidence.forwardedDeltaY += event.deltaY;
                }
            }
            return ok;
        };
        callbacks.clientScreenInfo = [&session]() { return session.clientScreenInfo(); };

        controller = std::make_unique<EdgeSwitchController>(config, "server",
                                                            options.localRect, callbacks);
        controller->setGrabber(deskmesh::asInputGrabber(capture.get()));

        deskmesh::ScreenEdgeConfig edges;
        edges.right = true;
        edges.thickness = 1;
        edges.cornerSize = 0;
        const deskmesh::Status edgeStatus = capture->setScreenEdge(edges);
        if (!edgeStatus)
            emitLine("E2E_INPUT_WARN setScreenEdge=" + quotedStd(edgeStatus.message));

        pump.controller = controller.get();
        capture->setCallback([&pump](const deskmesh::InputEvent &event) {
            pump.enqueue(event);
        });
        pump.start();
        const deskmesh::Status capStatus = capture->start();
        if (!capStatus) {
            pump.stop();
            capture->setCallback(nullptr);
            session.stop();
            return failLine("capture start: " + capStatus.message);
        }

        driverThread = std::thread([&, width = geometry.width, height = geometry.height]() {
#if defined(COOP_E2E_HAVE_X11)
            Display *dpy = XOpenDisplay(nullptr);
            if (!dpy) {
                emitLine("E2E_INPUT_ERROR cannot open X display for input driver");
                inputEvidence.driverDone = true;
                return;
            }
            const int screen = DefaultScreen(dpy);
            auto waitFlag = [](const std::atomic<bool> &flag, int timeoutMs) {
                const auto begin = std::chrono::steady_clock::now();
                while (!g_stop && !flag && elapsedMs(begin) < timeoutMs)
                    sleepMs(10);
                return flag.load();
            };

            // Approach the linked right edge in small steps like a hand.
            const int startX = std::max(0, width - 60);
            for (int x = startX; x <= width - 1 && !g_stop
                 && elapsedMs(start) < args.runMs;
                 x += 4) {
                XTestFakeMotionEvent(dpy, screen, x, height / 2, CurrentTime);
                XSync(dpy, False);
                sleepMs(12);
            }
            XTestFakeMotionEvent(dpy, screen, width - 1, height / 2, CurrentTime);
            XSync(dpy, False);
            if (!waitFlag(inputEvidence.entered, 4000) || g_stop) {
                emitLine("E2E_INPUT_ERROR driver did not enter remote screen");
                XCloseDisplay(dpy);
                inputEvidence.driverDone = true;
                return;
            }

            // Relative motion while grabbed: entry lands on the peer's left
            // edge (x=0), so start by moving inward before any reversal.
            int motionsSent = 0;
            for (int i = 0; i < 70 && !g_stop; ++i) {
                int dx = 3;
                if (i < 25)
                    dx = 4;
                else if (i < 30)
                    dx = -2;
                const int dy = (i % 5 == 0) ? 1 : 0;
                XTestFakeRelativeMotionEvent(dpy, dx, dy, CurrentTime);
                XSync(dpy, False);
                ++motionsSent;
                sleepMs(8);
            }

            // A key and a mouse button must be delivered to the peer.
            const KeyCode keyA = XKeysymToKeycode(dpy, XK_a);
            int keysSent = 0;
            if (keyA != 0) {
                XTestFakeKeyEvent(dpy, keyA, True, CurrentTime);
                XSync(dpy, False);
                ++keysSent;
                sleepMs(40);
                XTestFakeKeyEvent(dpy, keyA, False, CurrentTime);
                XSync(dpy, False);
                ++keysSent;
                sleepMs(40);
            }
            int buttonsSent = 0;
            XTestFakeButtonEvent(dpy, 1, True, CurrentTime);
            XSync(dpy, False);
            ++buttonsSent;
            sleepMs(50);
            XTestFakeButtonEvent(dpy, 1, False, CurrentTime);
            XSync(dpy, False);
            ++buttonsSent;
            sleepMs(50);
            sleepMs(250);

            // Move back through the left edge to leave the remote screen.
            for (int i = 0; i < 160 && !g_stop && !inputEvidence.left; ++i) {
                XTestFakeRelativeMotionEvent(dpy, -4, 0, CurrentTime);
                XSync(dpy, False);
                sleepMs(6);
            }
            waitFlag(inputEvidence.left, 3000);
            emitLine("E2E_INPUT_DRIVER_DONE role=\"server\" left=\""
                     + std::to_string(inputEvidence.left ? 1 : 0) + "\" motions_sent=\""
                     + std::to_string(motionsSent) + "\" keys_sent=\""
                     + std::to_string(keysSent) + "\" buttons_sent=\""
                     + std::to_string(buttonsSent) + "\"");
            XCloseDisplay(dpy);
#else
            emitLine("E2E_INPUT_ERROR X11 driver is unavailable in this build");
#endif
            inputEvidence.driverDone = true;
        });
    }

    if (args.clipboardTest) {
        clipboardObserver = backend->createClipboard();
        if (!clipboardObserver || !clipboardObserver->start()) {
            session.stop();
            return failLine("cannot start clipboard observer");
        }
        const QString serverPayload =
                QStringLiteral("COOP-E2E-CLIPBOARD-%1-S2C").arg(args.tag);
        const QString clientPayload =
                QStringLiteral("COOP-E2E-CLIPBOARD-%1-C2S").arg(args.tag);
        clipboardThread = std::thread([&, serverPayload, clientPayload]() {
            if (g_stop)
                return;
            // Enter the remote screen so active clipboard frames are sent.
            std::string enterError;
            if (!session.enterClient(0, session.clientScreenInfo().h / 2, &enterError)) {
                emitLine("E2E_CLIPBOARD_ERROR role=\"server\" enter="
                         + quotedStd(enterError));
                return;
            }
            sleepMs(150);
            const QByteArray serverBytes = serverPayload.toUtf8();
            const deskmesh::Status writeStatus = clipboardObserver->write(
                    "text/plain;charset=utf-8",
                    std::vector<uint8_t>(serverBytes.begin(), serverBytes.end()));
            if (!writeStatus) {
                emitLine("E2E_CLIPBOARD_ERROR role=\"server\" write="
                         + quotedStd(writeStatus.message));
                return;
            }
            emitLine("E2E_CLIPBOARD_WRITE role=\"server\" text="
                     + quotedStd(serverPayload.toStdString()));

            const auto begin = std::chrono::steady_clock::now();
            while (!g_stop && elapsedMs(begin) < 20000) {
                const std::vector<uint8_t> data =
                        clipboardObserver->read("text/plain;charset=utf-8");
                const QString text = QString::fromUtf8(
                        reinterpret_cast<const char *>(data.data()),
                        static_cast<int>(data.size()));
                if (text == clientPayload) {
                    emitLine("E2E_CLIPBOARD_RECV role=\"server\" text="
                             + quotedStd(text.toStdString()));
                    serverClipboardDone = true;
                    return;
                }
                sleepMs(40);
            }
            emitLine("E2E_CLIPBOARD_TIMEOUT role=\"server\"");
        });
    }

    while (!g_stop && elapsedMs(start) < args.runMs)
        sleepMs(30);

    if (driverThread.joinable()) {
        driverThread.join();
        inputEvidence.driverDone = true;
    }
    if (clipboardThread.joinable()) {
        clipboardThread.join();
        std::string leaveError;
        session.leaveClient(&leaveError);
    }
    if (args.inputTest) {
        pump.stop();
        capture->setCallback(nullptr);
        std::string leaveError;
        if (controller)
            controller->leaveRemote(&leaveError);
        capture->stop();
    }
    if (clipboardObserver)
        clipboardObserver->stop();
    session.stop();

    if (args.inputTest) {
        emitLine("E2E_MESH_STOP role=\"server\" enters=\""
                 + std::to_string(inputEvidence.enterCount.load()) + "\" leaves=\""
                 + std::to_string(inputEvidence.leaveCount.load()) + "\" keys=\""
                 + std::to_string(inputEvidence.forwardedKeys.load()) + "\" buttons=\""
                 + std::to_string(inputEvidence.forwardedButtons.load()) + "\" motions=\""
                 + std::to_string(inputEvidence.forwardedMotions.load()) + "\" dx=\""
                 + std::to_string(inputEvidence.forwardedDeltaX.load()) + "\" dy=\""
                 + std::to_string(inputEvidence.forwardedDeltaY.load()) + "\" driver_done=\""
                 + std::to_string(inputEvidence.driverDone ? 1 : 0) + "\"");
    } else if (args.clipboardTest) {
        emitLine("E2E_MESH_STOP role=\"server\" clipboard_done=\""
                 + std::to_string(serverClipboardDone ? 1 : 0) + "\"");
    } else {
        emitLine("E2E_MESH_STOP role=\"server\"");
    }
    return 0;
}

int cmdMeshClient(const Args &args)
{
    if (args.peer.isEmpty())
        return failLine("missing --peer");
    if (args.port <= 0 || args.port > 65535)
        return failLine("missing or invalid --port");

    std::string error;
    TlsProfile tls;
    const QString profile = profilePath();
    if (!prepareTlsProfile(profile.toStdString(), tls, &error))
        return failLine("prepareTlsProfile: " + error);

    auto backend = deskmesh::createBackend();
    if (!backend || backend->name() == "null")
        return failLine("no usable deskmesh backend: " + deskmesh::backendSelectionReason());
    auto injector = backend->createInputInjector();
    if (!injector)
        return failLine("no input injector backend: " + deskmesh::backendSelectionReason());
    auto clipboard = backend->createClipboard();
    if (!clipboard)
        return failLine("no clipboard backend");
    auto layout = backend->createScreenLayout();
    const ScreenGeometry geometry = detectGeometry(layout.get());

    struct MonitorCounters {
        std::atomic<int> keysDown { 0 };
        std::atomic<int> keysUp { 0 };
        std::atomic<int> buttonsDown { 0 };
        std::atomic<int> buttonsUp { 0 };
        std::atomic<int> motions { 0 };
        std::atomic<uint32_t> lastKeysym { 0 };
    } counters;

    std::unique_ptr<deskmesh::IInputCapture> monitor;
    if (args.inputMonitor) {
        monitor = backend->createInputCapture();
        if (!monitor)
            return failLine("no input capture backend for monitor");
        monitor->setCallback([&counters](const deskmesh::InputEvent &event) {
            switch (event.type) {
            case deskmesh::InputEvent::Type::KeyPress:
                ++counters.keysDown;
                counters.lastKeysym = event.keysym;
                break;
            case deskmesh::InputEvent::Type::KeyRelease:
                ++counters.keysUp;
                break;
            case deskmesh::InputEvent::Type::ButtonPress:
                ++counters.buttonsDown;
                break;
            case deskmesh::InputEvent::Type::ButtonRelease:
                ++counters.buttonsUp;
                break;
            case deskmesh::InputEvent::Type::PointerMotion:
                ++counters.motions;
                break;
            default:
                break;
            }
        });
        char *display = std::getenv("DISPLAY");
        const deskmesh::Status started = monitor->start();
        if (!started) {
            emitLine("E2E_INPUT_WARN monitor_start=" + quotedStd(started.message)
                     + " display=" + quotedStd(display ? display : ""));
        }
    }

    // Start from a known pointer origin so the monitor's peak position
    // reflects forwarded input rather than Xvfb's default centered pointer.
    if (args.inputMonitor) {
        if (auto *inputState = deskmesh::asInputState(injector.get())) {
            inputState->releaseAll();
            injector->movePointer(0, 0);
            injector->flush();
        }
    }

    ClientSessionOptions options;
    options.serverHost = args.peer.toStdString();
    options.port = static_cast<uint16_t>(args.port);
    options.clientName = "e2e-client";
    options.tls = tls;
    options.cryptoEnabled = true;
    options.clipboardSharing = true;
    options.screenInfo.x = static_cast<int16_t>(clamp16(geometry.x));
    options.screenInfo.y = static_cast<int16_t>(clamp16(geometry.y));
    options.screenInfo.w = static_cast<int16_t>(clamp16(geometry.width));
    options.screenInfo.h = static_cast<int16_t>(clamp16(geometry.height));
    if (auto *inputState = deskmesh::asInputState(injector.get())) {
        const auto pointer = inputState->pointerState();
        options.screenInfo.mouseX = static_cast<int16_t>(
                clamp16(pointer.x - geometry.x));
        options.screenInfo.mouseY = static_cast<int16_t>(
                clamp16(pointer.y - geometry.y));
    }

    ClientSession session(options, injector.get(), clipboard.get());
    if (!session.start(&error))
        return failLine("client start: " + error);

    emitLine("E2E_MESH_READY role=\"client\" peer=" + quotedStd(args.peer.toStdString())
             + " port=\"" + std::to_string(args.port) + "\" screen=\""
             + std::to_string(geometry.width) + "x" + std::to_string(geometry.height)
             + "\" profile=" + quotedStd(profile.toStdString()));
    emitLine("E2E_MESH_CONNECTED role=\"client\"");

    const auto start = std::chrono::steady_clock::now();
    std::unique_ptr<deskmesh::IClipboard> clipboardObserver;
    std::thread clipboardThread;
    if (args.clipboardTest) {
        clipboardObserver = backend->createClipboard();
        if (!clipboardObserver || !clipboardObserver->start()) {
            session.stop();
            return failLine("cannot start clipboard observer");
        }
        const QString serverPayload =
                QStringLiteral("COOP-E2E-CLIPBOARD-%1-S2C").arg(args.tag);
        const QString clientPayload =
                QStringLiteral("COOP-E2E-CLIPBOARD-%1-C2S").arg(args.tag);
        clipboardThread = std::thread([&, serverPayload, clientPayload]() {
            const auto begin = std::chrono::steady_clock::now();
            bool received = false;
            while (!g_stop && elapsedMs(begin) < 20000) {
                const std::vector<uint8_t> data =
                        clipboardObserver->read("text/plain;charset=utf-8");
                const QString text = QString::fromUtf8(
                        reinterpret_cast<const char *>(data.data()),
                        static_cast<int>(data.size()));
                if (text == serverPayload) {
                    received = true;
                    emitLine("E2E_CLIPBOARD_RECV role=\"client\" text="
                             + quotedStd(text.toStdString()));
                    break;
                }
                sleepMs(40);
            }
            if (!received) {
                emitLine("E2E_CLIPBOARD_TIMEOUT role=\"client\"");
                return;
            }
            const QByteArray clientBytes = clientPayload.toUtf8();
            const deskmesh::Status writeStatus = clipboardObserver->write(
                    "text/plain;charset=utf-8",
                    std::vector<uint8_t>(clientBytes.begin(), clientBytes.end()));
            if (!writeStatus) {
                emitLine("E2E_CLIPBOARD_ERROR role=\"client\" write="
                         + quotedStd(writeStatus.message));
                return;
            }
            emitLine("E2E_CLIPBOARD_WRITE role=\"client\" text="
                     + quotedStd(clientPayload.toStdString()));
        });
    }

    int pointerAfterX = -1;
    int pointerAfterY = -1;
    int pointerMaxX = -1;
    while (!g_stop && elapsedMs(start) < args.runMs) {
        if (args.inputMonitor) {
            if (auto *inputState = deskmesh::asInputState(injector.get())) {
                const auto pointer = inputState->pointerState();
                pointerAfterX = pointer.x;
                pointerAfterY = pointer.y;
                if (pointer.x > pointerMaxX)
                    pointerMaxX = pointer.x;
            }
        }
        sleepMs(20);
    }

    if (clipboardThread.joinable())
        clipboardThread.join();
    if (clipboardObserver)
        clipboardObserver->stop();
    if (monitor) {
        monitor->setCallback(nullptr);
        monitor->stop();
    }
    session.stop();

    if (args.inputMonitor) {
        emitLine("E2E_INPUT_CLIENT keys_down=\"" + std::to_string(counters.keysDown.load())
                 + "\" keys_up=\"" + std::to_string(counters.keysUp.load())
                 + "\" buttons_down=\"" + std::to_string(counters.buttonsDown.load())
                 + "\" buttons_up=\"" + std::to_string(counters.buttonsUp.load())
                 + "\" motions=\"" + std::to_string(counters.motions.load())
                 + "\" last_keysym=\"" + std::to_string(counters.lastKeysym.load())
                 + "\" pointer_x=\"" + std::to_string(pointerAfterX)
                 + "\" pointer_y=\"" + std::to_string(pointerAfterY)
                 + "\" pointer_max_x=\"" + std::to_string(pointerMaxX) + "\"");
    }
    emitLine("E2E_MESH_STOP role=\"client\"");
    return 0;
}

struct FileRuntime {
    std::atomic<bool> finished { false };
    std::atomic<bool> exception { false };
    std::atomic<bool> started { false };
    std::mutex mutex;
    std::string reason;
    int finishStatus = 0;
    QString finishPath;
};

void connectWorker(TransferWorker *worker, FileRuntime *runtime)
{
    QObject::connect(worker, &TransferWorker::notifyChanged, worker,
                     [runtime](int status, const QString &path, quint64) {
                         if (status == 51)
                             runtime->started = true;
                         if (status == 52) {
                             {
                                 std::lock_guard<std::mutex> lock(runtime->mutex);
                                 runtime->finishStatus = status;
                                 runtime->finishPath = path;
                             }
                             runtime->finished = true;
                         }
                     });
    QObject::connect(worker, &TransferWorker::onException, worker,
                     [runtime](const QString &, const QString &reason) {
                         {
                             std::lock_guard<std::mutex> lock(runtime->mutex);
                             runtime->reason = reason.toStdString();
                         }
                         runtime->exception = true;
                     });
    QObject::connect(worker, &TransferWorker::onFinished, worker,
                     [runtime](const QString &) { runtime->finished = true; });
}

int cmdFileSend(const Args &args)
{
    if (args.files.isEmpty())
        return failLine("missing --file");
    if (args.port <= 0 || args.port > 65535)
        return failLine("missing or invalid --port");
    for (const QString &path : args.files) {
        if (!QFileInfo::exists(path))
            return failLine("file does not exist: " + path.toStdString());
    }
    const QString profile = profilePath();
    if (!SslCertConf::ins()->generateCertificate(profile.toStdString()))
        return failLine("certificate generation failed");

    auto worker = std::make_shared<TransferWorker>(QStringLiteral("coop-e2e-send"));
    FileRuntime runtime;
    connectWorker(worker.get(), &runtime);

    std::vector<std::string> names;
    std::string token;
    if (!worker->tryStartSend(args.files, args.port, &names, &token)) {
        return failLine("tryStartSend failed on port " + std::to_string(args.port));
    }
    QStringList namesList;
    for (const auto &name : names)
        namesList.append(QString::fromStdString(name));
    emitLine("E2E_FILE_PROFILE profile=" + quotedStd(profile.toStdString())
             + " fingerprint="
             + quotedStd(QString::fromStdString(SslCertConf::ins()->getFingerPrint())
                                 .trimmed()
                                 .toStdString()));
    emitLine("E2E_FILE_SERVER_READY port=\"" + std::to_string(args.port)
             + "\" names=" + quotedStd(namesList.join(QLatin1Char(',')).toStdString())
             + " token=" + quotedStd(token));

    const auto start = std::chrono::steady_clock::now();
    while (!g_stop && elapsedMs(start) < args.runMs && !runtime.finished
           && !runtime.exception) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        sleepMs(20);
    }
    const bool ok = runtime.finished && !runtime.exception;
    std::string reason;
    {
        std::lock_guard<std::mutex> lock(runtime.mutex);
        reason = runtime.reason;
    }
    emitLine("E2E_FILE_SEND_DONE finished=\""
             + std::to_string(runtime.finished ? 1 : 0) + "\" exception=\""
             + std::to_string(runtime.exception ? 1 : 0) + "\" reason="
             + quotedStd(reason));
    worker->stop();
    return ok ? 0 : 1;
}

int cmdFileRecv(const Args &args)
{
    if (args.peer.isEmpty())
        return failLine("missing --peer");
    if (args.port <= 0 || args.port > 65535)
        return failLine("missing or invalid --port");
    if (args.names.isEmpty())
        return failLine("missing --name");
    if (args.token.isEmpty())
        return failLine("missing --token");
    if (args.savedir.isEmpty())
        return failLine("missing --savedir");
    if (!QDir().mkpath(args.savedir))
        return failLine("cannot create savedir");
    const QString profile = profilePath();
    if (!SslCertConf::ins()->generateCertificate(profile.toStdString()))
        return failLine("certificate generation failed");

    auto worker = std::make_shared<TransferWorker>(QStringLiteral("coop-e2e-recv"));
    FileRuntime runtime;
    connectWorker(worker.get(), &runtime);

    QString peer = args.peer;
    QString token = args.token;
    QString savedir = args.savedir;
    bool ok = false;
    try {
        ok = worker->tryStartReceive(args.names, peer, args.port, token, savedir);
    } catch (const std::exception &ex) {
        return failLine(std::string("tryStartReceive exception: ") + ex.what());
    }
    if (!ok)
        return failLine("tryStartReceive failed");

    emitLine("E2E_FILE_PROFILE profile=" + quotedStd(profile.toStdString())
             + " fingerprint="
             + quotedStd(QString::fromStdString(SslCertConf::ins()->getFingerPrint())
                                 .trimmed()
                                 .toStdString()));
    emitLine("E2E_FILE_RECV_STARTED peer=" + quotedStd(args.peer.toStdString())
             + " port=\"" + std::to_string(args.port) + "\" savedir="
             + quotedStd(args.savedir.toStdString()) + " names="
             + quotedStd(args.names.join(QLatin1Char(',')).toStdString()));

    const auto start = std::chrono::steady_clock::now();
    while (!g_stop && elapsedMs(start) < args.runMs && !runtime.finished
           && !runtime.exception) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        sleepMs(20);
    }
    const bool finished = runtime.finished && !runtime.exception;
    std::string reason;
    QString finishPath;
    {
        std::lock_guard<std::mutex> lock(runtime.mutex);
        reason = runtime.reason;
        finishPath = runtime.finishPath;
    }
    emitLine("E2E_FILE_RECV_DONE finished=\""
             + std::to_string(runtime.finished ? 1 : 0) + "\" exception=\""
             + std::to_string(runtime.exception ? 1 : 0) + "\" path="
             + quotedStd(finishPath.toStdString()) + " reason=" + quotedStd(reason));
    worker->stop();
    return finished ? 0 : 1;
}

} // namespace

int main(int argc, char **argv)
{
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    std::signal(SIGPIPE, SIG_IGN);

    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("deepin"));
    QCoreApplication::setApplicationName(QStringLiteral("dde-cooperation"));

    Args args;
    QString parseError;
    if (!parseArgs(QCoreApplication::arguments(), &args, &parseError))
        return failLine("argument error: " + parseError.toStdString());

    if (args.mode == QStringLiteral("profile-init"))
        return cmdProfileInit(args);
    if (args.mode == QStringLiteral("profile-trust"))
        return cmdProfileTrust(args);
    if (args.mode == QStringLiteral("mesh-server"))
        return cmdMeshServer(args);
    if (args.mode == QStringLiteral("mesh-client"))
        return cmdMeshClient(args);
    if (args.mode == QStringLiteral("file-send"))
        return cmdFileSend(args);
    if (args.mode == QStringLiteral("file-recv"))
        return cmdFileRecv(args);
    return failLine("unknown mode: " + args.mode.toStdString());
}
