// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ddtk/dwidgets.h"

#include <QEvent>
#include <QFontMetrics>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QtMath>

#include <cmath>

namespace ddtk {

namespace {

void applyTextPalette(QWidget *widget, ColorRole role)
{
    QPalette palette = widget->palette();
    palette.setColor(QPalette::WindowText, DTheme::instance()->color(role));
    palette.setColor(QPalette::Text, DTheme::instance()->color(role));
    widget->setPalette(palette);
}

}   // namespace

// ---------------------------------------------------------------------------
// DLabel
// ---------------------------------------------------------------------------

DLabel::DLabel(QWidget *parent)
    : QLabel(parent)
{
    init();
}

DLabel::DLabel(const QString &text, QWidget *parent)
    : QLabel(text, parent)
{
    init();
}

DLabel::~DLabel() = default;

void DLabel::init()
{
    // Like DTK's DLabel, inherit the application font; callers size it when
    // they need a specific role.
    applyTextPalette(this, role_);
    connect(DTheme::instance(), &DTheme::themeChanged, this, [this] {
        applyTextPalette(this, role_);
        update();
    });
}

void DLabel::setTextColorRole(ColorRole role)
{
    role_ = role;
    applyTextPalette(this, role_);
    update();
}

ColorRole DLabel::textColorRole() const
{
    return role_;
}

void DLabel::changeEvent(QEvent *event)
{
    QLabel::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::PaletteChange)
        update();
}

// ---------------------------------------------------------------------------
// DPushButton
// ---------------------------------------------------------------------------

DPushButton::DPushButton(QWidget *parent)
    : QPushButton(parent)
{
    init();
}

DPushButton::DPushButton(const QString &text, QWidget *parent)
    : QPushButton(text, parent)
{
    init();
}

DPushButton::~DPushButton() = default;

void DPushButton::init()
{
    setMinimumHeight(36);
    setCursor(Qt::PointingHandCursor);
    connect(DTheme::instance(), &DTheme::themeChanged, this, [this] { update(); });
}

void DPushButton::setButtonStyle(ButtonStyle style)
{
    if (style_ == style)
        return;
    style_ = style;
    update();
}

DPushButton::ButtonStyle DPushButton::buttonStyle() const
{
    return style_;
}

QSize DPushButton::sizeHint() const
{
    const QSize textSize = fontMetrics().size(Qt::TextSingleLine, text());
    return QSize(qMax(120, textSize.width() + 40), qMax(36, textSize.height() + 12));
}

QSize DPushButton::minimumSizeHint() const
{
    return QSize(60, 36);
}

QColor DPushButton::backgroundColor() const
{
    DTheme *theme = DTheme::instance();
    if (!isEnabled())
        return theme->color(ColorRole::ButtonDisabled);

    switch (style_) {
    case Suggest:
        return isDown() ? theme->color(ColorRole::SuggestPressed)
                        : hovered_ ? theme->color(ColorRole::SuggestHover)
                                   : theme->color(ColorRole::SuggestBackground);
    case Warning:
        return isDown() ? theme->color(ColorRole::ButtonPressed)
                        : hovered_ ? theme->color(ColorRole::ButtonHover)
                                   : theme->color(ColorRole::WarningBackground);
    case Normal:
    default:
        return isDown() ? theme->color(ColorRole::ButtonPressed)
                        : hovered_ ? theme->color(ColorRole::ButtonHover)
                                   : theme->color(ColorRole::ButtonBackground);
    }
}

QColor DPushButton::textColor() const
{
    DTheme *theme = DTheme::instance();
    if (style_ == Warning)
        return theme->color(ColorRole::WarningText);
    if (style_ == Suggest)
        return Qt::white;
    if (!isEnabled())
        return theme->color(ColorRole::TextTips);
    return theme->color(ColorRole::TextSecondary);
}

