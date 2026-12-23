// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "networkutil.h"
#include "networkutill_p.h"

#include "manager/sessionmanager.h"
#include "manager/sessionproto.h"
#include "manager/tunnelmanager.h"
#include "common/commonutils.h"
#include "common/constant.h"
#include "configs/settings/configmanager.h"

#include "cooconstrants.h"
#include "discover/discovercontroller.h"
#include "helper/transferhelper.h"
#include "helper/sharehelper.h"
#include "share/sharecooperationservicemanager.h"
#ifdef ENABLE_PHONE
#include "helper/phonehelper.h"
#endif
#include "utils/cooperationutil.h"

#include <QJsonDocument>
#include <QDebug>
#include <QDir>
#include <QHostInfo>
#include <QScreen>
#include <QRandomGenerator>
#include <QDateTime>
#include <chrono>

using namespace cooperation_core;

namespace {
qint64 steadyNowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

IpDirect::RequestIntent intentForCombiType(int type)
{
    switch (type) {
    case APPLY_SHARE:
        return IpDirect::RequestIntent::Cooperation;
    case APPLY_TRANS:
        return IpDirect::RequestIntent::FileTransfer;
    case APPLY_INFO:
        return IpDirect::RequestIntent::Search;
    default:
        return IpDirect::RequestIntent::Unknown;
    }
}

}

