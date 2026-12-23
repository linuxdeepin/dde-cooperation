// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "transferhelper.h"
#include "transferhelper_p.h"
#include "configs/settings/configmanager.h"
#include "utils/cooperationutil.h"
#include "utils/historymanager.h"
#include "net/networkutil.h"
#include "net/cooconstrants.h"

#include "common/constant.h"
#include "common/commonutils.h"

#include <QDesktopServices>
#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTime>
#include <QProcess>
#include <QRegularExpression>
#include <QHostAddress>

#ifdef __linux__
#    include "base/reportlog/reportlogmanager.h"
#    include <QDBusInterface>
#    include <QDBusReply>
#endif

using ButtonStateCallback = std::function<bool(const QString &, const DeviceInfoPointer)>;
using ClickedCallback = std::function<void(const QString &, const DeviceInfoPointer)>;
Q_DECLARE_METATYPE(ButtonStateCallback)
Q_DECLARE_METATYPE(ClickedCallback)

inline constexpr int TransferJobStartId = 1000;

inline constexpr char HistoryButtonId[] { "history-button" };
inline constexpr char TransferButtonId[] { "transfer-button" };

inline constexpr char NotifyCancelAction[] { "cancel" };
inline constexpr char NotifyRejectAction[] { "reject" };
inline constexpr char NotifyAcceptAction[] { "accept" };
inline constexpr char NotifyCloseAction[] { "close" };
inline constexpr char NotifyViewAction[] { "view" };

using TransHistoryInfo = QMap<QString, QString>;
Q_GLOBAL_STATIC(TransHistoryInfo, transHistory)

#ifdef __linux__
inline constexpr char Khistory[] { "history" };
inline constexpr char Ksend[] { "send" };
#else
inline constexpr char Khistory[] { ":/icons/deepin/builtin/texts/history_18px.svg" };
inline constexpr char Ksend[] { ":/icons/deepin/builtin/texts/send_18px.svg" };
#endif

using namespace deepin_cross;
using namespace cooperation_core;

namespace {
QString safeStorageFolderName(const QString &nick, const QString &ip)
{
    QString name;
    for (const QChar &ch : nick) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('-') || ch == QLatin1Char('_')
            || ch == QLatin1Char(' ') || ch == QLatin1Char('.')) {
            name.append(ch);
        }
    }
    while (name.contains(QStringLiteral("..")))
        name.replace(QStringLiteral(".."), QStringLiteral("."));
    while (name.startsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char('.')))
        name.remove(name.startsWith(QLatin1Char('.')) ? 0 : name.size() - 1, 1);
    name = name.trimmed();
    if (name.isEmpty())
        name = QStringLiteral("unknown");
    if (name.size() > 40)
        name = name.left(40);

    const QHostAddress address(ip);
    const QString safeIp = address.protocol() == QAbstractSocket::IPv4Protocol
            ? address.toString()
            : QStringLiteral("peer");
    return name + QLatin1Char('(') + safeIp + QLatin1Char(')');
}
}   // namespace

TransferHelperPrivate::TransferHelperPrivate(TransferHelper *qq)
    : QObject(qq),
      q(qq)
{
    DLOG << "TransferHelperPrivate constructor";
    *transHistory = HistoryManager::instance()->getTransHistory();
    connect(HistoryManager::instance(), &HistoryManager::transHistoryUpdated, q,
            [] {
                *transHistory = HistoryManager::instance()->getTransHistory();
            });

    initConnect();
    DLOG << "TransferHelperPrivate initialized";
}

TransferHelperPrivate::~TransferHelperPrivate()
{
    DLOG << "TransferHelperPrivate destructor";
    if (dialog) {
        dialog->deleteLater();
        dialog = nullptr;
    }
    if (notice) {
        notice->deleteLater();
        notice = nullptr;
    }
    transHistory->clear();
}