void DPushButton::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);

    const bool activeWindow = window() && window()->isActiveWindow();
    const bool canUseGradient = isEnabled() && !hovered_ && !isDown() && activeWindow;
    if (canUseGradient) {
        QLinearGradient gradient(0, 0, 0, height());
        if (style_ == Suggest) {
            gradient.setColorAt(0, DTheme::instance()->color(ColorRole::SuggestGradientTop));
            gradient.setColorAt(1, DTheme::instance()->color(ColorRole::SuggestGradientBottom));
        } else {
            gradient.setColorAt(0, DTheme::instance()->color(ColorRole::ButtonGradientTop));
            gradient.setColorAt(1, DTheme::instance()->color(ColorRole::ButtonGradientBottom));
        }
        painter.setBrush(gradient);
    } else {
        painter.setBrush(backgroundColor());
    }
    painter.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 10, 10);

    if (style_ != Suggest) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(DTheme::instance()->color(ColorRole::Border), 1));
        painter.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 10, 10);
    }

    painter.setPen(textColor());
    painter.setFont(font());
    painter.drawText(rect(), Qt::AlignCenter, text());
}

bool DPushButton::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::Enter:
        hovered_ = true;
        update();
        break;
    case QEvent::Leave:
        hovered_ = false;
        update();
        break;
    case QEvent::ActivationChange:
        update();
        break;
    default:
        break;
    }
    return QPushButton::event(event);
}

// ---------------------------------------------------------------------------
// DSuggestButton / DWarningButton
// ---------------------------------------------------------------------------

DSuggestButton::DSuggestButton(QWidget *parent)
    : DPushButton(parent)
{
    setButtonStyle(Suggest);
}

DSuggestButton::DSuggestButton(const QString &text, QWidget *parent)
    : DPushButton(text, parent)
{
    setButtonStyle(Suggest);
}

DWarningButton::DWarningButton(QWidget *parent)
    : DPushButton(parent)
{
    setButtonStyle(Warning);
}

DWarningButton::DWarningButton(const QString &text, QWidget *parent)
    : DPushButton(text, parent)
{
    setButtonStyle(Warning);
}

// ---------------------------------------------------------------------------
// DCheckBox
// ---------------------------------------------------------------------------

DCheckBox::DCheckBox(QWidget *parent)
    : QCheckBox(parent)
{
    setMinimumHeight(28);
    connect(DTheme::instance(), &DTheme::themeChanged, this, [this] { update(); });
}

DCheckBox::DCheckBox(const QString &text, QWidget *parent)
    : QCheckBox(text, parent)
{
    setMinimumHeight(28);
    connect(DTheme::instance(), &DTheme::themeChanged, this, [this] { update(); });
}

DCheckBox::~DCheckBox() = default;

QSize DCheckBox::sizeHint() const
{
    const QFontMetrics metrics(font());
    const int textWidth = text().isEmpty() ? 0 : metrics.horizontalAdvance(text()) + 10;
    return QSize(30 + textWidth, 28);
}

void DCheckBox::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    DTheme *theme = DTheme::instance();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const int indicator = 16;
    const QRect box(4, (height() - indicator) / 2, indicator, indicator);

    QColor border = theme->color(ColorRole::CheckBoxBorder);
    QColor fill = theme->color(ColorRole::CheckBoxBackground);
    if (isChecked()) {
        border = theme->color(ColorRole::CheckBoxChecked);
        fill = theme->color(ColorRole::CheckBoxChecked);
    }

    painter.setPen(QPen(border, 2));
    painter.setBrush(fill);
    painter.drawRoundedRect(box.adjusted(1, 1, -1, -1), 4, 4);

    if (isChecked()) {
        painter.setPen(QPen(theme->color(ColorRole::CheckMark), 2, Qt::SolidLine, Qt::RoundCap,
                            Qt::RoundJoin));
        QPainterPath check;
        check.moveTo(box.left() + 4, box.center().y() + 1);
        check.lineTo(box.left() + 7, box.bottom() - 4);
        check.lineTo(box.right(), box.top() + 1);
        painter.drawPath(check);
    }

    painter.setPen(theme->color(ColorRole::TextSecondary));
    painter.setFont(font());
    painter.drawText(QRect(29, 0, width() - 29, height()),
                     Qt::AlignLeft | Qt::AlignVCenter, text());
}