NetworkUtilPrivate::NetworkUtilPrivate(NetworkUtil *qq)
    : q(qq)
{
    bool onlyTransfer = qApp->property("onlyTransfer").toBool();
    LOG << "This is only transfer?" << onlyTransfer;

    sessionManager = new SessionManager(this);
    if (onlyTransfer) {
        DLOG << "Running in transfer-only mode, skipping full initialization";
        return;
    }
    servePort = COO_SESSION_PORT;
    DLOG << "Using session port:" << servePort;

    tunnelManager = new TunnelManager(this);
    tunnelManager->setSendHandler([this](const QString &target, int mask, const QByteArray &payload) {
        sessionManager->sendTunnelMessage(target, mask, payload);
    });
    // Only loopback targets are exposed. The peer can never ask us to dial an
    // arbitrary host or port.
    tunnelManager->registerService(QStringLiteral("cooperation"), QStringLiteral("127.0.0.1"),
                                   UNI_SHARE_SERVER_PORT);
    connect(sessionManager, &SessionManager::tunnelMessageReceived,
            tunnelManager, &TunnelManager::onTunnelMessage, Qt::QueuedConnection);

    // Transfer services are temporary: the sender registers its file server,
    // the receiver opens a loopback forward for the announced service.
    sessionManager->setTunnelHandlers(
            [this](const QString &serviceId, quint16 port) {
                return tunnelManager
                        && tunnelManager->registerService(serviceId,
                                                          QStringLiteral("127.0.0.1"), port);
            },
            [this](const QString &serviceId) {
                if (tunnelManager)
                    tunnelManager->unregisterService(serviceId);
            },
            [this](const QString &serviceId, const QString &peerIp) -> quint16 {
                // Re-select the peer in case it was cleared while the request
                // was waiting for the user. Never replace another active peer.
                if (!tunnelManager || !ensureTunnelPeer(peerIp))
                    return 0;
                return tunnelManager->startLocalForward(serviceId);
            },
            [this](const QString &serviceId) {
                if (tunnelManager)
                    tunnelManager->stopLocalForward(serviceId);
            });

    ExtenMessageHandler msg_cb([this](int32_t mask, const picojson::value &json_value, const ::SessionPeerIdentity &peer, std::string *res_msg) -> bool {
#ifdef QT_DEBUG
        DLOG << "NetworkUtil >> " << mask << " msg_cb, json_msg: " << json_value << std::endl;
#endif
        DLOG << "Received message with mask:" << mask;
        switch (mask) {
        case APPLY_INFO: {
            DLOG << "Handling APPLY_INFO message";
            ApplyMessage req, res;
            req.from_json(json_value);
            res.flag = DO_DONE;
            DLOG << "msg_cb: " << json_value;
            // response my device info.
            res.nick = q->deviceInfoStr().toStdString();
            *res_msg = res.as_json().serialize();

            // update this device info to discovery list
            q->metaObject()->invokeMethod(DiscoverController::instance(),
                                          "addSearchDeivce",
                                          Qt::QueuedConnection,
                                          Q_ARG(QString, QString(req.nick.c_str())));
        }
            return true;
        case APPLY_TRANS: {
            DLOG << "Handling APPLY_TRANS message";
            ApplyMessage req, res;
            req.from_json(json_value);
            WLOG << "Received transfer request from:" << req.host << "nick:" << req.nick
                 << "tunnel:" << req.tunnel;
            res.flag = DO_WAIT;
            *res_msg = res.as_json().serialize();
            confirmTargetAddress = QString::fromStdString(req.host);
            // Remember the offer. The tunnel peer itself is selected on the
            // GUI thread when the request is accepted, because that is where
            // the tunnel manager lives.
            transTunnelOffered.store(req.tunnel);
            const QByteArray peerFingerprint =
                    QByteArray::fromStdString(peer.certificateFingerprint);

            q->metaObject()->invokeMethod(TransferHelper::instance(),
                                          "notifyTransferRequest",
                                          Qt::QueuedConnection,
                                          Q_ARG(QString, QString(req.nick.c_str())),
                                          Q_ARG(QString, QString(req.host.c_str())),
                                          Q_ARG(QByteArray, peerFingerprint));
        }
            return true;
        case APPLY_TRANS_RESULT: {
            DLOG << "Handling APPLY_TRANS_RESULT message";
            ApplyMessage req, res;
            req.from_json(json_value);
            bool agree = (req.flag == REPLY_ACCEPT);
            peerTransTunnel.store(agree && req.tunnel);
            res.flag = DO_DONE;
            *res_msg = res.as_json().serialize();
            q->metaObject()->invokeMethod(TransferHelper::instance(),
                                          agree ? "accepted" : "rejected",
                                          Qt::QueuedConnection);
        }
            return true;
        case APPLY_SHARE: {
            DLOG << "Handling APPLY_SHARE message";
            ApplyMessage req, res;
            req.from_json(json_value);
            res.flag = DO_WAIT;
            QString info = QString::fromStdString(req.host + "," + req.nick + "," + req.fingerprint);
            // The fourth field is optional and keeps compatibility with older
            // peers that only send ip,name,fingerprint.
            info += QStringLiteral(",") + (req.tunnel ? QStringLiteral("1") : QStringLiteral("0"));
            *res_msg = res.as_json().serialize();
            confirmTargetAddress = QString::fromStdString(req.host);
            const QByteArray peerFingerprint =
                    QByteArray::fromStdString(peer.certificateFingerprint);
            q->metaObject()->invokeMethod(ShareHelper::instance(),
                                          "notifyConnectRequest",
                                          Qt::QueuedConnection,
                                          Q_ARG(QString, info),
                                          Q_ARG(QByteArray, peerFingerprint));
        }
            return true;
        case APPLY_MESH_READY: {
            DLOG << "Handling APPLY_MESH_READY message";
            ApplyMessage req, res;
            req.from_json(json_value);
            res.flag = DO_DONE;
            *res_msg = res.as_json().serialize();

            q->metaObject()->invokeMethod(ShareHelper::instance(),
                                          "handleMeshReady",
                                          Qt::QueuedConnection,
                                          Q_ARG(QString, QString::fromStdString(req.host)));
        }
            return true;
        case APPLY_SHARE_RESULT: {
            DLOG << "Handling APPLY_SHARE_RESULT message";
            ApplyMessage req, res;
            req.from_json(json_value);
            bool agree = (req.flag == REPLY_ACCEPT);
            res.flag = DO_DONE;
            *res_msg = res.as_json().serialize();

            int resultCode;
            if (agree) {
                resultCode = SHARE_CONNECT_COMFIRM;
            } else if (req.nick == "BUSY_COOPERATING") {
                WLOG << "Device is busy, use ERR_CONNECTED to show appropriate message";
                // Device is busy, use ERR_CONNECTED to show appropriate message
                resultCode = SHARE_CONNECT_ERR_CONNECTED;
            } else {
                // Normal rejection
                resultCode = SHARE_CONNECT_REFUSE;
            }

            q->metaObject()->invokeMethod(ShareHelper::instance(),
                                          "handleConnectResult",
                                          Qt::QueuedConnection,
                                          Q_ARG(int, resultCode),
                                          Q_ARG(QString, QString(req.fingerprint.c_str())));
        }
            return true;
        case APPLY_SHARE_STOP: {
            DLOG << "Handling APPLY_SHARE_STOP message";
            ApplyMessage req, res;
            req.from_json(json_value);
            res.flag = DO_DONE;
            *res_msg = res.as_json().serialize();
            q->metaObject()->invokeMethod(ShareHelper::instance(),
                                          "handleDisConnectResult",
                                          Qt::QueuedConnection,
                                          Q_ARG(QString, QString(req.host.c_str())));
        }
            return true;
        case APPLY_CANCELED: {
            DLOG << "Handling APPLY_CANCELED message";
            ApplyMessage req, res;
            req.from_json(json_value);
            res.flag = DO_DONE;
            *res_msg = res.as_json().serialize();
            if (req.nick == "share") {
                DLOG << "Canceled type: share";
                q->metaObject()->invokeMethod(ShareHelper::instance(),
                                              "handleCancelCooperApply",
                                              Qt::QueuedConnection);
            } else if (req.nick == "transfer") {
                DLOG << "Canceled type: transfer";
                q->metaObject()->invokeMethod(TransferHelper::instance(),
                                              "handleCancelTransferApply",
                                              Qt::QueuedConnection);
            } else {
                DLOG << "Unknown canceled type:" << req.nick.c_str();
            }
        }
            return true;
#ifdef ENABLE_PHONE
        case APPLY_SCAN_CONNECT: {
            DLOG << "Handling APPLY_SCAN_CONNECT message";
            ApplyMessage req, res;
            req.from_json(json_value);
            res.flag = DO_DONE;
            res.nick = q->deviceInfoStr().toStdString();

            QString ipAddress = req.host.c_str();
            QString deviceName = req.nick.c_str();
            int width, height = 0;
            // take the name and resolution from the device name, like "xiam 12: 2400x1080"
            QStringList splitNick = deviceName.split("=");
            if (splitNick.size() == 2) {
                DLOG << "Device name contains resolution info";
                deviceName = splitNick[0].trimmed();
                QString resolution = splitNick[1].trimmed();
                QStringList resolutionParts = resolution.split("x");
                if (resolutionParts.size() == 2) {
                    DLOG << "Resolution parts found";
                    width = resolutionParts[0].toInt();  // Width
                    height = resolutionParts[1].toInt(); // Height
                } else {
                    DLOG << "Resolution parts not found";
                }
            } else {
                DLOG << "Device name does not contain resolution info";
            }
            *res_msg = res.as_json().serialize();

            DeviceInfoPointer info(new DeviceInfo(ipAddress, deviceName));
            info->setConnectStatus(DeviceInfo::ConnectStatus::Connected);
            info->setDeviceType(DeviceInfo::DeviceType::Mobile);
            q->metaObject()->invokeMethod(PhoneHelper::instance(), "onConnect",
                                          Qt::QueuedConnection,
                                          Q_ARG(DeviceInfoPointer, info),
                                          Q_ARG(int, width),
                                          Q_ARG(int, height));
        }
            return true;
        case APPLY_PROJECTION: {
            DLOG << "Handling APPLY_PROJECTION message";
            ApplyMessage req, res;
            req.from_json(json_value);
            res.flag = DO_WAIT;
            *res_msg = res.as_json().serialize();
            q->metaObject()->invokeMethod(PhoneHelper::instance(),
                                          "onScreenMirroring",
                                          Qt::QueuedConnection);
        }
            return true;
        case APPLY_PROJECTION_STOP: {
            DLOG << "Handling APPLY_PROJECTION_STOP message";
            ApplyMessage req, res;
            req.from_json(json_value);
            res.flag = DO_DONE;
            *res_msg = res.as_json().serialize();
            q->metaObject()->invokeMethod(PhoneHelper::instance(), "onScreenMirroringStop",
                                          Qt::QueuedConnection);
        }
            return true;
#endif
        }

        // unhandle message
        DLOG << "Unhandled message mask:" << mask;
        return false;
    });

    sessionManager->setSessionExtCallback(msg_cb);
    // Generate a fresh pairing PIN from the OS CSPRNG and configure it before
    // opening the session listener; never fall back to a static PIN.
    pairingPin = QString("%1").arg(QRandomGenerator::system()->bounded(1000000),
                                   6, 10, QChar('0'));
    sessionManager->updatePin(pairingPin);
    sessionManager->sessionListen(servePort);

    ipDirect = std::make_shared<IpDirect::Coordinator>();
    ipDirect->setPolicyHandler([] { return CooperationUtil::isIpDirectAllowed(); });
    ipDirect->setPromptHandler([this](const IpDirect::Coordinator::PromptInfo &info) {
        QMetaObject::invokeMethod(this, [this, info]() { showIpDirectPrompt(info); },
                                  Qt::QueuedConnection);
    });
    ipDirect->setPromptResolvedHandler(
            [this](const IpDirect::Coordinator::PromptInfo &info, bool accepted,
                   IpDirect::RejectReason) {
                QMetaObject::invokeMethod(this, [this, info, accepted]() {
                    closeIpDirectPrompt(info.requestId);
                    if (info.intent == IpDirect::RequestIntent::Cooperation
                        || info.intent == IpDirect::RequestIntent::FileTransfer) {
                        deferredProtocolPrompts.remove(info.requestId);
                        if (!accepted) {
                            if (info.intent == IpDirect::RequestIntent::Cooperation)
                                ShareHelper::instance()->onIpDirectRequestFailed(info.requestId);
                            else
                                TransferHelper::instance()->onIpDirectRequestFailed(info.requestId);
                        }
                    }
                }, Qt::QueuedConnection);
            });
    QString deviceName = ConfigManager::instance()->appAttribute(
            AppSettings::GenericGroup, AppSettings::DeviceNameKey).toString();
    if (deviceName.isEmpty())
        deviceName = QHostInfo::localHostName();
    if (!deviceName.isEmpty())
        ipDirect->setDeviceName(deviceName);
    connect(ConfigManager::instance(), &ConfigManager::appAttributeChanged, this,
            [this](const QString &group, const QString &key, const QVariant &value) {
                if (group == AppSettings::GenericGroup
                    && key == AppSettings::DeviceNameKey && ipDirect)
                    ipDirect->setDeviceName(value.toString());
            });
    ipDirect->startServer();

    connect(sessionManager, &SessionManager::notifyConnection, this, &NetworkUtilPrivate::handleConnectStatus);
    connect(sessionManager, &SessionManager::notifyTransChanged, this, &NetworkUtilPrivate::handleTransChanged);
    connect(sessionManager, &SessionManager::notifyAsyncRpcResult, this, &NetworkUtilPrivate::handleAsyncRpcResult);
}