void TransferHelperPrivate::initConnect()
{
    DLOG << "Initializing NoticeUtil";
    notice = new NoticeUtil(q);
    connect(notice, &NoticeUtil::onConfirmTimeout, q, &TransferHelper::onVerifyTimeout);
    connect(notice, &NoticeUtil::ActionInvoked, q, &TransferHelper::onActionTriggered);

    confirmTimer.setInterval(kConfirmRequestTimeoutMs);
    confirmTimer.setSingleShot(true);
    connect(&confirmTimer, &QTimer::timeout, q, &TransferHelper::onVerifyTimeout);

    connect(transDialog(), &CooperationTransDialog::cancelApply, q, &TransferHelper::cancelTransferApply);
    connect(transDialog(), &CooperationTransDialog::cancel, q, [this] { q->onActionTriggered(NotifyCancelAction); });
    connect(transDialog(), &CooperationTransDialog::rejected, q, [this] { q->onActionTriggered(NotifyRejectAction); });
    connect(transDialog(), &CooperationTransDialog::accepted, q, [this] { q->onActionTriggered(NotifyAcceptAction); });
    connect(transDialog(), &CooperationTransDialog::viewed, q, [this] { q->onActionTriggered(NotifyViewAction); });
}

CooperationTransDialog *TransferHelperPrivate::transDialog()
{
    if (!dialog) {
        dialog = new CooperationTransDialog(CooperationUtil::instance()->mainWindowWidget());
        dialog->setModal(true);
    }

    return dialog;
}

void TransferHelperPrivate::reportTransferResult(bool result)
{
#ifdef __linux__
    QVariantMap map;
    map.insert("deliveryResult", result);
    ReportLogManager::instance()->commit(ReportAttribute::FileDelivery, map);
#endif
}

void TransferHelperPrivate::notifyMessage(const QString &body, const QStringList &actions, int expireTimeout,
                                          const QVariantMap &hitMap, bool replaceExisting)
{
    notice->notifyMessage(tr("File transfer"), body, actions, hitMap, expireTimeout, replaceExisting);
}

QVariantMap TransferHelperPrivate::createViewFileHints(const QString &path) {
    QVariantMap hints;
    QStringList commands{"xdg-open", path};
    hints["x-deepin-action-view"] = commands.join(",");
    return hints;
}

TransferHelper::TransferHelper(QObject *parent)
    : QObject(parent),
      d(new TransferHelperPrivate(this))
{
    DLOG << "TransferHelper constructor";
}

TransferHelper::~TransferHelper()
{
    DLOG << "TransferHelper destructor";
}

TransferHelper *TransferHelper::instance()
{
    DLOG << "Getting TransferHelper instance";
    static TransferHelper ins;
    return &ins;
}

void TransferHelper::registBtn()
{
    ClickedCallback clickedCb = TransferHelper::buttonClicked;
    ButtonStateCallback visibleCb = TransferHelper::buttonVisible;
    ButtonStateCallback clickableCb = TransferHelper::buttonClickable;
    QVariantMap historyInfo { { "id", HistoryButtonId },
                              { "description", tr("View transfer history") },
                              { "icon-name", Khistory },
                              { "location", 2 },
                              { "button-style", 0 },
                              { "clicked-callback", QVariant::fromValue(clickedCb) },
                              { "visible-callback", QVariant::fromValue(visibleCb) },
                              { "clickable-callback", QVariant::fromValue(clickableCb) } };

    QVariantMap transferInfo { { "id", TransferButtonId },
                               { "description", tr("Send files") },
                               { "icon-name", Ksend },
                               { "location", 3 },
                               { "button-style", 1 },
                               { "clicked-callback", QVariant::fromValue(clickedCb) },
                               { "visible-callback", QVariant::fromValue(visibleCb) },
                               { "clickable-callback", QVariant::fromValue(clickableCb) } };

    CooperationUtil::instance()->registerDeviceOperation(historyInfo);
    CooperationUtil::instance()->registerDeviceOperation(transferInfo);
}

void TransferHelper::sendFiles(const QString &ip, const QString &devName, const QStringList &fileList)
{
    d->who = devName;
    d->targetDeviceIp = ip;
    d->readyToSendFiles = fileList;
    
    if (fileList.isEmpty()) {
        WLOG << "No files to send";
        return;
    }

    if (!d->status.testAndSetRelease(TransferHelper::Idle, TransferHelper::Connecting)) {
        WLOG << "Transfer is not idle, cannot start new transfer. Current status:" << d->status.loadAcquire();
        d->status.storeRelease(TransferHelper::Idle);
        return;
    }

    d->role = Server;
    // send the transfer file RPC request
    NetworkUtil::instance()->tryTransApply(ip);

    DLOG << "Waiting for transfer confirmation";
    waitForConfirm();
}

TransferHelper::TransferStatus TransferHelper::transferStatus()
{
    return static_cast<TransferStatus>(d->status.loadAcquire());
}