bool DCheckBox::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::Enter:
        hovered_ = true;
        update();
        break;
    case QEvent::Leave:
        hovered_ = false;
        update();
        break;
    default:
        break;
    }
    return QCheckBox::event(event);
}

// ---------------------------------------------------------------------------
// DProgressBar
// ---------------------------------------------------------------------------

DProgressBar::DProgressBar(QWidget *parent)
    : QProgressBar(parent)
{
    setTextVisible(false);
    setMinimumHeight(6);
    connect(DTheme::instance(), &DTheme::themeChanged, this, [this] { update(); });
}

DProgressBar::~DProgressBar() = default;

void DProgressBar::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    DTheme *theme = DTheme::instance();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);

    const qreal radius = height() / 2.0;
    const QRectF channel(0, 0, width(), height());
    painter.setBrush(theme->color(ColorRole::ProgressChannel));
    painter.drawRoundedRect(channel, radius, radius);

    const int span = maximum() - minimum();
    if (span <= 0 || value() <= minimum())
        return;

    const qreal ratio = static_cast<qreal>(value() - minimum()) / span;
    const QRectF chunk(0, 0, qMax(radius * 2, width() * ratio), height());
    QLinearGradient gradient(chunk.topLeft(), chunk.topRight());
    gradient.setColorAt(0, theme->color(ColorRole::ProgressStart));
    gradient.setColorAt(1, theme->color(ColorRole::ProgressEnd));
    painter.setBrush(gradient);
    painter.drawRoundedRect(chunk, radius, radius);
}

// ---------------------------------------------------------------------------
// DSpinner
// ---------------------------------------------------------------------------

DSpinner::DSpinner(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
    timer_ = new QTimer(this);
    timer_->setInterval(40);
    connect(timer_, &QTimer::timeout, this, [this] {
        angle_ = std::fmod(angle_ + 12.0, 360.0);
        update();
    });
    connect(DTheme::instance(), &DTheme::themeChanged, this, [this] { update(); });
}

DSpinner::~DSpinner() = default;

void DSpinner::start()
{
    playing_ = true;
    timer_->start();
    update();
}

void DSpinner::stop()
{
    playing_ = false;
    timer_->stop();
    update();
}

bool DSpinner::isPlaying() const
{
    return playing_;
}

void DSpinner::setAngleForTest(qreal angle)
{
    timer_->stop();
    playing_ = false;
    angle_ = angle;
    update();
}

void DSpinner::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);

    const qreal side = qMin(width(), height());
    const qreal dotRadius = side * 0.09;
    const qreal orbit = side / 2.0 - dotRadius - side * 0.04;
    const QPointF center = rect().center();
    const QColor head = DTheme::instance()->color(ColorRole::ProgressStart);

    constexpr int dotCount = 8;
    for (int i = 0; i < dotCount; ++i) {
        const qreal degrees = angle_ - i * (360.0 / dotCount);
        const qreal radians = qDegreesToRadians(degrees);
        const QPointF pos(center.x() + orbit * std::cos(radians),
                          center.y() - orbit * std::sin(radians));
        QColor color = head;
        color.setAlphaF(1.0 - static_cast<qreal>(i) / dotCount * 0.85);
        painter.setBrush(color);
        const qreal shrink = 1.0 - static_cast<qreal>(i) / dotCount * 0.55;
        painter.drawEllipse(pos, dotRadius * shrink, dotRadius * shrink);
    }
}

}   // namespace ddtk