NetworkUtilPrivate::~NetworkUtilPrivate()
{
    DLOG << "NetworkUtilPrivate destructor";
    if (ipDirectRequestDialog) {
        ipDirectRequestDialog->hide();
        ipDirectRequestDialog->deleteLater();
    }
    for (const auto &dialog : ipDirectPromptDialogs) {
        if (dialog) {
            dialog->hide();
            dialog->deleteLater();
        }
    }
    ipDirectPromptDialogs.clear();
    if (ipDirect) {
        ipDirect->cancelRequest();
        ipDirect->stopServer();
        ipDirect.reset();
    }

    // Tear the tunnel down while the session manager is still alive, and stop
    // it from trying to send CLOSE frames during shutdown.
    if (sessionManager)
        sessionManager->clearTunnelHandlers();

    if (tunnelManager) {
        tunnelManager->setSendHandler(nullptr);
        tunnelManager->stopAll();
    }
}

bool NetworkUtilPrivate::ensureTunnelPeer(const QString &ip)
{
    if (!tunnelManager || ip.isEmpty())
        return false;

    if (tunnelManager->peer().isEmpty())
        tunnelManager->setPeer(ip);

    return tunnelManager->peer() == ip;
}

void NetworkUtilPrivate::connectPeer(const QString &ip, IpDirect::RequestIntent intent)
{
    if (!sessionManager)
        return;
    // Paired peers authenticate with their pinned TLS certificate and never
    // prompt again. Only when the strict fingerprint TLS handshake fails do we
    // fall back to the restricted IP direct request channel.
    int logind = sessionManager->sessionConnectTrusted(ip, servePort);
    if (logind < 0) {
        DLOG << "Trusted session connect failed, trying IP direct request:" << ip.toStdString()
             << "intent:" << static_cast<int>(intent);
        startIpDirectRequest(ip, intent);
    } else if (logind > 0) {
        DLOG << "Already logged in, doing next combi request";
        q->doNextCombiRequest(ip);
    } else {
        DLOG << "Login status is 0, waiting for connection";
    }
}

void NetworkUtilPrivate::startIpDirectRequest(const QString &ip, IpDirect::RequestIntent intent)
{
    if (!ipDirect)
        return;
    if (ipDirectRequestDialog) {
        ipDirectRequestDialog->hide();
        ipDirectRequestDialog->deleteLater();
        ipDirectRequestDialog.clear();
    }
    ipDirectRequestIp = ip;
    ipDirectIntent = intent;
    QString deviceName = ConfigManager::instance()->appAttribute(
            AppSettings::GenericGroup, AppSettings::DeviceNameKey).toString();
    if (deviceName.isEmpty())
        deviceName = QHostInfo::localHostName();
    ipDirect->requestConnection(
            ip, IpDirect::kDefaultPort, deviceName,
            [this](const QString &address, const QString &serverDeviceName, const QString &sas) {
                QMetaObject::invokeMethod(this, [this, address, serverDeviceName, sas]() {
                    handleIpDirectChallenge(address, serverDeviceName, sas);
                }, Qt::QueuedConnection);
            },
            [this](const IpDirect::Coordinator::RequestResult &result) {
                QMetaObject::invokeMethod(this, [this, result]() {
                    handleIpDirectResult(result);
                }, Qt::QueuedConnection);
            },
            intent);
}

