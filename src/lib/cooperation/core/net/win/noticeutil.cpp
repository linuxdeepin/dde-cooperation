// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "noticeutil.h"

#include "common/log.h"
#include "common/constant.h"
#include "gui/utils/cooperationguihelper.h"

#include <ddtk/dnotification.h>

#include <QCoreApplication>

using namespace cooperation_core;

NoticeUtil::NoticeUtil(QObject *parent)
    : QObject(parent)
{
    DLOG << "NoticeUtil constructor";
    initNotifyConnect();
}

NoticeUtil::~NoticeUtil()
{
    delete toast_;
    toast_ = nullptr;
}

void NoticeUtil::initNotifyConnect()
{
    confirmTimer.setInterval(kConfirmRequestTimeoutMs);
    confirmTimer.setSingleShot(true);
    connect(&confirmTimer, &QTimer::timeout, this, &NoticeUtil::onConfirmTimeout);
}

void NoticeUtil::notifyMessage(const QString &title, const QString &body, const QStringList &actions,
                               QVariantMap hitMap, int expireTimeout, bool replaceExisting)
{
    uint notifyId = replaceExisting ? recvNotifyId : 0;
    uint shownId = sendNotify(title, body, actions, hitMap, expireTimeout, notifyId);
    if (shownId == 0) {
        WLOG << "Failed to show notification, replaces_id:" << notifyId;
        recvNotifyId = 0;
        return;
    }

    recvNotifyId = shownId;
}

uint NoticeUtil::sendNotify(const QString &title, const QString &body, const QStringList &actions,
                            const QVariantMap &hints, int expireTimeout, uint replacesId)
{
    Q_UNUSED(hints)

    if (!toast_) {
        toast_ = new ddtk::DNotification;
        connect(toast_, &ddtk::DNotification::actionInvoked, this, [this](const QString &action) {
            onActionTriggered(recvNotifyId, action);
        });
    }

    const uint shownId = replacesId != 0 ? replacesId : nextNotifyId++;
    toast_->setId(shownId);
    toast_->setAppName(QCoreApplication::translate("Application", "Cooperation"));
    toast_->setAppIcon(CooperationGuiHelper::appIcon());
    toast_->setTimestamp(QCoreApplication::translate("Application", "Just now"));
    toast_->setTitle(title);
    toast_->setBody(body);
    toast_->setActions(actions);
    // Both the cooperation and the file-transfer confirmations use the
    // "accept" action id; render it as the highlighted primary button.
    QStringList actionIds;
    for (int i = 0; i + 1 < actions.size(); i += 2)
        actionIds.append(actions.at(i));
    toast_->setSuggestAction(actionIds.contains(QStringLiteral("accept"))
                                      ? QStringLiteral("accept")
                                      : QString());
    toast_->setTimeout(expireTimeout);
    toast_->present();
    return shownId;
}

void NoticeUtil::sendClose(uint notificationId)
{
    if (toast_ && toast_->id() == notificationId)
        toast_->dismiss();
}

void NoticeUtil::closeNotification()
{
    if (recvNotifyId == 0)
        return;

    sendClose(recvNotifyId);
    recvNotifyId = 0;
}

void NoticeUtil::resetNotifyId()
{
    DLOG << "Resetting notification ID";
    recvNotifyId = 0;
}

void NoticeUtil::onActionTriggered(uint replacesId, const QString &action)
{
    DLOG << "Notification action triggered, ID:" << replacesId << "action:" << action.toStdString();

    if (replacesId != recvNotifyId) {
        DLOG << "Notification ID mismatch (expected:" << recvNotifyId
             << "got:" << replacesId << "), ignoring action";
        return;
    }

    recvNotifyId = 0;
    Q_EMIT ActionInvoked(action);
}
