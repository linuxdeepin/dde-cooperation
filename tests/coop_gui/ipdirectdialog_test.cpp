// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "net/helper/dialogs/ipdirectdialog.h"
#include "utils/cooperationutil.h"

#include <QElapsedTimer>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>

#include <functional>

using cooperation_core::CooperationUtil;
using cooperation_core::IpDirectDialog;

namespace {

bool waitFor(const std::function<bool()> &condition, int timeoutMs = 3000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeoutMs)
        QTest::qWait(10);
    return condition();
}

}   // namespace

TEST(IpDirectDialogTest, UsesStandardTitleAndCardSize)
{
    IpDirectDialog dlg;
    EXPECT_EQ(dlg.windowTitle(), IpDirectDialog::rejectionTitle());
    EXPECT_TRUE(dlg.title().isEmpty());
    EXPECT_EQ(dlg.minimumSize(), QSize(380, 240));
    EXPECT_EQ(dlg.maximumSize(), QSize(380, 240));
}

TEST(IpDirectDialogTest, IpDirectPromptSourceAndSas)
{
    IpDirectDialog dlg;
    QSignalSpy acceptedSpy(&dlg, &IpDirectDialog::accepted);
    QSignalSpy rejectedSpy(&dlg, &IpDirectDialog::rejected);
    QSignalSpy canceledSpy(&dlg, &IpDirectDialog::canceled);

    dlg.showPrompt(QStringLiteral("192.168.10.8"), QStringLiteral("Alice-PC"),
                   QStringLiteral("123456"), 30000);
    EXPECT_EQ(dlg.mode(), IpDirectDialog::Mode::Prompt);
    EXPECT_EQ(dlg.sourceIpText(), QStringLiteral("192.168.10.8"));
    EXPECT_EQ(dlg.deviceNameText(), QStringLiteral("Alice-PC"));
    EXPECT_EQ(dlg.sasText(), QStringLiteral("123456"));
    EXPECT_TRUE(dlg.promptInfoText().contains(QStringLiteral("192.168.10.8")));
    EXPECT_TRUE(dlg.promptInfoText().contains(QStringLiteral("Alice-PC")));
    EXPECT_TRUE(dlg.countdownText().contains(QStringLiteral("Expires")));

    auto *acceptBtn = dlg.findChild<QPushButton *>("IpDirectAcceptButton");
    ASSERT_NE(acceptBtn, nullptr);
    // The primary action uses the highlighted suggest button like the
    // cooperation confirm dialog.
    EXPECT_NE(dynamic_cast<CooperationSuggestButton *>(acceptBtn), nullptr);
    acceptBtn->click();
    EXPECT_EQ(acceptedSpy.count(), 1);
    EXPECT_EQ(rejectedSpy.count(), 0);

    dlg.showPrompt(QStringLiteral("192.168.10.9"), QStringLiteral("Bob-PC"),
                   QStringLiteral("654321"), 30000);
    auto *rejectBtn = dlg.findChild<QPushButton *>("IpDirectRejectButton");
    ASSERT_NE(rejectBtn, nullptr);
    rejectBtn->click();
    EXPECT_EQ(rejectedSpy.count(), 1);

    // Requester waiting page shows the same SAS and emits canceled.
    dlg.showWaiting(QStringLiteral("Alice-PC"), QStringLiteral("192.168.10.8"),
                    QStringLiteral("123456"), 30000);
    EXPECT_EQ(dlg.mode(), IpDirectDialog::Mode::Waiting);
    EXPECT_EQ(dlg.sasText(), QStringLiteral("123456"));
    EXPECT_TRUE(dlg.waitingInfoText().contains(QStringLiteral("Alice-PC")));
    EXPECT_TRUE(dlg.waitingInfoText().contains(QStringLiteral("192.168.10.8")));
    auto *cancelBtn = dlg.findChild<QPushButton *>("IpDirectCancelButton");
    ASSERT_NE(cancelBtn, nullptr);
    cancelBtn->click();
    EXPECT_EQ(canceledSpy.count(), 1);
}

TEST(IpDirectDialogTest, VerificationCodeCanBeHidden)
{
    IpDirectDialog dlg;
    dlg.showPrompt(QStringLiteral("192.168.10.8"), QStringLiteral("Alice-PC"),
                   QStringLiteral("123456"), 30000, false);
    EXPECT_EQ(dlg.sasText(), QStringLiteral("123456"));
    auto *promptSas = dlg.findChild<QLabel *>("IpDirectPromptSasLabel");
    ASSERT_NE(promptSas, nullptr);
    EXPECT_TRUE(promptSas->isHidden());
    EXPECT_TRUE(promptSas->text().isEmpty());

    dlg.showWaiting(QStringLiteral("Alice-PC"), QStringLiteral("192.168.10.8"),
                    QStringLiteral("123456"), 30000, false);
    auto *waitSas = dlg.findChild<QLabel *>("IpDirectWaitSasLabel");
    ASSERT_NE(waitSas, nullptr);
    EXPECT_TRUE(waitSas->isHidden());
    EXPECT_TRUE(waitSas->text().isEmpty());

    // IP search keeps the original prompt with the verification code.
    dlg.showPrompt(QStringLiteral("192.168.10.8"), QStringLiteral("Alice-PC"),
                   QStringLiteral("123456"), 30000, true);
    EXPECT_FALSE(promptSas->isHidden());
    EXPECT_TRUE(promptSas->text().contains(QStringLiteral("123456")));
}