void NetworkUtilPrivate::showIpDirectPrompt(const IpDirect::Coordinator::PromptInfo &info)
{
    // Cooperation and file transfer use the regular request notification as
    // the single first-connection confirmation. Only IP search keeps the
    // dedicated IP direct prompt.
    if (info.intent == IpDirect::RequestIntent::Cooperation
        || info.intent == IpDirect::RequestIntent::FileTransfer) {
        deferredProtocolPrompts.insert(info.requestId, info);
        if (info.intent == IpDirect::RequestIntent::Cooperation) {
            ShareHelper::instance()->notifyIpDirectRequest(
                    info.deviceName, info.sourceIp,
                    QString::fromUtf8(info.clientFingerprint), info.sas, info.requestId);
        } else {
            TransferHelper::instance()->notifyIpDirectRequest(
                    info.deviceName, info.sourceIp, info.sas, info.requestId);
        }
        return;
    }

    auto *dialog = new IpDirectDialog(CooperationUtil::instance()->mainWindowWidget());
    dialog->showPrompt(info.sourceIp, info.deviceName, info.sas, info.timeoutMs);
    ipDirectPromptDialogs.insert(info.requestId, dialog);
    const QByteArray requestId = info.requestId;
    connect(dialog, &IpDirectDialog::accepted, this, [this, requestId]() {
        if (ipDirect)
            ipDirect->respond(requestId, true);
    });
    connect(dialog, &IpDirectDialog::rejected, this, [this, requestId]() {
        if (ipDirect)
            ipDirect->respond(requestId, false);
    });
    connect(dialog, &IpDirectDialog::timedOut, this, [this, requestId]() {
        if (ipDirect)
            ipDirect->rejectRequest(requestId, IpDirect::RejectReason::Timeout);
    });
}

void NetworkUtilPrivate::closeIpDirectPrompt(const QByteArray &requestId)
{
    auto it = ipDirectPromptDialogs.find(requestId);
    if (it == ipDirectPromptDialogs.end())
        return;
    if (it.value()) {
        it.value()->hide();
        it.value()->deleteLater();
    }
    ipDirectPromptDialogs.erase(it);
}

void NetworkUtilPrivate::handleIpDirectChallenge(const QString &address,
                                                 const QString &serverDeviceName,
                                                 const QString &sas)
{
    if (address != ipDirectRequestIp)
        return;
    // For cooperation and file transfer the existing waiting dialog of the
    // business flow stays on screen and shows the same SAS for comparison; the
    // dedicated IP direct dialog is only for IP search.
    if (ipDirectIntent == IpDirect::RequestIntent::Cooperation) {
        DLOG << "IP direct handshake in progress, showing verification code in cooperation wait dialog";
        ShareHelper::instance()->setIpDirectVerificationCode(sas);
        return;
    }
    if (ipDirectIntent == IpDirect::RequestIntent::FileTransfer) {
        DLOG << "IP direct handshake in progress, showing verification code in transfer wait dialog";
        TransferHelper::instance()->setIpDirectVerificationCode(sas);
        return;
    }
    if (!ipDirectRequestDialog) {
        ipDirectRequestDialog = new IpDirectDialog(CooperationUtil::instance()->mainWindowWidget());
        connect(ipDirectRequestDialog, &IpDirectDialog::canceled, this, [this]() {
            if (ipDirect)
                ipDirect->cancelRequest(ipDirectRequestIp);
        });
        connect(ipDirectRequestDialog, &IpDirectDialog::timedOut, this, [this]() {
            if (ipDirect)
                ipDirect->cancelRequest(ipDirectRequestIp);
        });
    }
    ipDirectRequestDialog->showWaiting(serverDeviceName, address, sas, kPromptDecisionTimeoutMs);
}

void NetworkUtilPrivate::resetPendingRequest(IpDirect::RequestIntent intent)
{
    if (q && q->_nextCombi.second == ipDirectRequestIp)
        q->_nextCombi = { 0, QString() };
    if (intent == IpDirect::RequestIntent::Cooperation) {
        ShareHelper::instance()->cancelPendingRequest();
    } else if (intent == IpDirect::RequestIntent::FileTransfer) {
        TransferHelper::instance()->cancelPendingRequest();
    }
}

void NetworkUtilPrivate::finishIpDirectSearch()
{
    DLOG << "Finishing IP search without result";
    pendingIpSearch = false;
    if (q && q->_nextCombi.first == APPLY_INFO)
        q->_nextCombi = { 0, QString() };
    // handleIpDirectResult always runs on the GUI thread (queued from the
    // Coordinator callback), so notify the discovery UI directly.
    if (auto *discover = DiscoverController::instance())
        discover->finishSearchWithoutResult();
}

void NetworkUtilPrivate::finishPendingSearchIfNeeded()
{
    if (!pendingIpSearch)
        return;
    DLOG << "Finishing pending IP search after login/info failure";
    finishIpDirectSearch();
}

void NetworkUtilPrivate::showProtocolHandshakeFailure(IpDirect::RequestIntent intent,
                                                       const QString &ip,
                                                       const QString &deviceName,
                                                       IpDirect::RejectReason reason)
{
    if (q && q->_nextCombi.second == ip)
        q->_nextCombi = { 0, QString() };
    const QString name = deviceName.isEmpty() ? ip : deviceName;
    const QString message = IpDirectDialog::rejectReasonText(reason, name);
    if (intent == IpDirect::RequestIntent::Cooperation) {
        ShareHelper::instance()->showProtocolHandshakeFailure(message);
    } else if (intent == IpDirect::RequestIntent::FileTransfer) {
        TransferHelper::instance()->showProtocolHandshakeFailure(message);
    }
}

void NetworkUtilPrivate::handleIpDirectResult(const IpDirect::Coordinator::RequestResult &result)
{
    if (ipDirectRequestDialog) {
        ipDirectRequestDialog->hide();
        ipDirectRequestDialog->deleteLater();
        ipDirectRequestDialog.clear();
    }
    const QString ip = result.targetAddress;
    const IpDirect::RequestIntent effectiveIntent = result.intent;
    const bool isProtocolRequest =
            effectiveIntent == IpDirect::RequestIntent::Cooperation
            || effectiveIntent == IpDirect::RequestIntent::FileTransfer;
    if (result.accepted) {
        // Both peers now pin each other's certificate. Retry the normal
        // strict-TLS session with certificate login; the target accepts it
        // because it pinned our fingerprint before returning Accept.
        int logind = sessionManager ? sessionManager->sessionConnectTrusted(ip, servePort) : -1;
        if (logind < 0) {
            if (isProtocolRequest) {
                showProtocolHandshakeFailure(effectiveIntent, ip, result.serverDeviceName,
                                              IpDirect::RejectReason::ConnectionFailed);
            } else {
                auto *dialog = new IpDirectDialog(CooperationUtil::instance()->mainWindowWidget());
                connect(dialog, &IpDirectDialog::acknowledged, dialog, &QObject::deleteLater);
                dialog->showRejected(IpDirect::RejectReason::ConnectionFailed, result.serverDeviceName);
                finishIpDirectSearch();
            }
        } else if (logind > 0) {
            q->doNextCombiRequest(ip);
        }
        return;
    }
    if (isProtocolRequest) {
        if (result.reason == IpDirect::RejectReason::Canceled)
            resetPendingRequest(effectiveIntent);
        else
            showProtocolHandshakeFailure(effectiveIntent, ip, result.serverDeviceName,
                                          result.reason);
        return;
    }
    if (result.reason == IpDirect::RejectReason::Canceled) {
        finishIpDirectSearch();
        return;
    }
    auto *dialog = new IpDirectDialog(CooperationUtil::instance()->mainWindowWidget());
    connect(dialog, &IpDirectDialog::acknowledged, dialog, &QObject::deleteLater);
    dialog->showRejected(result.reason,
                         result.serverDeviceName.isEmpty() ? ip : result.serverDeviceName);
    finishIpDirectSearch();
}