void TransferHelper::buttonClicked(const QString &id, const DeviceInfoPointer info)
{
    QString ip = info->ipAddress();
    QString name = info->deviceName();
    LOG << "button clicked, button id: " << id.toStdString()
        << " ip: " << ip.toStdString()
        << " device name: " << name.toStdString();

    if (id == TransferButtonId) {
        QStringList selectedFiles = qApp->property("sendFiles").toStringList();
        if (selectedFiles.isEmpty())
            selectedFiles = QFileDialog::getOpenFileNames(qApp->activeWindow());

        if (selectedFiles.isEmpty()) {
            DLOG << "No files selected, returning";
            return;
        }

        if (qApp->property("onlyTransfer").toBool()) {
            DLOG << "onlyTransfer is true, sending command to local socket";
            // send command to local socket.
            QStringList msgs;
            // must be in the format of: <ip> <name> <files>
            msgs << "-f" << ip << name << selectedFiles;
            emit TransferHelper::instance()->deliverMessage(MainAppName, msgs);
            qApp->exit(0);
        } else {
            DLOG << "onlyTransfer is false, sending files";
            TransferHelper::instance()->sendFiles(ip, name, selectedFiles);
        }
    } else if (id == HistoryButtonId) {
        if (!transHistory->contains(ip))
            return;

        QDesktopServices::openUrl(QUrl::fromLocalFile(transHistory->value(ip)));
    }
}

bool TransferHelper::buttonVisible(const QString &id, const DeviceInfoPointer info)
{
    if (id == TransferButtonId) {
        switch (info->transMode()) {
        case DeviceInfo::TransMode::Everyone:
            return info->connectStatus() != DeviceInfo::Offline;
        case DeviceInfo::TransMode::OnlyConnected:
            return info->connectStatus() == DeviceInfo::Connected;
        default:
            return false;
        }
    }

    if (id == HistoryButtonId) {
        DLOG << "Button ID is HistoryButtonId";
        if (qApp->property("onlyTransfer").toBool()) {
            DLOG << "onlyTransfer is true, returning false";
            return false;
        }

        if (!transHistory->contains(info->ipAddress())) {
            DLOG << "Transfer history does not contain IP, returning false";
            return false;
        }

        bool exists = QFile::exists(transHistory->value(info->ipAddress()));
        if (!exists) {
            DLOG << "File does not exist, removing from history";
            HistoryManager::instance()->removeTransHistory(info->ipAddress());
        }

        return exists;
    }

    return true;
}

bool TransferHelper::buttonClickable(const QString &id, const DeviceInfoPointer info)
{
    Q_UNUSED(info)

    if (id == TransferButtonId)
        return TransferHelper::instance()->transferStatus() == Idle;

    return true;
}

void TransferHelper::onVerifyTimeout()
{
    DLOG << "Transfer verification timeout";
    d->isTransTimeout = true;
    if (d->status.loadAcquire() != TransferHelper::Confirming) {
        DLOG << "Not in confirming state, ignoring timeout";
        return;
    }

    d->status.storeRelease(Idle);
    d->transDialog()->showResultDialog(false, tr("The other party did not receive, the files failed to send"));
}

void TransferHelper::transferResult(bool result, const QString &msg)
{
    if (d->role != Server) {
        DLOG << "Role is not Server, closing notification";
        d->notice->closeNotification(); // close previous progress notification

        QStringList actions;
        if (result) {
            DLOG << "Transfer successful, adding view action";
            actions << NotifyViewAction << tr("View");
            auto hints = d->createViewFileHints(d->recvFilesSavePath);
            d->notifyMessage(msg, actions, -1, hints);
        } else {
            DLOG << "Transfer failed, showing message";
            QVariantMap hitMap { { "x-deepin-ShowInNotifyCenter", false } };
            d->notifyMessage(msg, {}, 3 * 1000, hitMap);
        }
        return;
    }

    d->transDialog()->showResultDialog(result, msg, d->role != Server);
    d->reportTransferResult(result);
}

