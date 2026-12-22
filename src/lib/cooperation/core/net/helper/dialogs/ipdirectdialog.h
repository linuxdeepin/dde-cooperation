// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef IPDIRECTDIALOG_H
#define IPDIRECTDIALOG_H

#include "global_defines.h"
#include "manager/ipdirect_protocol.h"

#include <QElapsedTimer>
#include <QStackedLayout>
#include <QTimer>

namespace cooperation_core {

// UI for the restricted IP direct connection request:
// - target side confirmation prompt (source IP, device name, optional 6-digit
//   SAS, countdown, Accept/Reject)
// - requester waiting prompt (optional SAS, countdown, Cancel)
// - rejection/failure result dialog with reason-specific message
class IpDirectDialog : public CooperationDialog
{
    Q_OBJECT

public:
    enum class Mode {
        Prompt,
        Waiting,
        Result,
    };

    explicit IpDirectDialog(QWidget *parent = nullptr);
    ~IpDirectDialog() override;

    void showPrompt(const QString &sourceIp, const QString &deviceName,
                    const QString &sas, int timeoutMs, bool showVerificationCode = true);
    void showWaiting(const QString &deviceName, const QString &peerAddress,
                     const QString &sas, int timeoutMs = 0,
                     bool showVerificationCode = true);
    void showRejected(IpDirect::RejectReason reason,
                      const QString &deviceName = QString());

    Mode mode() const { return _mode; }
    QString sourceIpText() const { return _sourceIp; }
    QString deviceNameText() const { return _deviceName; }
    QString sasText() const { return _sas; }
    QString countdownText() const { return _countdownText; }
    QString promptInfoText() const;
    QString waitingInfoText() const;
    QString resultMessage() const { return _resultMessage; }

    static QString rejectionTitle();
    static QString rejectReasonText(IpDirect::RejectReason reason,
                                    const QString &deviceName = QString());

Q_SIGNALS:
    void accepted();
    void rejected();
    void canceled();
    void timedOut();
    void acknowledged();

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void initUi();
    void startCountdown(int timeoutMs);
    void stopCountdown();
    void onCountdownTick();
    void updateCountdownLabels(const QString &text);
    void hideWithoutSignal();
    void onAcceptClicked();
    void onRejectClicked();
    void onCancelClicked();
    void onOkClicked();

private:
    QStackedLayout *_stack { nullptr };
    QWidget *_promptPage { nullptr };
    QWidget *_waitingPage { nullptr };
    QWidget *_resultPage { nullptr };

    CooperationLabel *_promptInfoLabel { nullptr };
    CooperationLabel *_promptSasLabel { nullptr };
    CooperationLabel *_promptCountdownLabel { nullptr };
    CooperationButton *_acceptBtn { nullptr };
    CooperationButton *_rejectBtn { nullptr };

    CooperationSpinner *_spinner { nullptr };
    CooperationLabel *_waitTitleLabel { nullptr };
    CooperationLabel *_waitSasLabel { nullptr };
    CooperationLabel *_waitCountdownLabel { nullptr };
    CooperationButton *_cancelBtn { nullptr };

    CooperationLabel *_resultMsgLabel { nullptr };
    CooperationButton *_okBtn { nullptr };

    QTimer _countdownTimer;
    QElapsedTimer _deadline;
    int _timeoutMs { 0 };
    Mode _mode { Mode::Prompt };
    bool _suppressCloseSignal { false };
    QString _sourceIp;
    QString _deviceName;
    QString _peerAddress;
    QString _sas;
    QString _countdownText;
    QString _resultMessage;
};

}   // namespace cooperation_core

#endif   // IPDIRECTDIALOG_H