bool NetworkUtilPrivate::respondProtocolRequest(const QByteArray &requestId, bool accept)
{
    auto it = deferredProtocolPrompts.find(requestId);
    if (it == deferredProtocolPrompts.end()) {
        WLOG << "No deferred protocol request for id";
        return false;
    }
    const IpDirect::Coordinator::PromptInfo info = it.value();
    if (!ipDirect || !ipDirect->respond(requestId, accept)) {
        deferredProtocolPrompts.remove(requestId);
        WLOG << "Failed to resolve IP direct handshake request";
        return false;
    }
    deferredProtocolPrompts.remove(requestId);
    if (accept) {
        grantProtocolRequest(info.sourceIp, info.clientFingerprint, info.intent);
        DLOG << "Accepted deferred protocol request from:" << info.sourceIp.toStdString()
             << "intent:" << static_cast<int>(info.intent);
    } else {
        DLOG << "Rejected deferred protocol request from:" << info.sourceIp.toStdString()
             << "intent:" << static_cast<int>(info.intent);
    }
    return true;
}

namespace {
QString normalizedFingerprint(const QString &fingerprint)
{
    return fingerprint.trimmed().toLower();
}
}   // namespace

bool NetworkUtilPrivate::rejectProtocolRequest(const QByteArray &requestId,
                                                IpDirect::RejectReason reason)
{
    auto it = deferredProtocolPrompts.find(requestId);
    const IpDirect::Coordinator::PromptInfo info =
            it != deferredProtocolPrompts.end()
            ? it.value()
            : IpDirect::Coordinator::PromptInfo {};
    if (it != deferredProtocolPrompts.end())
        deferredProtocolPrompts.remove(requestId);
    if (!ipDirect || !ipDirect->rejectRequest(requestId, reason)) {
        WLOG << "Failed to reject IP direct handshake request";
        return false;
    }
    DLOG << "Rejected deferred protocol request from:" << info.sourceIp.toStdString()
         << "intent:" << static_cast<int>(info.intent)
         << "reason:" << static_cast<int>(reason);
    return true;
}

void NetworkUtilPrivate::grantProtocolRequest(const QString &ip, const QByteArray &fingerprint,
                                               IpDirect::RequestIntent intent)
{
    const QString key = normalizedFingerprint(QString::fromLatin1(fingerprint));
    if (key.isEmpty())
        return;
    const qint64 now = steadyNowMs();
    for (auto grantIt = protocolRequestGrants.begin();
         grantIt != protocolRequestGrants.end();) {
        if (grantIt.value().expiresAtMs <= now)
            grantIt = protocolRequestGrants.erase(grantIt);
        else
            ++grantIt;
    }
    ProtocolRequestGrant grant;
    grant.fingerprint = key;
    grant.intent = intent;
    grant.expiresAtMs = now + 60 * 1000;
    protocolRequestGrants.insert(key, grant);
    DLOG << "Granted one-time protocol request for peer certificate from:" << ip.toStdString()
         << "intent:" << static_cast<int>(intent);
}

bool NetworkUtilPrivate::consumeProtocolRequestGrant(const QString &fingerprint,
                                                      IpDirect::RequestIntent intent)
{
    const QString key = normalizedFingerprint(fingerprint);
    if (key.isEmpty())
        return false;
    auto it = protocolRequestGrants.find(key);
    if (it == protocolRequestGrants.end())
        return false;
    if (it.value().expiresAtMs <= steadyNowMs()) {
        protocolRequestGrants.erase(it);
        return false;
    }
    if (it.value().intent != intent)
        return false;
    protocolRequestGrants.erase(it);
    DLOG << "Consumed one-time protocol request for peer certificate intent:"
         << static_cast<int>(intent);
    return true;
}

void NetworkUtilPrivate::handleConnectStatus(int result, QString reason)
{
    DLOG << " connect status: " << result << " " << reason.toStdString();

    // Close tunnel streams only when the failed peer is the tunnel peer. Other
    // discovery/connect attempts must not tear down an active cooperation.
    // The reason may be the actual socket address instead of the advertised
    // one behind NAT.
    // -1 disconnected, -2 error, -3 pingout, 110/113 (POSIX errno) or 9/10/29
    // (uasio error values after mapping) for unreachable/timeout.
    const bool unreachable = result == 113 || result == 110
            || result == 9 || result == 10 || result == 29;
    if (tunnelManager && !tunnelManager->peer().isEmpty() && !reason.isEmpty()
        && (reason == tunnelManager->peer()
            || (!tunnelManager->peerRemote().isEmpty() && reason == tunnelManager->peerRemote()))
        && (result == -1 || result == -2 || result == -3 || unreachable)) {
        tunnelManager->onPeerDisconnected();
    }

    if (unreachable) {
        DLOG << "Host unreachable or timeout, adding search device";
        // host unreachable or timeout
        q->metaObject()->invokeMethod(DiscoverController::instance(),
                                      "addSearchDeivce",
                                      Qt::QueuedConnection,
                                      Q_ARG(QString, ""));
        return;
    }
    if (result == EX_NETWORK_PINGOUT) {
        DLOG << "Network pingout exception";
        // ping <-> pong timeout, network connection exception
        // 1. update the discovery list.
        q->metaObject()->invokeMethod(DiscoverController::instance(),
                                      "deviceLosted",
                                      Qt::QueuedConnection,
                                      Q_ARG(QString, reason));

        // 2. show UI if there is any doing job
        q->metaObject()->invokeMethod(ShareHelper::instance(),
                                      "onShareExcepted",
                                      Qt::QueuedConnection,
                                      Q_ARG(int, EX_NETWORK_PINGOUT),
                                      Q_ARG(QString, reason));
        // show UI for transfering
        q->metaObject()->invokeMethod(TransferHelper::instance(), "onTransferExcepted",
                                      Qt::QueuedConnection,
                                      Q_ARG(int, EX_NETWORK_PINGOUT),
                                      Q_ARG(QString, reason));
    } else if (result == -2) {
        // error hanppend
        DLOG << "connect error, reason = " << reason.toStdString();
    } else if (result == -1) {
        DLOG << "Disconnected";
        // disconnected
        q->metaObject()->invokeMethod(TransferHelper::instance(), "onConnectStatusChanged",
                                      Qt::QueuedConnection,
                                      Q_ARG(int, 0),
                                      Q_ARG(QString, reason),
                                      Q_ARG(bool, false));
#ifdef ENABLE_PHONE
        DLOG << "Phone enabled, handling mobile disconnect";
        //mobile
        DeviceInfoPointer info(new DeviceInfo(reason, QString()));
        q->metaObject()->invokeMethod(PhoneHelper::instance(), "onDisconnect",
                                      Qt::QueuedConnection,
                                      Q_ARG(DeviceInfoPointer, info));
#endif
    } else {
        DLOG << "Unknown connection status result:" << result;
    }
}