void TransferHelper::updateProgress(int value, const QString &remainTime)
{
    // Check if transfer is still active before updating progress
    if (d->status.loadAcquire() != Transfering) {
        DLOG << "Transfer is not active (status:" << d->status.loadAcquire() << "), skipping progress update";
        return;
    }

    if (d->role != Server) {
        DLOG << "Role is not Server, updating notification";
        // 在通知中心中，如果通知内容包含“%”且actions中存在“cancel”，则不会在通知中心显示
        QStringList actions { NotifyCancelAction, tr("Cancel") };
        // dde-session-ui 5.7.2.2 版本后，支持设置该属性使消息不进通知中心
        QVariantMap hitMap { { "x-deepin-ShowInNotifyCenter", false } };
        QString msg(tr("File receiving %1% | Remaining time %2").arg(QString::number(value), remainTime));

        d->notifyMessage(msg, actions, 15 * 1000, hitMap, true);
        return;
    }

    QString title = d->role == Server ? tr("Sending files to \"%1\"") : tr("Receiving files from \"%1\"");

    title = title.arg(CommonUitls::elidedText(d->who, Qt::ElideMiddle, 15));
    d->transDialog()->showProgressDialog(title);
    d->transDialog()->updateProgress(value, remainTime);
}

void TransferHelper::onActionTriggered(const QString &action)
{
    DLOG << "Action triggered:" << action.toStdString();
    // clear transfer info
    d->transferInfo.clear();
    if (!d->ipDirectRequestId.isEmpty()) {
        const QByteArray requestId = d->ipDirectRequestId;
        const bool accept = (action == NotifyAcceptAction);
        DLOG << "Resolving first-connection IP direct transfer request, accept:" << accept;
        if (NetworkUtil::instance()->respondProtocolRequest(requestId, accept)) {
            d->ipDirectRequestId.clear();
            if (!accept) {
                d->who.clear();
                d->targetDeviceIp.clear();
            }
        } else {
            WLOG << "Failed to resolve first-connection IP direct transfer request";
            onIpDirectRequestFailed(requestId);
        }
        return;
    }
    if (action == NotifyCancelAction) {
        DLOG << "Action is NotifyCancelAction";
        cancelTransfer(true); // do UI first
        NetworkUtil::instance()->cancelTrans(d->targetDeviceIp);
    } else if (action == NotifyRejectAction) {
        DLOG << "Action is NotifyRejectAction";
        NetworkUtil::instance()->replyTransRequest(false, d->targetDeviceIp);
    } else if (action == NotifyAcceptAction) {
        DLOG << "Action is NotifyAcceptAction";
        d->role = Client;
        NetworkUtil::instance()->replyTransRequest(true, d->targetDeviceIp);
    } else if (action == NotifyCloseAction) {
        DLOG << "Action is NotifyCloseAction";
        d->notice->closeNotification();
    } else if (action == NotifyViewAction) {
        DLOG << "Action is NotifyViewAction";
        auto fileurl = d->recvFilesSavePath;
        if (fileurl.isEmpty()) {
            DLOG << "Received files save path is empty, getting from config";
            auto value = ConfigManager::instance()->appAttribute(AppSettings::GenericGroup, AppSettings::StoragePathKey);
            fileurl = value.isValid() ? value.toString() : QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        }
#ifdef __linux__
        // has been opened by notify center
        Q_UNUSED(fileurl)
#else
        // The Windows notification is drawn by the application, so the view
        // action has to open the file manager itself.
        openFileLocation(fileurl);
#endif
    } else {
        DLOG << "Unknown action:" << action.toStdString();
    }
}

TransferHelper::FileLocationMode TransferHelper::fileLocationMode(const QString &path)
{
    if (path.isEmpty())
        return NoLocation;

    const QFileInfo info(path);
    if (info.isDir())
        return OpenDirectory;
    if (info.exists())
        return SelectFile;
    return NoLocation;
}

QStringList TransferHelper::explorerSelectArguments(const QString &path)
{
    return { QStringLiteral("/select,") + QDir::toNativeSeparators(path) };
}

void TransferHelper::openFileLocation(const QString &path)
{
    DLOG << "Opening file location:" << path.toStdString();

    // 空路径或路径不存在: 任何平台都不打开
    const FileLocationMode mode = fileLocationMode(path);
    if (mode == NoLocation) {
        WLOG << "File location is empty or does not exist:" << path.toStdString();
        return;
    }

#ifdef __linux__
    QProcess::execute("dde-file-manager", QStringList() << path);
#else
    switch (mode) {
    case OpenDirectory:
        QDesktopServices::openUrl(QUrl::fromLocalFile(QDir::toNativeSeparators(path)));
        break;
    case SelectFile:
        // Select the received file in its folder.
        QProcess::startDetached("explorer.exe", explorerSelectArguments(path));
        break;
    default:
        break;
    }

    if (d->dialog)
        d->dialog->close();
#endif
}

