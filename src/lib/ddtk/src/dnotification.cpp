// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ddtk/dnotification.h"

#include "ddtk/dtheme.h"
#include "ddtk/dwidgets.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>

namespace ddtk {

namespace {

constexpr int kNotificationWidth = 360;
constexpr int kScreenMargin = 12;
constexpr int kStackSpacing = 10;

QList<DNotification *> &notificationStack()
{
    static QList<DNotification *> stack;
    return stack;
}

class NotificationCloseButton : public QAbstractButton
{
public:
    explicit NotificationCloseButton(QWidget *parent = nullptr)
        : QAbstractButton(parent)
    {
        setFixedSize(20, 20);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event)
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QColor color = DTheme::instance()->color(ColorRole::TextTips);
        if (underMouse())
            color = DTheme::instance()->color(ColorRole::TextSecondary);
        painter.setPen(QPen(color, 1.1, Qt::SolidLine, Qt::RoundCap));
        const QRectF area = rect().adjusted(5, 5, -5, -5);
        painter.drawLine(area.topLeft(), area.bottomRight());
        painter.drawLine(area.topRight(), area.bottomLeft());
    }

    void enterEvent(
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            QEnterEvent *event
#else
            QEvent *event
#endif
            ) override
    {
        QAbstractButton::enterEvent(event);
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QAbstractButton::leaveEvent(event);
        update();
    }
};

class NotificationActionButton : public QAbstractButton
{
public:
    explicit NotificationActionButton(const QString &text, bool suggest = false,
                                       QWidget *parent = nullptr)
        : QAbstractButton(parent)
        , suggest_(suggest)
    {
        setText(text);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setFont(DTheme::instance()->font(T9, QFont::Medium));
        setFixedHeight(24);
        setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
        setProperty("suggest", suggest_);
    }

    QSize sizeHint() const override
    {
        const QFontMetrics metrics(font());
        return QSize(metrics.horizontalAdvance(text()) + 20, 24);
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event)
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QColor background;
        QColor foreground;
        if (suggest_) {
            background = DTheme::instance()->color(ColorRole::SuggestBackground);
            if (underMouse())
                background = DTheme::instance()->color(ColorRole::SuggestHover);
            foreground = Qt::white;
        } else {
            background = DTheme::instance()->color(ColorRole::NotificationActionBackground);
            if (underMouse())
                background = DTheme::instance()->color(ColorRole::NotificationActionHover);
            foreground = DTheme::instance()->color(ColorRole::TextPrimary);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(background);
        painter.drawRoundedRect(rect(), 6, 6);
        painter.setPen(foreground);
        painter.setFont(font());
        painter.drawText(rect(), Qt::AlignCenter, text());
    }

    void enterEvent(
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            QEnterEvent *event
#else
            QEvent *event
#endif
            ) override
    {
        QAbstractButton::enterEvent(event);
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        QAbstractButton::leaveEvent(event);
        update();
    }

private:
    bool suggest_ { false };
};

void relayoutStack()
{
    auto &stack = notificationStack();
    if (stack.isEmpty())
        return;

    QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen)
        return;

    const QRect available = screen->availableGeometry();
    int bottom = available.bottom() - kScreenMargin;
    for (int i = stack.size() - 1; i >= 0; --i) {
        DNotification *notification = stack.at(i);
        const QSize size = notification->size();
        notification->move(available.right() - size.width() - kScreenMargin,
                           bottom - size.height() + 1);
        bottom -= size.height() + kStackSpacing;
    }
}

}   // namespace

DNotification::DNotification(QWidget *parent)
    : QWidget(parent)
{
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                   | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setFocusPolicy(Qt::NoFocus);
    setFixedWidth(kNotificationWidth);

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(14, 12, 14, 10);
    rootLayout->setSpacing(0);

    auto *headerLayout = new QHBoxLayout;
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    iconLabel_ = new QLabel(this);
    iconLabel_->setFixedSize(24, 24);

    auto *textLayout = new QVBoxLayout;
    textLayout->setContentsMargins(0, 0, 0, 0);
    textLayout->setSpacing(2);

    appNameLabel_ = new DLabel(this);
    appNameLabel_->setFont(DTheme::instance()->font(T9));
    appNameLabel_->setTextColorRole(ColorRole::TextTips);

    titleLabel_ = new DLabel(this);
    titleLabel_->setFont(DTheme::instance()->font(T6, QFont::Medium));
    titleLabel_->setTextColorRole(ColorRole::TextPrimary);
    titleLabel_->setWordWrap(true);

    bodyLabel_ = new DLabel(this);
    bodyLabel_->setFont(DTheme::instance()->font(T8));
    bodyLabel_->setTextColorRole(ColorRole::TextSecondary);
    bodyLabel_->setWordWrap(true);

    textLayout->addWidget(appNameLabel_);
    textLayout->addWidget(titleLabel_);
    textLayout->addWidget(bodyLabel_);

    timestampLabel_ = new DLabel(this);
    timestampLabel_->setFont(DTheme::instance()->font(T9));
    timestampLabel_->setTextColorRole(ColorRole::TextTips);

    closeButton_ = new NotificationCloseButton(this);
    closeButton_->setVisible(false);
    connect(closeButton_, &QAbstractButton::clicked, this, &DNotification::dismiss);

    auto *statusLayout = new QVBoxLayout;
    statusLayout->setContentsMargins(0, 0, 0, 0);
    statusLayout->setSpacing(2);
    statusLayout->addWidget(timestampLabel_, 0, Qt::AlignRight | Qt::AlignTop);
    statusLayout->addWidget(closeButton_, 0, Qt::AlignRight | Qt::AlignTop);

    headerLayout->addWidget(iconLabel_, 0, Qt::AlignTop);
    headerLayout->addLayout(textLayout, 1);
    headerLayout->addLayout(statusLayout, 0);

    actionArea_ = new QWidget(this);
    actionLayout_ = new QVBoxLayout(actionArea_);
    actionLayout_->setContentsMargins(0, 4, 0, 0);
    actionLayout_->setSpacing(0);

    rootLayout->addLayout(headerLayout);
    rootLayout->addWidget(actionArea_);

    timeout_ = new QTimer(this);
    timeout_->setSingleShot(true);
    connect(timeout_, &QTimer::timeout, this, &DNotification::dismiss);

    connect(DTheme::instance(), &DTheme::themeChanged, this, [this] { update(); });
}