void NetworkUtilPrivate::handleTransChanged(int status, const QString &path, quint64 size)
{
    q->metaObject()->invokeMethod(TransferHelper::instance(),
                                  "onTransChanged",
                                  Qt::QueuedConnection,
                                  Q_ARG(int, status),
                                  Q_ARG(QString, path),
                                  Q_ARG(quint64, size));
}

void NetworkUtilPrivate::handleAsyncRpcResult(int32_t type, const QString response)
{
    picojson::value json_value;
    bool success = false;
    if (!response.isEmpty()) {
        std::string err = picojson::parse(json_value, response.toStdString());
        success = err.empty();
    }

    switch (type) {
    case APPLY_LOGIN: {
        DLOG << "Handling APPLY_LOGIN result";
        DLOG << "Login return: " << response.toStdString();
        if (success) {
            DLOG << "Login successful";
            LoginMessage login;
            login.from_json(json_value);

            QString ip = login.name.c_str();
            bool logined = !login.auth.empty();
            sessionManager->updateLoginStatus(ip, logined);
            if (!logined) {
                DLOG << "Login rejected";
                finishPendingSearchIfNeeded();
                break;
            }
            // next combi request
            q->doNextCombiRequest(ip);
        } else {
            DLOG << "Login failed";
            finishPendingSearchIfNeeded();
        }
        break;
    }
    case APPLY_INFO: {
        DLOG << "Handling APPLY_INFO result";
        DLOG << "Apply info return: " << response.toStdString();
        if (success) {
            DLOG << "Apply info successful";
            pendingIpSearch = false;
            ApplyMessage reply;
            reply.from_json(json_value);
            // update this device info to discovery list
            q->metaObject()->invokeMethod(DiscoverController::instance(),
                                          "addSearchDeivce",
                                          Qt::QueuedConnection,
                                          Q_ARG(QString, QString(reply.nick.c_str())));
        } else {
            DLOG << "Apply info failed";
            finishPendingSearchIfNeeded();
        }
        break;
    }
    case APPLY_TRANS: {
        DLOG << "Handling APPLY_TRANS result";
        q->metaObject()->invokeMethod(TransferHelper::instance(),
                                      "onConnectStatusChanged",
                                      Qt::QueuedConnection,
                                      Q_ARG(int, success ? 1 : 0),
                                      Q_ARG(QString, confirmTargetAddress),
                                      Q_ARG(bool, true));
        break;
    }
    case APPLY_SHARE: {
        DLOG << "Handling APPLY_SHARE result";
        if (!success) {
            DLOG << "Apply share failed";
            q->metaObject()->invokeMethod(ShareHelper::instance(),
                                          "handleConnectResult",
                                          Qt::QueuedConnection,
                                          Q_ARG(int, SHARE_CONNECT_UNABLE));
        } else {
            DLOG << "Apply share successful";
        }
        break;
    }
    default:
        LOG << "unkown rpc callback type: " << type << " response:" << response.toStdString();
        DLOG << "Unknown RPC callback type:" << type;
        break;
    }
}

NetworkUtil::NetworkUtil(QObject *parent)
    : QObject(parent),
      d(new NetworkUtilPrivate(this))
{
    DLOG << "NetworkUtil constructor";
}

NetworkUtil::~NetworkUtil()
{
    DLOG << "NetworkUtil destructor";
}

NetworkUtil *NetworkUtil::instance()
{
    DLOG << "Getting NetworkUtil instance";
    static NetworkUtil ins;
    return &ins;
}

void NetworkUtil::updateStorageConfig(const QString &value)
{
    DLOG << "Updating storage config to:" << value.toStdString();
    d->sessionManager->setStorageRoot(value);
    d->storageRoot = value;

}

void NetworkUtil::setStorageFolder(const QString &folder)
{
    DLOG << "Setting storage folder:" << folder.toStdString();
    d->storageFolder = folder;
}

QString NetworkUtil::getStorageFolder() const
{
    QString path = d->storageRoot + QDir::separator() + d->storageFolder;
    DLOG << "Getting storage folder path:" << path.toStdString();
    return path;
}

QString NetworkUtil::getConfirmTargetAddress() const
{
    return d->confirmTargetAddress;
}

QString NetworkUtil::pairingPin() const
{
    return d->pairingPin;
}

void NetworkUtil::trySearchDevice(const QString &ip)
{
    DLOG << "searching " << ip.toStdString();

    _nextCombi.first = APPLY_INFO;
    _nextCombi.second = ip;
    d->pendingIpSearch = true;
    d->connectPeer(ip, intentForCombiType(_nextCombi.first));
}

void NetworkUtil::pingTarget(const QString &ip)
{
    // session connect by async, handle status in callback
    d->sessionManager->sessionPing(ip, d->servePort);
}

void NetworkUtil::reqTargetInfo(const QString &ip)
{
    DLOG << "Requesting target info for IP:" << ip.toStdString();
    DLOG << "Sending info apply";
    ApplyMessage msg;
    msg.flag = ASK_QUIET;
    msg.host = ip.toStdString();
    msg.nick = deviceInfoStr().toStdString();
    QString jsonMsg = msg.as_json().serialize().c_str();
    d->sessionManager->sendRpcRequest(ip, APPLY_INFO, jsonMsg);
    // handle callback result in handleAsyncRpcResult
}