void TransferHelper::notifyIpDirectRequest(const QString &nick, const QString &ip,
                                            const QString &sas, const QByteArray &requestId)
{
    DLOG << "Received first-connection transfer request from:"
         << ip.toStdString() << "device:" << nick.toStdString();
    if (!d->ipDirectRequestId.isEmpty()
        || d->status.loadAcquire() != TransferHelper::Idle) {
        WLOG << "Transfer is busy or already has a pending IP direct request, rejecting new request";
        NetworkUtil::instance()->respondProtocolRequest(requestId, false);
        return;
    }
    const auto storageFolder = safeStorageFolderName(nick, ip);
    NetworkUtil::instance()->setStorageFolder(storageFolder);
    d->who = nick;
    d->targetDeviceIp = ip;
    d->ipDirectRequestId = requestId;

    static QString msg(tr("\"%1\" send some files to you\nVerification code: %2"));
    QStringList actions { NotifyRejectAction, tr("Reject"),
                          NotifyAcceptAction, tr("Accept") };
    QVariantMap hitMap { { "x-deepin-ShowInNotifyCenter", false } };
    d->notifyMessage(msg.arg(CommonUitls::elidedText(nick, Qt::ElideMiddle, 25), sas),
                      actions, kConfirmRequestTimeoutMs, hitMap);

    const QByteArray pendingRequestId = requestId;
    QTimer::singleShot(kConfirmRequestTimeoutMs, this, [this, pendingRequestId]() {
        if (d->ipDirectRequestId != pendingRequestId)
            return;
        DLOG << "First-connection transfer request notification timed out";
        NetworkUtil::instance()->rejectProtocolRequest(pendingRequestId,
                                                       IpDirect::RejectReason::Timeout);
        onIpDirectRequestFailed(pendingRequestId);
    });
}

void TransferHelper::setIpDirectVerificationCode(const QString &sas)
{
    DLOG << "Showing IP direct verification code in transfer waiting dialog";
    d->transDialog()->setWaitVerificationCode(sas);
}

void TransferHelper::notifyTransferRequest(const QString &nick, const QString &ip,
                                            const QByteArray &peerFingerprint)
{
    DLOG << "request info: " << nick.toStdString() << ip.toStdString();
    const auto storageFolder = safeStorageFolderName(nick, ip);
    NetworkUtil::instance()->setStorageFolder(storageFolder);
    DLOG << "Set storage folder to:" << storageFolder.toStdString();

    static QString msg(tr("\"%1\" send some files to you"));
    d->who = nick;
    d->targetDeviceIp = ip;
    d->ipDirectRequestId.clear();

    DLOG << "Sending transfer request notification";
    const QString sessionFingerprint =
            QString::fromLatin1(peerFingerprint).trimmed().toLower();
    if (!sessionFingerprint.isEmpty()
        && d->status.loadAcquire() == TransferHelper::Idle
        && NetworkUtil::instance()->consumeProtocolRequestGrant(
                sessionFingerprint, IpDirect::RequestIntent::FileTransfer)) {
        DLOG << "IP direct handshake was accepted, auto-accepting transfer request";
        onActionTriggered(NotifyAcceptAction);
        return;
    }
    // Keep exactly two actions (Reject/Accept) so the confirmation matches
    // the cooperation request notification and the primary action is clear.
    QStringList actions { NotifyRejectAction, tr("Reject"),
                          NotifyAcceptAction, tr("Accept") };
    QVariantMap hitMap { { "x-deepin-ShowInNotifyCenter", false } };

    d->notifyMessage(msg.arg(CommonUitls::elidedText(nick, Qt::ElideMiddle, 25)), actions, kConfirmRequestTimeoutMs, hitMap);
}

void TransferHelper::cancelPendingRequest()
{
    DLOG << "Canceling pending transfer request after handshake failure";
    d->confirmTimer.stop();
    d->status.storeRelease(Idle);
    d->ipDirectRequestId.clear();
    d->readyToSendFiles.clear();
    d->who.clear();
    d->targetDeviceIp.clear();
    if (d->dialog)
        d->dialog->hide();
    if (d->notice) {
        d->notice->closeNotification();
        d->notice->resetNotifyId();
    }
}