TEST(IpDirectDialogTest, IpDirectPromptTimeout)
{
    IpDirectDialog dlg;
    QSignalSpy timeoutSpy(&dlg, &IpDirectDialog::timedOut);
    dlg.showPrompt(QStringLiteral("10.0.0.5"), QStringLiteral("Peer-PC"),
                   QStringLiteral("111222"), 150);
    EXPECT_EQ(dlg.mode(), IpDirectDialog::Mode::Prompt);
    ASSERT_TRUE(waitFor([&] { return timeoutSpy.count() == 1; }, 2000));
    EXPECT_EQ(timeoutSpy.count(), 1);
    EXPECT_FALSE(dlg.isVisible());

    // Waiting page uses the same countdown timeout mechanism.
    QSignalSpy waitTimeoutSpy(&dlg, &IpDirectDialog::timedOut);
    dlg.showWaiting(QStringLiteral("Peer-PC"), QStringLiteral("10.0.0.5"),
                    QStringLiteral("333444"), 100);
    ASSERT_TRUE(waitFor([&] { return waitTimeoutSpy.count() == 1; }, 2000));
    EXPECT_EQ(waitTimeoutSpy.count(), 1);
}

TEST(IpDirectDialogTest, IpDirectRejectedDialog)
{
    EXPECT_TRUE(IpDirectDialog::rejectReasonText(IpDirect::RejectReason::PolicyDisabled)
                        .contains(QStringLiteral("not allowed"), Qt::CaseInsensitive));
    EXPECT_TRUE(IpDirectDialog::rejectReasonText(IpDirect::RejectReason::UserRejected,
                                                 QStringLiteral("Alice-PC"))
                        .contains(QStringLiteral("rejected"), Qt::CaseInsensitive));
    EXPECT_TRUE(IpDirectDialog::rejectReasonText(IpDirect::RejectReason::Timeout)
                        .contains(QStringLiteral("timed out"), Qt::CaseInsensitive));
    EXPECT_TRUE(IpDirectDialog::rejectReasonText(IpDirect::RejectReason::Busy,
                                                 QStringLiteral("Alice-PC"))
                        .contains(QStringLiteral("busy"), Qt::CaseInsensitive));
    EXPECT_NE(IpDirectDialog::rejectReasonText(IpDirect::RejectReason::UserRejected),
              IpDirectDialog::rejectReasonText(IpDirect::RejectReason::Timeout));
    EXPECT_NE(IpDirectDialog::rejectReasonText(IpDirect::RejectReason::PolicyDisabled),
              IpDirectDialog::rejectReasonText(IpDirect::RejectReason::Busy));

    IpDirectDialog dlg;
    QSignalSpy acknowledgedSpy(&dlg, &IpDirectDialog::acknowledged);
    dlg.showRejected(IpDirect::RejectReason::PolicyDisabled, QStringLiteral("Alice-PC"));
    EXPECT_EQ(dlg.mode(), IpDirectDialog::Mode::Result);
    EXPECT_TRUE(dlg.resultMessage().contains(QStringLiteral("IP direct"), Qt::CaseInsensitive));
    EXPECT_TRUE(dlg.resultMessage().contains(QStringLiteral("not allowed"), Qt::CaseInsensitive));
    auto *okBtn = dlg.findChild<QPushButton *>("IpDirectOkButton");
    ASSERT_NE(okBtn, nullptr);
    EXPECT_NE(dynamic_cast<CooperationSuggestButton *>(okBtn), nullptr);
    okBtn->click();
    EXPECT_EQ(acknowledgedSpy.count(), 1);

    dlg.showRejected(IpDirect::RejectReason::Timeout);
    EXPECT_TRUE(dlg.resultMessage().contains(QStringLiteral("timed out"), Qt::CaseInsensitive));
}

TEST(IpDirectDialogTest, IpDirectPolicyDisabled)
{
    EXPECT_FALSE(std::string(AppSettings::IpDirectModeKey).empty());
    EXPECT_NE(std::string(DConfigKey::IpDirectModeKey), std::string(DConfigKey::DiscoveryModeKey));

    IpDirectDialog dlg;
    dlg.showRejected(IpDirect::RejectReason::PolicyDisabled);
    EXPECT_TRUE(dlg.resultMessage().contains(QStringLiteral("not allowed"), Qt::CaseInsensitive));
    EXPECT_TRUE(dlg.resultMessage().contains(QStringLiteral("IP direct connection"), Qt::CaseInsensitive));

    // Policy helper round trips independently of the discovery setting.
    const bool original = CooperationUtil::isIpDirectAllowed();
    CooperationUtil::setIpDirectAllowed(false);
    EXPECT_FALSE(CooperationUtil::isIpDirectAllowed());
    CooperationUtil::setIpDirectAllowed(true);
    EXPECT_TRUE(CooperationUtil::isIpDirectAllowed());
    CooperationUtil::setIpDirectAllowed(original);
}
