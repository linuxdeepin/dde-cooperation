// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipdirectdialog.h"

#include "gui/utils/cooperationguihelper.h"
#include "common/log.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QPushButton>
#include <QVBoxLayout>

using namespace cooperation_core;

IpDirectDialog::IpDirectDialog(QWidget *parent)
    : CooperationDialog(parent)
{
    _countdownTimer.setInterval(50);
    connect(&_countdownTimer, &QTimer::timeout, this, &IpDirectDialog::onCountdownTick);
    initUi();
}

IpDirectDialog::~IpDirectDialog()
{
    stopCountdown();
}

void IpDirectDialog::initUi()
{
    setIcon(CooperationGuiHelper::appIcon());
    // Same compact card size as the cooperation/transfer dialogs; the title is
    // shown in the window title bar.
    setWindowTitle(rejectionTitle());
    setFixedSize(380, 240);

    // Target confirmation page.
    _promptPage = new QWidget(this);
    _promptInfoLabel = new CooperationLabel(_promptPage);
    _promptInfoLabel->setObjectName("IpDirectPromptInfoLabel");
    _promptInfoLabel->setWordWrap(true);
    _promptInfoLabel->setAlignment(Qt::AlignCenter);

    _promptSasLabel = new CooperationLabel(_promptPage);
    _promptSasLabel->setObjectName("IpDirectPromptSasLabel");
    _promptSasLabel->setAlignment(Qt::AlignCenter);
    CooperationGuiHelper::setAutoFont(_promptSasLabel, 16, QFont::DemiBold);

    _promptCountdownLabel = new CooperationLabel(_promptPage);
    _promptCountdownLabel->setObjectName("IpDirectPromptCountdownLabel");
    _promptCountdownLabel->setAlignment(Qt::AlignCenter);
    CooperationGuiHelper::setAutoFont(_promptCountdownLabel, 12, QFont::Normal);

    _rejectBtn = new CooperationButton(tr("Reject", "button"), _promptPage);
    _rejectBtn->setObjectName("IpDirectRejectButton");
    // Same primary/secondary button style as the cooperation confirm dialog.
    _acceptBtn = new CooperationSuggestButton(tr("Accept", "button"), _promptPage);
    _acceptBtn->setObjectName("IpDirectAcceptButton");
    connect(_rejectBtn, &QPushButton::clicked, this, &IpDirectDialog::onRejectClicked);
    connect(_acceptBtn, &QPushButton::clicked, this, &IpDirectDialog::onAcceptClicked);

    QHBoxLayout *promptButtons = new QHBoxLayout;
    promptButtons->setSpacing(5);
    promptButtons->addWidget(_rejectBtn);
    promptButtons->addWidget(_acceptBtn);
    QVBoxLayout *promptLayout = new QVBoxLayout(_promptPage);
    promptLayout->setContentsMargins(0, 0, 0, 0);
    promptLayout->setSpacing(4);
    promptLayout->addStretch(1);
    promptLayout->addWidget(_promptInfoLabel);
    promptLayout->addWidget(_promptSasLabel);
    promptLayout->addWidget(_promptCountdownLabel);
    promptLayout->addStretch(1);
    promptLayout->addLayout(promptButtons);

    // Requester waiting page.
    _waitingPage = new QWidget(this);
    _spinner = new CooperationSpinner(_waitingPage);
    _spinner->setFixedSize(36, 36);
    _spinner->setAttribute(Qt::WA_TransparentForMouseEvents);
    _spinner->setFocusPolicy(Qt::NoFocus);

    _waitTitleLabel = new CooperationLabel(_waitingPage);
    _waitTitleLabel->setObjectName("IpDirectWaitInfoLabel");
    _waitTitleLabel->setWordWrap(true);
    _waitTitleLabel->setAlignment(Qt::AlignCenter);

    _waitSasLabel = new CooperationLabel(_waitingPage);
    _waitSasLabel->setObjectName("IpDirectWaitSasLabel");
    _waitSasLabel->setAlignment(Qt::AlignCenter);
    CooperationGuiHelper::setAutoFont(_waitSasLabel, 16, QFont::DemiBold);

    _waitCountdownLabel = new CooperationLabel(_waitingPage);
    _waitCountdownLabel->setObjectName("IpDirectWaitCountdownLabel");
    _waitCountdownLabel->setAlignment(Qt::AlignCenter);
    CooperationGuiHelper::setAutoFont(_waitCountdownLabel, 12, QFont::Normal);

    _cancelBtn = new CooperationButton(tr("Cancel", "button"), _waitingPage);
    _cancelBtn->setObjectName("IpDirectCancelButton");
    connect(_cancelBtn, &QPushButton::clicked, this, &IpDirectDialog::onCancelClicked);

    QVBoxLayout *waitLayout = new QVBoxLayout(_waitingPage);
    waitLayout->setContentsMargins(0, 0, 0, 0);
    waitLayout->setSpacing(4);
    waitLayout->addStretch(1);
    waitLayout->addWidget(_spinner, 0, Qt::AlignHCenter);
    waitLayout->addWidget(_waitTitleLabel);
    waitLayout->addWidget(_waitSasLabel);
    waitLayout->addWidget(_waitCountdownLabel);
    waitLayout->addStretch(1);
    waitLayout->addWidget(_cancelBtn);

    // Rejection/result page.
    _resultPage = new QWidget(this);
    _resultMsgLabel = new CooperationLabel(_resultPage);
    _resultMsgLabel->setObjectName("IpDirectResultMessageLabel");
    _resultMsgLabel->setWordWrap(true);
    _resultMsgLabel->setAlignment(Qt::AlignCenter);
    _okBtn = new CooperationSuggestButton(tr("Ok", "button"), _resultPage);
    _okBtn->setObjectName("IpDirectOkButton");
    connect(_okBtn, &QPushButton::clicked, this, &IpDirectDialog::onOkClicked);

    QVBoxLayout *resultLayout = new QVBoxLayout(_resultPage);
    resultLayout->setContentsMargins(0, 0, 0, 0);
    resultLayout->setSpacing(4);
    resultLayout->addStretch(1);
    resultLayout->addWidget(_resultMsgLabel);
    resultLayout->addStretch(1);
    resultLayout->addWidget(_okBtn);

    _stack = new QStackedLayout;
    _stack->addWidget(_promptPage);
    _stack->addWidget(_waitingPage);
    _stack->addWidget(_resultPage);

    QWidget *contentWidget = new QWidget(this);
    contentWidget->setLayout(_stack);
    addContent(contentWidget);
    setSpacing(0);
    setContentsMargins(0, 0, 0, 0);
}