void TransferHelper::showProtocolHandshakeFailure(const QString &message)
{
    DLOG << "Showing transfer handshake failure:" << message.toStdString();
    d->confirmTimer.stop();
    d->ipDirectRequestId.clear();
    d->status.storeRelease(Idle);
    d->readyToSendFiles.clear();
    d->who.clear();
    d->targetDeviceIp.clear();
    if (d->dialog)
        d->dialog->hide();
    transferResult(false, message);
}

void TransferHelper::onIpDirectRequestFailed(const QByteArray &requestId)
{
    if (d->ipDirectRequestId != requestId) {
        DLOG << "Ignoring IP direct failure for a stale transfer request";
        return;
    }
    cancelPendingRequest();
}

void TransferHelper::handleCancelTransferApply()
{
    static QString body(tr("The other party has cancelled the transfer request !"));
    QVariantMap hitMap { { "x-deepin-ShowInNotifyCenter", false } };
    d->notifyMessage(body, {}, 3 * 1000, hitMap);
}

void TransferHelper::onConnectStatusChanged(int result, const QString &msg, const bool isself)
{
    LOG << "connect status: " << result << " msg:" << msg.toStdString();
    if (result > 0) {
        DLOG << "Connection successful";
        if (!isself) {
            DLOG << "Not self connection, returning";
            return;
        }

        d->status.storeRelease(Confirming);
    } else {
        DLOG << "Connection failed";
        if (Idle == d->status.loadAcquire()) {
            DLOG << "Status is Idle, returning";
            return;
        }

        d->status.storeRelease(Idle);
        transferResult(false, tr("Connect to \"%1\" failed").arg(msg));
    }
}

void TransferHelper::onTransChanged(int status, const QString &path, quint64 size)
{
#ifdef QT_DEBUG
    // DLOG << "status: " << status << " path=" << path.toStdString();
#endif
    switch (status) {
    case TRANS_CANCELED:
        DLOG << "Transfer canceled by remote";
        cancelTransfer(false);
        break;
    case TRANS_EXCEPTION:
        DLOG << "Transfer exception occurred";
        // exception reason: "io_error" "net_error" "not_found" "fs_exception"
        d->status.storeRelease(Idle);
        if (path == "io_error") {
            WLOG << "IO error - insufficient storage space";
            transferResult(false, tr("Insufficient storage space, file delivery failed this time. Please clean up disk space and try again!"));
        } else if (path == "net_error") {
            WLOG << "Network error - connection lost";
            transferResult(false, tr("Network not connected, file delivery failed this time. Please connect to the network and try again!"));
        } else {
            WLOG << "Unknown transfer exception";
            transferResult(false, tr("File read/write exception"));
        }
        break;
    case TRANS_COUNT_SIZE:
        DLOG << "Transfer count size updated";
        // only update the total size while rpc notice
        d->transferInfo.totalSize = size;
        break;
    case TRANS_WHOLE_START:
        DLOG << "Transfer started successfully";
        d->status.storeRelease(Transfering);
        updateTransProgress(0);
        break;
    case TRANS_WHOLE_FINISH:
        DLOG << "Transfer completed successfully";
        d->status.storeRelease(Idle);
        if (d->role == Client) {
            DLOG << "Client role, setting received files save path";
            d->recvFilesSavePath = NetworkUtil::instance()->getStorageFolder();
            DLOG << "Files saved to:" << d->recvFilesSavePath.toStdString();
            HistoryManager::instance()->writeIntoTransHistory(NetworkUtil::instance()->getConfirmTargetAddress(), d->recvFilesSavePath);
        }
        transferResult(true, tr("File sent successfully"));
        break;
    case TRANS_INDEX_CHANGE:
        DLOG << "Transfer index changed to:" << path.toStdString();
        break;
    case TRANS_FILE_CHANGE:
        DLOG << "Current transfer file changed to:" << path.toStdString();
        break;
    case TRANS_FILE_SPEED: {
        DLOG << "Transfer file speed updated";
        d->transferInfo.transferSize += size;
        d->transferInfo.maxTimeS += 1;   // 每1秒收到此信息
        updateTransProgress(d->transferInfo.transferSize);

        // double speed = (static_cast<double>(size)) / (1024 * 1024); // 计算下载速度，单位为兆字节/秒
        // QString formattedSpeed = QString::number(speed, 'f', 2); // 格式化速度为保留两位小数的字符串
        // DLOG << "Transfer speed: " << formattedSpeed.toStdString() << " M/s";

    } break;
    case TRANS_FILE_DONE:
        DLOG << "File transfer completed:" << path.toStdString();
        break;
    default:
        DLOG << "Unknown transfer status:" << status;
        break;
    }
}