DNotification::~DNotification()
{
    notificationStack().removeOne(this);
    relayoutStack();
}

void DNotification::setAppName(const QString &name)
{
    appNameLabel_->setText(name);
    updateSize();
}

void DNotification::setAppIcon(const QIcon &icon)
{
    iconLabel_->setPixmap(icon.pixmap(24, 24));
}

void DNotification::setTitle(const QString &title)
{
    titleLabel_->setText(title);
    titleLabel_->setVisible(!title.isEmpty());
    updateSize();
}

void DNotification::setBody(const QString &body)
{
    bodyLabel_->setText(body);
    bodyLabel_->setVisible(!body.isEmpty());
    updateSize();
}

void DNotification::setActions(const QStringList &actions)
{
    actions_ = actions;
    rebuildActions();
}

void DNotification::setSuggestAction(const QString &actionId)
{
    suggestAction_ = actionId;
    rebuildActions();
}

void DNotification::rebuildActions()
{
    while (QLayoutItem *item = actionLayout_->takeAt(0)) {
        if (QWidget *widget = item->widget())
            widget->deleteLater();
        delete item;
    }

    auto *row = new QWidget(actionArea_);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(2);
    rowLayout->addStretch();
    for (int i = 0; i + 1 < actions_.size(); i += 2) {
        const QString actionId = actions_.at(i);
        auto *button = new NotificationActionButton(actions_.at(i + 1),
                                                    actionId == suggestAction_, row);
        connect(button, &QAbstractButton::clicked, this, [this, actionId] {
            Q_EMIT actionInvoked(actionId);
            dismiss();
        });
        rowLayout->addWidget(button);
    }
    actionLayout_->addWidget(row);
    actionArea_->setVisible(!actions_.isEmpty());
    updateSize();
}

void DNotification::setTimeout(int milliseconds)
{
    timeoutMs_ = milliseconds;
}

void DNotification::setTimestamp(const QString &timestamp)
{
    timestampLabel_->setText(timestamp);
    timestampLabel_->setVisible(!timestamp.isEmpty());
}

uint DNotification::id() const
{
    return id_;
}

void DNotification::setId(uint id)
{
    id_ = id;
}

void DNotification::present()
{
    if (!notificationStack().contains(this))
        notificationStack().append(this);
    updateSize();
    relayoutStack();
    show();
    raise();
    if (timeoutMs_ > 0)
        timeout_->start(timeoutMs_);
}

void DNotification::dismiss()
{
    timeout_->stop();
    notificationStack().removeOne(this);
    hide();
    relayoutStack();
    Q_EMIT dismissed();
}

void DNotification::updateSize()
{
    if (QLayout *layout = this->layout())
        layout->activate();
    const int height = layout() ? layout()->totalHeightForWidth(kNotificationWidth)
                                : sizeHint().height();
    setFixedSize(kNotificationWidth, qMax(72, height));
}

void DNotification::relayout()
{
    relayoutStack();
}

void DNotification::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(DTheme::instance()->color(ColorRole::NotificationBackground));
    painter.drawRoundedRect(rect(), 10, 10);
}

void DNotification::enterEvent(
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        QEnterEvent *event
#else
        QEvent *event
#endif
        )
{
    QWidget::enterEvent(event);
    // Like the UOS bubble: the timestamp is shown by default and the close
    // button replaces it when the pointer is over the notification.
    if (closeButton_)
        closeButton_->setVisible(true);
    if (timestampLabel_)
        timestampLabel_->setVisible(false);
    // Keep the bubble on screen while the user reads it.
    if (timeout_->isActive()) {
        timeout_->stop();
    }
}

void DNotification::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    if (closeButton_)
        closeButton_->setVisible(false);
    if (timestampLabel_ && !timestampLabel_->text().isEmpty())
        timestampLabel_->setVisible(true);
    if (timeoutMs_ > 0 && !timeout_->isActive())
        timeout_->start(timeoutMs_);
}

}   // namespace ddtk