void NetworkUtil::disconnectRemote(const QString &ip)
{
    d->sessionManager->sessionDisconnect(ip);
}

void NetworkUtil::doNextCombiRequest(const QString &ip)
{
    DLOG << "Doing next combi request for IP:" << ip.toStdString();
    auto type = _nextCombi.first;
    auto comip = _nextCombi.second;
    if (type <= 0) {
        DLOG << "Next combi type is not positive, returning";
        return;
    }

    switch (type) {
    case APPLY_INFO:
        DLOG << "Next combi type is APPLY_INFO";
        reqTargetInfo(comip);
        break;
    case APPLY_TRANS:
        DLOG << "Next combi type is APPLY_TRANS";
        sendTransApply(comip);
        break;
    case APPLY_SHARE:
        DLOG << "Next combi type is APPLY_SHARE";
        sendShareApply(comip);
        break;
    default:
        WLOG << "unkown next combi type: " << type;
        break;
    }
    //reset
    _nextCombi.first = 0;
    _nextCombi.second = "";
}

void NetworkUtil::tryTransApply(const QString &ip)
{
    _nextCombi.first = APPLY_TRANS;
    _nextCombi.second = ip;
    d->connectPeer(ip, intentForCombiType(_nextCombi.first));
}

void NetworkUtil::sendTransApply(const QString &ip)
{
    DLOG << "Sending transfer apply for IP:" << ip.toStdString();
    auto deviceName = CooperationUtil::deviceInfo().value(AppSettings::DeviceNameKey).toString();
    DLOG << "Sending transfer apply via session manager";
    // update the target address
    d->confirmTargetAddress = ip;
    d->peerTransTunnel.store(false);

    // send transfer apply, and async handle in RPC recv
    ApplyMessage msg;
    msg.flag = ASK_NEEDCONFIRM;
    msg.nick = deviceName.toStdString();   // user define nice name
    msg.host = deepin_cross::CommonUitls::getIpForTarget(ip);
    msg.tunnel = d->tunnelManager != nullptr;   // this peer can use the tunnel
    QString jsonMsg = msg.as_json().serialize().c_str();
    d->sessionManager->sendRpcRequest(ip, APPLY_TRANS, jsonMsg);
}

void NetworkUtil::tryShareApply(const QString &ip, const QString &selfprint)
{
    _nextCombi.first = APPLY_SHARE;
    _nextCombi.second = ip;

    _selfFingerPrint = selfprint;

    d->connectPeer(ip, intentForCombiType(_nextCombi.first));
}

void NetworkUtil::sendShareApply(const QString &ip)
{
    DLOG << "Sending share apply for IP:" << ip.toStdString();
    DeviceInfoPointer selfinfo = DiscoverController::selfInfo();
    DLOG << "Sending share apply via session manager";
    // update the target address
    d->confirmTargetAddress = ip;

    // session connect and then send rpc request
    ApplyMessage msg;
    msg.flag = ASK_NEEDCONFIRM;
    msg.nick = selfinfo->deviceName().toStdString();
    msg.host = deepin_cross::CommonUitls::getIpForTarget(ip);
    msg.fingerprint = _selfFingerPrint.toStdString();   // send self fingerprint
    msg.tunnel = true;   // this build supports the reverse tunnel
    QString jsonMsg = msg.as_json().serialize().c_str();
    d->sessionManager->sendRpcRequest(ip, APPLY_SHARE, jsonMsg);
}

void NetworkUtil::sendDisconnectShareEvents(const QString &ip)
{
    DLOG << "Sending disconnect share events for IP:" << ip.toStdString();
    DeviceInfoPointer selfinfo = DiscoverController::selfInfo();
    if (ip == d->confirmTargetAddress) {
        DLOG << "IP matches confirmTargetAddress, sending RPC request";
        // session connect and then send rpc request
        ApplyMessage msg;
        msg.flag = ASK_NEEDCONFIRM;
        msg.nick = selfinfo->deviceName().toStdString();
        msg.host = deepin_cross::CommonUitls::getIpForTarget(ip);
        QString jsonMsg = msg.as_json().serialize().c_str();
        d->sessionManager->sendRpcRequest(ip, APPLY_SHARE_STOP, jsonMsg);
    } else {
        DLOG << "Ignoring disconnect share events for unconfirmed target:" << ip.toStdString();
    }
}

void NetworkUtil::replyTransRequest(bool agree, const QString &targetIp)
{
    DLOG << "Replying transfer request, agree:" << agree << "target IP:" << targetIp.toStdString();
    if (d->confirmTargetAddress == targetIp) {
        DLOG << "Confirm target address matches, sending RPC request";
        // send transfer reply, skip result
        ApplyMessage msg;
        msg.flag = agree ? REPLY_ACCEPT : REPLY_REJECT;
        msg.host = deepin_cross::CommonUitls::getIpForTarget(targetIp);
        // Tell the sender whether this side can serve the reverse tunnel.
        // Selecting the peer happens here on the GUI thread.
        msg.tunnel = agree && d->transTunnelOffered.load()
                && d->ensureTunnelPeer(targetIp);
        QString jsonMsg = msg.as_json().serialize().c_str();

        // _confirmTargetAddress
        d->sessionManager->sendRpcRequest(d->confirmTargetAddress, APPLY_TRANS_RESULT, jsonMsg);

        d->sessionManager->updateSaveFolder(d->storageFolder);
    } else {
        DLOG << "Ignoring transfer reply for unconfirmed target:" << targetIp.toStdString();
    }
}

void NetworkUtil::replyShareRequest(bool agree, const QString &selfprint, const QString &targetIp,
                                    bool tunnelSupported)
{
    DLOG << "Replying share request, agree:" << agree << "selfprint:" << selfprint.toStdString()
         << "target IP:" << targetIp.toStdString() << "tunnel:" << tunnelSupported;
    if (d->confirmTargetAddress == targetIp) {
        DLOG << "Confirm target address matches, sending RPC request";
        // send transfer reply, skip result
        ApplyMessage msg;
        msg.flag = agree ? REPLY_ACCEPT : REPLY_REJECT;
        msg.host = deepin_cross::CommonUitls::getIpForTarget(targetIp);
        msg.fingerprint = selfprint.toStdString();   // send self fingerprint
        msg.tunnel = tunnelSupported;
        QString jsonMsg = msg.as_json().serialize().c_str();

        // _confirmTargetAddress
        d->sessionManager->sendRpcRequest(d->confirmTargetAddress, APPLY_SHARE_RESULT, jsonMsg);
    } else {
        DLOG << "Ignoring share reply for unconfirmed target:" << targetIp.toStdString();
    }
}

