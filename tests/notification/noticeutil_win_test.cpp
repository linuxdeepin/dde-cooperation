// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// Tests for the Windows notification helper and the DDE style bubble. The
// helper and the bubble are pure Qt, so they run on the Linux test machine as
// well and the Windows-only code stays covered.

#include "net/win/noticeutil.h"

#include <ddtk/dnotification.h>

#include <gtest/gtest.h>

#include <QAbstractButton>
#include <QApplication>
#include <QSignalSpy>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

using namespace cooperation_core;

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

namespace {

class FakeNoticeUtil : public NoticeUtil
{
public:
    struct NotifyCall
    {
        uint replacesId { 0 };
        QString body;
        int timeout { 0 };
    };

    QVector<NotifyCall> calls;
    QVector<uint> closed;
    uint nextId { 1 };

protected:
    uint sendNotify(const QString &title, const QString &body, const QStringList &actions,
                    const QVariantMap &hints, int expireTimeout, uint replacesId) override
    {
        Q_UNUSED(title)
        Q_UNUSED(actions)
        Q_UNUSED(hints)
        calls.append(NotifyCall { replacesId, body, expireTimeout });
        return replacesId == 0 ? nextId++ : replacesId;
    }

    void sendClose(uint notificationId) override
    {
        closed.append(notificationId);
    }
};

QAbstractButton *actionButton(ddtk::DNotification &notification, const QString &text)
{
    const auto buttons = notification.findChildren<QAbstractButton *>();
    for (QAbstractButton *button : buttons) {
        if (button->text() == text)
            return button;
    }
    return nullptr;
}

}   // namespace

TEST(NoticeUtilWinTest, RequestAfterDismissalStartsNewBubble)
{
    FakeNoticeUtil util;

    util.notifyMessage("File transfer", "request 1", { "accept" }, {}, 10000);
    ASSERT_EQ(1, util.calls.size());
    EXPECT_EQ(0u, util.calls[0].replacesId);

    util.notifyMessage("File transfer", "progress", { "cancel" }, {}, 15000, true);
    ASSERT_EQ(2, util.calls.size());
    EXPECT_EQ(1u, util.calls[1].replacesId);

    ASSERT_TRUE(QMetaObject::invokeMethod(&util, "onActionTriggered",
                                          Q_ARG(uint, 1), Q_ARG(QString, QStringLiteral("accept"))));

    util.notifyMessage("File transfer", "request 2", { "accept" }, {}, 10000);
    ASSERT_EQ(3, util.calls.size());
    EXPECT_EQ(0u, util.calls[2].replacesId);
}

TEST(NoticeUtilWinTest, CloseReleasesNotificationId)
{
    FakeNoticeUtil util;

    util.notifyMessage("File transfer", "request", { "accept" }, {}, 10000);
    util.closeNotification();
    ASSERT_EQ(1, util.closed.size());
    EXPECT_EQ(1u, util.closed[0]);

    util.notifyMessage("File transfer", "another request", { "accept" }, {}, 10000);
    ASSERT_EQ(2, util.calls.size());
    EXPECT_EQ(0u, util.calls[1].replacesId);
}

TEST(NoticeUtilWinTest, ActionFromAnotherNotificationIsIgnored)
{
    FakeNoticeUtil util;
    QSignalSpy spy(&util, &NoticeUtil::ActionInvoked);

    util.notifyMessage("File transfer", "request", { "accept" }, {}, 10000);
    ASSERT_TRUE(QMetaObject::invokeMethod(&util, "onActionTriggered",
                                          Q_ARG(uint, 99), Q_ARG(QString, QStringLiteral("reject"))));
    EXPECT_EQ(0, spy.count());

    util.notifyMessage("File transfer", "progress", { "cancel" }, {}, 15000, true);
    ASSERT_EQ(2, util.calls.size());
    EXPECT_EQ(1u, util.calls[1].replacesId);
}

TEST(DNotificationTest, ActionButtonEmitsActionAndDismisses)
{
    ddtk::DNotification notification;
    notification.setActions({ "accept", "Accept", "reject", "Reject" });

    QSignalSpy actionSpy(&notification, &ddtk::DNotification::actionInvoked);
    QSignalSpy dismissSpy(&notification, &ddtk::DNotification::dismissed);

    QAbstractButton *button = actionButton(notification, "Accept");
    ASSERT_NE(nullptr, button);
    button->click();

    ASSERT_EQ(1, actionSpy.count());
    EXPECT_EQ("accept", actionSpy.first().at(0).toString());
    EXPECT_EQ(1, dismissSpy.count());
}

TEST(DNotificationTest, ReplacesActions)
{
    ddtk::DNotification notification;
    notification.setActions({ "accept", "Accept" });
    ASSERT_NE(nullptr, actionButton(notification, "Accept"));

    notification.setActions({ "cancel", "Cancel" });
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    EXPECT_EQ(nullptr, actionButton(notification, "Accept"));
    ASSERT_NE(nullptr, actionButton(notification, "Cancel"));
}

TEST(DNotificationTest, SuggestActionIsMarkedAsPrimary)
{
    ddtk::DNotification notification;
    notification.setActions({ "reject", "Reject", "accept", "Accept" });
    notification.setSuggestAction("accept");
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QAbstractButton *accept = actionButton(notification, "Accept");
    QAbstractButton *reject = actionButton(notification, "Reject");
    ASSERT_NE(nullptr, accept);
    ASSERT_NE(nullptr, reject);
    EXPECT_TRUE(accept->property("suggest").toBool());
    EXPECT_FALSE(reject->property("suggest").toBool());

    // The highlighted button still emits its action.
    QSignalSpy actionSpy(&notification, &ddtk::DNotification::actionInvoked);
    accept->click();
    ASSERT_EQ(1, actionSpy.count());
    EXPECT_EQ("accept", actionSpy.first().at(0).toString());
}