void IpDirectDialog::showPrompt(const QString &sourceIp, const QString &deviceName,
                                const QString &sas, int timeoutMs, bool showVerificationCode)
{
    stopCountdown();
    _spinner->stop();
    _mode = Mode::Prompt;
    _sourceIp = sourceIp;
    _deviceName = deviceName;
    _peerAddress.clear();
    _sas = sas;
    _resultMessage.clear();

    _promptInfoLabel->setText(tr("Device: %1\nSource IP: %2").arg(deviceName, sourceIp));
    _promptSasLabel->setVisible(showVerificationCode);
    _promptSasLabel->setText(showVerificationCode ? tr("Verification code: %1").arg(sas)
                                                   : QString());
    _promptCountdownLabel->setText(QString());
    _stack->setCurrentWidget(_promptPage);
    show();
    raise();
    activateWindow();
    startCountdown(timeoutMs);
}

void IpDirectDialog::showWaiting(const QString &deviceName, const QString &peerAddress,
                                 const QString &sas, int timeoutMs, bool showVerificationCode)
{
    stopCountdown();
    _mode = Mode::Waiting;
    _deviceName = deviceName;
    _peerAddress = peerAddress;
    _sourceIp.clear();
    _sas = sas;
    _resultMessage.clear();

    if (peerAddress.isEmpty())
        _waitTitleLabel->setText(tr("Waiting for \"%1\" to confirm...").arg(deviceName));
    else
        _waitTitleLabel->setText(tr("Waiting for \"%1\" (%2) to confirm...").arg(deviceName, peerAddress));
    _waitSasLabel->setVisible(showVerificationCode);
    _waitSasLabel->setText(showVerificationCode ? tr("Verification code: %1").arg(sas)
                                                 : QString());
    _waitCountdownLabel->setText(QString());
    _spinner->start();
    _stack->setCurrentWidget(_waitingPage);
    show();
    raise();
    activateWindow();
    startCountdown(timeoutMs);
}

void IpDirectDialog::showRejected(IpDirect::RejectReason reason,
                                  const QString &deviceName)
{
    stopCountdown();
    _spinner->stop();
    _mode = Mode::Result;
    _resultMessage = rejectReasonText(reason, deviceName);
    _resultMsgLabel->setText(_resultMessage);
    _stack->setCurrentWidget(_resultPage);
    show();
    raise();
    activateWindow();
}

QString IpDirectDialog::promptInfoText() const
{
    return _promptInfoLabel ? _promptInfoLabel->text() : QString();
}

QString IpDirectDialog::waitingInfoText() const
{
    return _waitTitleLabel ? _waitTitleLabel->text() : QString();
}