void TransferHelper::updateTransProgress(uint64_t current)
{
    DLOG << "Updating transfer progress, current:" << current << "total:" << d->transferInfo.totalSize;
    QTime time(0, 0, 0);
    if (d->transferInfo.totalSize < 1) {
        // the total has not been set.
        updateProgress(0, time.toString("hh:mm:ss"));
        return;
    }

    // 计算整体进度和预估剩余时间
    double value = static_cast<double>(current) / d->transferInfo.totalSize;
    int progressValue = static_cast<int>(value * 100);

    int remain_time;
    if (progressValue <= 0) {
        return;
    } else if (progressValue >= 100) {
        progressValue = 100;
        remain_time = 0;
    } else {
        remain_time = (d->transferInfo.maxTimeS * 100 / progressValue - d->transferInfo.maxTimeS);
    }
    time = time.addSecs(remain_time);

#ifdef QT_DEBUG
    // DLOG << "progressbar: " << progressValue << " remain_time=" << remain_time;
    // DLOG << "totalSize: " << d->transferInfo.totalSize << " transferSize=" << current;
#endif

    updateProgress(progressValue, time.toString("hh:mm:ss"));
}

void TransferHelper::waitForConfirm()
{
    d->isTransTimeout = false;
    d->transferInfo.clear();
    d->recvFilesSavePath.clear();

    // 超时处理
    d->confirmTimer.start();
    d->transDialog()->showWaitConfirmDialog();
}

void TransferHelper::accepted()
{
    if (!d->status.testAndSetRelease(Confirming, Transfering)) {
        d->status.storeRelease(Idle);
        return;
    }
    d->role = Server;
    d->status.storeRelease(Transfering);
    updateProgress(1, tr("calculating"));
    NetworkUtil::instance()->doSendFiles(d->readyToSendFiles, d->targetDeviceIp);
}

void TransferHelper::rejected()
{
    DLOG << "file transfer rejected >>> ";
    d->status.storeRelease(Idle);
    if (!d->isTransTimeout)
        transferResult(false, tr("The other party rejects your request"));
    d->transDialog()->hide();
}

void TransferHelper::cancelTransfer(bool click)
{
    if (Idle == d->status.loadAcquire()) {
        WLOG << "Transfer Idle, ignore cancel again!";
        return;
    }

    d->status.storeRelease(Idle);
    if (click) {
        // just hide dislog if user click cancel button
        d->transDialog()->hide();
    } else {
        transferResult(false, tr("The other party has canceled the file transfer"));
    }
}

void TransferHelper::cancelTransferApply()
{
    d->status.storeRelease(Idle);
    d->confirmTimer.stop();
    d->transDialog()->hide();
    NetworkUtil::instance()->cancelApply("transfer", d->targetDeviceIp);
}

void TransferHelper::onTransferExcepted(int type, const QString &remote)
{
    if (Idle == d->status.loadAcquire()) {
        WLOG << "Transfer Idle, ignore exception:" << type << " " << remote.toStdString();
        return;
    }

    cancelTransfer(true); // hide dialog first and show exception
    // cancel transfer and hide progress
    NetworkUtil::instance()->cancelTrans(remote);

    switch (type) {
    case EX_NETWORK_PINGOUT:
        transferResult(false, tr("Network not connected, file delivery failed this time. Please connect to the network and try again!"));
        break;
    case EX_SPACE_NOTENOUGH:
        transferResult(false, tr("Insufficient storage space, file delivery failed this time. Please clean up disk space and try again!"));
        break;
    case EX_FS_RWERROR: {
        transferResult(false, tr("File read/write exception"));
    } break;
    case EX_OTHER:
    default:
        break;
    }
}

void TransferHelper::closeAllNotifications()
{
    DLOG << "Closing all transfer notifications";
#ifdef __linux__
    if (d->notice) {
        DLOG << "Closing active notification";
        d->notice->closeNotification();
    }
#endif
    // Close any transfer dialog
    if (d->dialog) {
        DLOG << "Closing transfer dialog";
        d->dialog->close();
    }
}