void NetworkUtil::sendMeshReady(const QString &ip)
{
    DLOG << "Sending cooperation ready to:" << ip.toStdString();
    ApplyMessage msg;
    msg.flag = DO_DONE;
    msg.host = deepin_cross::CommonUitls::getIpForTarget(ip);
    msg.port = UNI_SHARE_SERVER_PORT;
    msg.tunnel = true;
    QString jsonMsg = msg.as_json().serialize().c_str();
    d->sessionManager->sendRpcRequest(ip, APPLY_MESH_READY, jsonMsg);
}

void NetworkUtil::setTunnelPeer(const QString &ip)
{
    if (d->tunnelManager)
        d->tunnelManager->setPeer(ip);
}

quint16 NetworkUtil::startTunnelForward(const QString &serviceId)
{
    return d->tunnelManager ? d->tunnelManager->startLocalForward(serviceId) : 0;
}

void NetworkUtil::stopTunnels()
{
    if (d->tunnelManager)
        d->tunnelManager->stopAll();
}

bool NetworkUtil::isTunnelForwarding() const
{
    return d->tunnelManager && d->tunnelManager->isForwarding();
}

void NetworkUtil::replyShareRequestBusy(const QString &targetIp)
{
    WLOG << "Replying share request with BUSY status to:" << targetIp.toStdString();

    // 直接发送忙碌拒绝消息
    ApplyMessage msg;
    msg.flag = REPLY_REJECT;
    msg.nick = "BUSY_COOPERATING"; // Special marker for busy status
    msg.host = deepin_cross::CommonUitls::getIpForTarget(targetIp);
    msg.fingerprint = ""; // No fingerprint needed for busy response
    QString jsonMsg = msg.as_json().serialize().c_str();

    d->sessionManager->sendRpcRequest(targetIp, APPLY_SHARE_RESULT, jsonMsg);
    WLOG << "Sent BUSY_COOPERATING rejection to:" << targetIp.toStdString();
}

void NetworkUtil::cancelApply(const QString &type, const QString &targetIp)
{
    DLOG << "Canceling apply, type:" << type.toStdString() << "target IP:" << targetIp.toStdString();
    if (d->ipDirect && d->ipDirectRequestIp == targetIp && d->ipDirect->isRequesting()) {
        DLOG << "Canceling pending IP direct request for:" << targetIp.toStdString();
        d->ipDirect->cancelRequest(targetIp);
    }
    if (d->confirmTargetAddress == targetIp) {
        DLOG << "Confirm target address matches, sending RPC request";
        ApplyMessage msg;
        msg.nick = type.toStdString();
        QString jsonMsg = msg.as_json().serialize().c_str();
        d->sessionManager->sendRpcRequest(d->confirmTargetAddress, APPLY_CANCELED, jsonMsg);
    } else {
        DLOG << "Ignoring cancel apply for unconfirmed target:" << targetIp.toStdString();
    }
}

void NetworkUtil::cancelTrans(const QString &targetIp)
{
    DLOG << "Canceling transfer for IP:" << targetIp.toStdString();
    if (d->confirmTargetAddress == targetIp) {
        DLOG << "Confirm target address matches, canceling sync file";
        d->sessionManager->cancelSyncFile(d->confirmTargetAddress);
    } else {
        DLOG << "Ignoring cancel transfer for unconfirmed target:" << targetIp.toStdString();
    }
}

void NetworkUtil::doSendFiles(const QStringList &fileList, const QString &targetIp)
{
    DLOG << "Sending files to IP:" << targetIp.toStdString();
    if (d->confirmTargetAddress == targetIp) {
        DLOG << "Confirm target address matches, sending files via session manager";
        int ranport = deepin_cross::CommonUitls::getAvailablePort();
        // Use the reverse tunnel only when the receiver accepted it, and only
        // for the peer that currently owns the tunnel (an active cooperation
        // session with another device stays untouched).
        const bool useTunnel = d->peerTransTunnel.load() && d->ensureTunnelPeer(targetIp);
        d->sessionManager->sendFiles(d->confirmTargetAddress, ranport, fileList, useTunnel);
    } else {
        DLOG << "Ignoring send files for unconfirmed target:" << targetIp.toStdString();
    }
}

bool NetworkUtil::isCurrentlyCooperating()
{
    auto server = ShareCooperationServiceManager::instance()->server();
    auto client = ShareCooperationServiceManager::instance()->client();
    bool serverRunning = server && server->isRunning();
    bool clientRunning = client && client->isRunning();
    bool isCooperating = serverRunning || clientRunning;

    DLOG << "NetworkUtil cooperation status check - serverRunning:" << serverRunning
         << " clientRunning:" << clientRunning;
    return isCooperating;
}

bool NetworkUtil::respondProtocolRequest(const QByteArray &requestId, bool accept)
{
    return d->respondProtocolRequest(requestId, accept);
}

bool NetworkUtil::rejectProtocolRequest(const QByteArray &requestId,
                                        IpDirect::RejectReason reason)
{
    return d->rejectProtocolRequest(requestId, reason);
}

bool NetworkUtil::consumeProtocolRequestGrant(const QString &fingerprint,
                                               IpDirect::RequestIntent intent)
{
    return d->consumeProtocolRequestGrant(fingerprint, intent);
}

QString NetworkUtil::deviceInfoStr()
{
    auto infomap = CooperationUtil::deviceInfo();

    // 将QVariantMap转换为QJsonDocument转换为QString
    QJsonDocument jsonDocument = QJsonDocument::fromVariant(infomap);
    QString jsonString = jsonDocument.toJson(QJsonDocument::Compact);

    return jsonString;
}

void NetworkUtil::stop()
{
    DLOG << "Stopping NetworkUtil";
    d->deferredProtocolPrompts.clear();
    d->protocolRequestGrants.clear();
    if (d->tunnelManager) {
        d->tunnelManager->stopAll();
        d->tunnelManager->setPeer(QString());
    }

    metaObject()->invokeMethod(TransferHelper::instance(),
                               "closeAllNotifications",
                               Qt::QueuedConnection);

    // Disconnect current target if exists
    if (!d->confirmTargetAddress.isEmpty()) {
        DLOG << "Disconnecting current target:" << d->confirmTargetAddress.toStdString();
        disconnectRemote(d->confirmTargetAddress);
        d->confirmTargetAddress.clear();
    }

}