QString IpDirectDialog::rejectionTitle()
{
    return tr("IP Direct Connection");
}

QString IpDirectDialog::rejectReasonText(IpDirect::RejectReason reason,
                                         const QString &deviceName)
{
    const QString name = deviceName.isEmpty() ? tr("The peer") : deviceName;
    switch (reason) {
    case IpDirect::RejectReason::PolicyDisabled:
        return tr("The peer has not allowed IP direct connections. Enable \"IP direct connection\" in their settings and try again.");
    case IpDirect::RejectReason::UserRejected:
        return tr("\"%1\" rejected the connection request.").arg(name);
    case IpDirect::RejectReason::Timeout:
        return tr("The IP direct connection request timed out. Please try again.");
    case IpDirect::RejectReason::Busy:
        return tr("\"%1\" is busy right now. Please try again later.").arg(name);
    case IpDirect::RejectReason::RateLimited:
        return tr("Too many IP direct connection requests. Please try again later.");
    case IpDirect::RejectReason::SasMismatch:
        return tr("Security verification failed. The connection request was canceled.");
    case IpDirect::RejectReason::Canceled:
        return tr("The connection request was canceled.");
    case IpDirect::RejectReason::ConnectionFailed:
        return tr("Unable to reach \"%1\" by IP direct connection.").arg(name);
    case IpDirect::RejectReason::None:
    case IpDirect::RejectReason::UnsupportedVersion:
    case IpDirect::RejectReason::Malformed:
    case IpDirect::RejectReason::Replay:
    case IpDirect::RejectReason::InvalidState:
    case IpDirect::RejectReason::InternalError:
        return tr("Unable to connect by IP direct connection.");
    }
    return tr("Unable to connect by IP direct connection.");
}

void IpDirectDialog::startCountdown(int timeoutMs)
{
    stopCountdown();
    _timeoutMs = timeoutMs;
    if (timeoutMs <= 0) {
        updateCountdownLabels(QString());
        return;
    }
    _deadline.start();
    updateCountdownLabels(tr("Expires in %1s").arg((timeoutMs + 999) / 1000));
    _countdownTimer.start();
}

void IpDirectDialog::stopCountdown()
{
    if (_countdownTimer.isActive())
        _countdownTimer.stop();
    _timeoutMs = 0;
}

void IpDirectDialog::onCountdownTick()
{
    if (_mode != Mode::Prompt && _mode != Mode::Waiting) {
        stopCountdown();
        return;
    }
    const qint64 remaining = static_cast<qint64>(_timeoutMs) - _deadline.elapsed();
    if (remaining <= 0) {
        stopCountdown();
        hideWithoutSignal();
        emit timedOut();
        return;
    }
    updateCountdownLabels(tr("Expires in %1s").arg(static_cast<int>((remaining + 999) / 1000)));
}

void IpDirectDialog::updateCountdownLabels(const QString &text)
{
    _countdownText = text;
    if (_mode == Mode::Prompt && _promptCountdownLabel)
        _promptCountdownLabel->setText(text);
    else if (_mode == Mode::Waiting && _waitCountdownLabel)
        _waitCountdownLabel->setText(text);
}

void IpDirectDialog::hideWithoutSignal()
{
    _suppressCloseSignal = true;
    hide();
    _suppressCloseSignal = false;
}

void IpDirectDialog::onAcceptClicked()
{
    if (_mode != Mode::Prompt)
        return;
    stopCountdown();
    hideWithoutSignal();
    emit accepted();
}

void IpDirectDialog::onRejectClicked()
{
    if (_mode != Mode::Prompt)
        return;
    stopCountdown();
    hideWithoutSignal();
    emit rejected();
}

void IpDirectDialog::onCancelClicked()
{
    if (_mode != Mode::Waiting)
        return;
    stopCountdown();
    _spinner->stop();
    hideWithoutSignal();
    emit canceled();
}

void IpDirectDialog::onOkClicked()
{
    if (_mode != Mode::Result)
        return;
    hideWithoutSignal();
    emit acknowledged();
}

void IpDirectDialog::closeEvent(QCloseEvent *event)
{
    if (_suppressCloseSignal) {
        event->accept();
        return;
    }
    if (_mode == Mode::Prompt) {
        stopCountdown();
        event->accept();
        emit rejected();
        return;
    }
    if (_mode == Mode::Waiting) {
        stopCountdown();
        if (_spinner)
            _spinner->stop();
        event->accept();
        emit canceled();
        return;
    }
    if (_mode == Mode::Result) {
        event->accept();
        emit acknowledged();
        return;
    }
    event->accept();
}
