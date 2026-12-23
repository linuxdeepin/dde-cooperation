// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ddtk/ddialog.h"

#include "ddtk/dtheme.h"
#include "ddtk/dwidgets.h"

#include <QAbstractButton>
#include <QCloseEvent>
#include <QCursor>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QShowEvent>
#include <QSpacerItem>
#include <QVBoxLayout>

#include <algorithm>

namespace ddtk {

namespace {

// DTK dialog constants (see dialog_constants.h in dtkwidget).
constexpr int kDefaultWidth = 380;
constexpr int kDefaultHeight = 120;
constexpr int kTitleBarHeight = 50;
constexpr int kButtonLayoutTopMargin = 0;
constexpr int kButtonLayoutBottomMargin = 10;
constexpr int kButtonLayoutSideMargin = 10;
constexpr int kContentLayoutSideMargin = 10;

class DialogCloseButton : public QAbstractButton
{
public:
    explicit DialogCloseButton(QWidget *parent = nullptr)
        : QAbstractButton(parent)
    {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setFixedSize(24, 24);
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
        painter.setPen(QPen(color, 1.0, Qt::SolidLine, Qt::RoundCap));
        const QRectF area = rect().adjusted(6, 6, -6, -6);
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

class ButtonSeparator : public QWidget
{
public:
    explicit ButtonSeparator(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setFixedWidth(1);
        setFixedHeight(30);
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event)
        QPainter painter(this);
        painter.fillRect(rect(), DTheme::instance()->color(ColorRole::Border));
    }
};

QString dtkButtonText(QString text)
{
    // DTK inserts a non-breaking space in two character CJK button texts.
    if (text.size() != 2)
        return text;
    for (const QChar &ch : text) {
        switch (ch.script()) {
        case QChar::Script_Han:
        case QChar::Script_Katakana:
        case QChar::Script_Hiragana:
        case QChar::Script_Hangul:
            break;
        default:
            return text;
        }
    }
    return QString().append(text.at(0)).append(QChar::Nbsp).append(text.at(1));
}

}   // namespace

// ---------------------------------------------------------------------------
// DAbstractDialog
// ---------------------------------------------------------------------------

DAbstractDialog::DAbstractDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setSizeGripEnabled(false);
    resize(kDefaultWidth, kDefaultHeight);
    setAttribute(Qt::WA_Resized, false);
}

DAbstractDialog::~DAbstractDialog() = default;

void DAbstractDialog::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.fillRect(rect(), DTheme::instance()->color(ColorRole::WindowBackground));
}

void DAbstractDialog::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        dragPosition_ = event->globalPos() - frameGeometry().topLeft();
#else
        dragPosition_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
#endif
        mousePressed_ = true;
    }
    QDialog::mousePressEvent(event);
}

void DAbstractDialog::mouseMoveEvent(QMouseEvent *event)
{
    if (mousePressed_) {
        userMoved_ = true;
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        move(event->globalPos() - dragPosition_);
#else
        move(event->globalPosition().toPoint() - dragPosition_);
#endif
    }
    QDialog::mouseMoveEvent(event);
}

void DAbstractDialog::mouseReleaseEvent(QMouseEvent *event)
{
    mousePressed_ = false;
    QDialog::mouseReleaseEvent(event);
}

void DAbstractDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    if (!userMoved_)
        moveToCenter();
}

void DAbstractDialog::moveToCenter()
{
    // Match DTK: a dialog with a parent is centered on the parent window, so it
    // follows the application window instead of always sitting in the middle of
    // the screen. Without a (visible) parent, use the screen under the cursor.
    QRect reference;
    if (parentWidget() && parentWidget()->window()->isVisible()
        && !parentWidget()->window()->isMinimized()) {
        reference = parentWidget()->window()->geometry();
    } else {
        QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        if (!screen)
            return;
        reference = screen->availableGeometry();
    }

    QRect dialogRect = geometry();
    dialogRect.moveCenter(reference.center());
    move(dialogRect.topLeft());
}

// ---------------------------------------------------------------------------
// DDialog
// ---------------------------------------------------------------------------

struct DDialog::Private {
    QVBoxLayout *mainLayout { nullptr };
    QWidget *titleBar { nullptr };
    DLabel *iconLabel { nullptr };
    DLabel *windowTitleLabel { nullptr };
    DialogCloseButton *closeButton { nullptr };
    QWidget *contentWidget { nullptr };
    QVBoxLayout *contentLayout { nullptr };
    QVBoxLayout *textLayout { nullptr };
    DLabel *titleLabel { nullptr };
    DLabel *messageLabel { nullptr };
    QSpacerItem *spacer { nullptr };
    QHBoxLayout *buttonLayout { nullptr };
    QList<QAbstractButton *> buttons;
    QList<QWidget *> contents;
    QString title;
    QString message;
    QIcon icon;
    Qt::TextFormat textFormat { Qt::AutoText };
    QAbstractButton *defaultButton { nullptr };
    bool onButtonClickedClose { true };
    bool closeButtonVisible { true };
};

DDialog::DDialog(QWidget *parent)
    : DAbstractDialog(parent),
      d(new Private)
{
    d->mainLayout = new QVBoxLayout(this);
    d->mainLayout->setContentsMargins(0, 0, 0, 0);
    d->mainLayout->setSpacing(0);

    d->titleBar = new QWidget(this);
    d->titleBar->setFixedHeight(kTitleBarHeight);
    QHBoxLayout *titleLayout = new QHBoxLayout(d->titleBar);
    titleLayout->setContentsMargins(9, 0, 15, 0);
    titleLayout->setSpacing(0);

    d->iconLabel = new DLabel(d->titleBar);
    d->iconLabel->setFixedSize(32, 32);
    d->iconLabel->setScaledContents(true);
    d->windowTitleLabel = new DLabel(d->titleBar);
    d->windowTitleLabel->setObjectName("WindowTitleLabel");
    d->windowTitleLabel->setAlignment(Qt::AlignCenter);
    d->windowTitleLabel->setFont(DTheme::instance()->font(T6, QFont::Normal));
    d->windowTitleLabel->setTextColorRole(ColorRole::TextPrimary);
    d->windowTitleLabel->hide();
    d->closeButton = new DialogCloseButton(d->titleBar);
    titleLayout->addWidget(d->iconLabel, 0, Qt::AlignVCenter);
    titleLayout->addStretch();
    titleLayout->addWidget(d->windowTitleLabel, 0, Qt::AlignVCenter);
    titleLayout->addStretch();
    titleLayout->addWidget(d->closeButton, 0, Qt::AlignVCenter);

    connect(d->closeButton, &QAbstractButton::clicked, this, &QWidget::close);

    d->contentWidget = new QWidget(this);
    d->contentLayout = new QVBoxLayout(d->contentWidget);
    d->contentLayout->setContentsMargins(kContentLayoutSideMargin, 0, kContentLayoutSideMargin, 0);
    d->contentLayout->setSpacing(0);

    d->textLayout = new QVBoxLayout;
    d->textLayout->setContentsMargins(0, 0, 0, 0);
    d->textLayout->setSpacing(5);

    d->titleLabel = new DLabel(d->contentWidget);
    d->titleLabel->setObjectName("TitleLabel");
    d->titleLabel->setWordWrap(true);
    d->titleLabel->setAlignment(Qt::AlignCenter);
    d->titleLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    d->titleLabel->setFont(DTheme::instance()->font(T5, QFont::Medium));
    d->titleLabel->setTextColorRole(ColorRole::TextPrimary);
    d->titleLabel->hide();

    d->messageLabel = new DLabel(d->contentWidget);
    d->messageLabel->setObjectName("MessageLabel");
    d->messageLabel->setWordWrap(true);
    d->messageLabel->setAlignment(Qt::AlignCenter | Qt::AlignTop);
    d->messageLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    d->messageLabel->setFont(DTheme::instance()->font(T6, QFont::Medium));
    d->messageLabel->setTextColorRole(ColorRole::TextSecondary);
    d->messageLabel->hide();

    d->textLayout->addWidget(d->titleLabel, 0);
    d->textLayout->addWidget(d->messageLabel, 1, Qt::AlignTop);
    d->contentLayout->addLayout(d->textLayout);

    d->spacer = new QSpacerItem(1, 0, QSizePolicy::Minimum, QSizePolicy::Minimum);
    d->buttonLayout = new QHBoxLayout;
    d->buttonLayout->setSpacing(5);
    d->buttonLayout->setContentsMargins(kButtonLayoutSideMargin, kButtonLayoutTopMargin,
                                       kButtonLayoutSideMargin, kButtonLayoutBottomMargin);

    d->mainLayout->addWidget(d->titleBar, 0, Qt::AlignTop);
    d->mainLayout->addWidget(d->contentWidget);
    d->mainLayout->addSpacerItem(d->spacer);
    d->mainLayout->addLayout(d->buttonLayout);

    setFocusPolicy(Qt::ClickFocus);
}

DDialog::~DDialog() = default;

QString DDialog::title() const
{
    return d->title;
}

QString DDialog::message() const
{
    return d->message;
}

QIcon DDialog::icon() const
{
    return d->icon;
}

Qt::TextFormat DDialog::textFormat() const
{
    return d->textFormat;
}

bool DDialog::closeButtonVisible() const
{
    return d->closeButtonVisible;
}

int DDialog::buttonCount() const
{
    return d->buttons.count();
}

QList<QAbstractButton *> DDialog::getButtons() const
{
    return d->buttons;
}

QAbstractButton *DDialog::getButton(int index) const
{
    return d->buttons.value(index);
}

int DDialog::contentCount() const
{
    return d->contents.count();
}

QWidget *DDialog::getContent(int index) const
{
    return d->contents.value(index);
}

QList<QWidget *> DDialog::getContents() const
{
    return d->contents;
}

void DDialog::setTitle(const QString &title)
{
    if (d->title == title)
        return;
    d->title = title;
    d->titleLabel->setText(title);
    d->titleLabel->setHidden(title.isEmpty());
    Q_EMIT titleChanged(title);
}

void DDialog::setMessage(const QString &message)
{
    if (d->message == message)
        return;
    d->message = message;
    d->messageLabel->setText(message);
    d->messageLabel->setHidden(message.isEmpty());
    Q_EMIT messageChanged(message);
}

void DDialog::setIcon(const QIcon &icon)
{
    d->icon = icon;
    if (!icon.isNull())
        d->iconLabel->setPixmap(icon.pixmap(32, 32));
    else
        d->iconLabel->clear();
}

void DDialog::setTextFormat(Qt::TextFormat textFormat)
{
    if (d->textFormat == textFormat)
        return;
    d->textFormat = textFormat;
    d->titleLabel->setTextFormat(textFormat);
    d->messageLabel->setTextFormat(textFormat);
    Q_EMIT textFormatChanged(textFormat);
}

void DDialog::setWordWrapTitle(bool wordWrap)
{
    d->titleLabel->setWordWrap(wordWrap);
}

void DDialog::setWordWrapMessage(bool wordWrap)
{
    d->messageLabel->setWordWrap(wordWrap);
}

void DDialog::setCloseButtonVisible(bool visible)
{
    d->closeButtonVisible = visible;
    d->closeButton->setVisible(visible);
}

void DDialog::setOnButtonClickedClose(bool on)
{
    d->onButtonClickedClose = on;
}

int DDialog::addButton(const QString &text, bool isDefault, ButtonType type)
{
    const int index = buttonCount();
    DPushButton *button = nullptr;
    switch (type) {
    case ButtonWarning:
        button = new DWarningButton(this);
        break;
    case ButtonRecommend:
        button = new DSuggestButton(this);
        break;
    case ButtonNormal:
    default:
        button = new DPushButton(this);
        break;
    }
    button->setText(dtkButtonText(text));
    insertButton(index, button, isDefault);
    return index;
}

void DDialog::insertButton(int index, QAbstractButton *button, bool isDefault)
{
    if (!button)
        return;

    index = std::clamp(index, 0, static_cast<int>(d->buttons.count()));
    d->buttons.insert(index, button);
    rebuildButtonLayout();

    connect(button, &QAbstractButton::clicked, this, [this, button] {
        const int buttonIndex = d->buttons.indexOf(button);
        Q_EMIT buttonClicked(buttonIndex, button->text());
        if (d->onButtonClickedClose)
            done(buttonIndex);
    });

    if (isDefault)
        setDefaultButton(button);
}

void DDialog::rebuildButtonLayout()
{
    while (QLayoutItem *item = d->buttonLayout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            if (!d->buttons.contains(qobject_cast<QAbstractButton *>(widget)))
                widget->deleteLater();
        }
        delete item;
    }

    for (int i = 0; i < d->buttons.count(); ++i) {
        auto *separator = new ButtonSeparator(this);
        separator->setVisible(i > 0);
        d->buttonLayout->addWidget(separator);
        d->buttonLayout->addWidget(d->buttons.at(i));
    }

    d->spacer->changeSize(1, d->buttons.isEmpty() ? 0 : 10,
                          QSizePolicy::Minimum, QSizePolicy::Minimum);
}

void DDialog::removeButton(int index)
{
    QAbstractButton *button = d->buttons.value(index);
    if (!button)
        return;

    d->buttons.removeAt(index);
    button->deleteLater();
    rebuildButtonLayout();
}

void DDialog::removeButton(QAbstractButton *button)
{
    removeButton(d->buttons.indexOf(button));
}

void DDialog::clearButtons()
{
    const auto buttons = d->buttons;
    d->buttons.clear();
    for (QAbstractButton *button : buttons)
        button->deleteLater();
    rebuildButtonLayout();
}

void DDialog::setButtonText(int index, const QString &text)
{
    if (QAbstractButton *button = getButton(index))
        button->setText(text);
}

void DDialog::setDefaultButton(int index)
{
    setDefaultButton(getButton(index));
}

void DDialog::setDefaultButton(QAbstractButton *button)
{
    d->defaultButton = button;
}

void DDialog::addContent(QWidget *widget, Qt::Alignment alignment)
{
    insertContent(d->contents.count(), widget, alignment);
}

void DDialog::insertContent(int index, QWidget *widget, Qt::Alignment alignment)
{
    if (!widget)
        return;
    d->contentLayout->insertWidget(index + 1, widget, 0, alignment);
    d->contents.insert(index, widget);
}

void DDialog::removeContent(QWidget *widget, bool isDelete)
{
    d->contentLayout->removeWidget(widget);
    if (isDelete)
        widget->deleteLater();
    d->contents.removeOne(widget);
}

void DDialog::clearContents(bool isDelete)
{
    for (QWidget *widget : d->contents)
        d->contentLayout->removeWidget(widget);
    if (isDelete) {
        for (QWidget *widget : d->contents)
            widget->deleteLater();
    }
    d->contents.clear();
}

void DDialog::setSpacing(int spacing)
{
    d->contentLayout->setSpacing(spacing);
}

void DDialog::addSpacing(int spacing)
{
    d->contentLayout->addSpacing(spacing);
}

void DDialog::setContentLayoutContentsMargins(const QMargins &margins)
{
    d->contentLayout->setContentsMargins(margins);
}

QMargins DDialog::contentLayoutContentsMargins() const
{
    return d->contentLayout->contentsMargins();
}

int DDialog::exec()
{
    return DAbstractDialog::exec();
}

void DDialog::showEvent(QShowEvent *event)
{
    DAbstractDialog::showEvent(event);
    setAttribute(Qt::WA_Resized, false);
    if (!testAttribute(Qt::WA_Resized)) {
        QSize size = sizeHint();
        size.setWidth(qMin(maximumWidth(), qMax(size.width(), kDefaultWidth)));
        if (QLayout *layout = this->layout())
            size.setHeight(layout->totalHeightForWidth(size.width()));
        size.setHeight(qMax(size.height(), kDefaultHeight));
        resize(size);
        setAttribute(Qt::WA_Resized, false);
    }
    // Recenter after the final size is known (the first showEvent ran with the
    // size hint before the dialog was laid out).
    moveToCenter();
    Q_EMIT visibleChanged(isVisible());
}

void DDialog::hideEvent(QHideEvent *event)
{
    DAbstractDialog::hideEvent(event);
    Q_EMIT visibleChanged(isVisible());
}

void DDialog::closeEvent(QCloseEvent *event)
{
    Q_UNUSED(event)
    Q_EMIT aboutToClose();
    reject();
    Q_EMIT visibleChanged(isVisible());
    Q_EMIT closed();
}

void DDialog::changeEvent(QEvent *event)
{
    if (event && event->type() == QEvent::WindowTitleChange) {
        const QString windowTitle = this->windowTitle();
        d->windowTitleLabel->setText(windowTitle);
        d->windowTitleLabel->setVisible(!windowTitle.isEmpty());
    }
    DAbstractDialog::changeEvent(event);
}

void DDialog::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Enter || event->key() == Qt::Key_Return) {
        if (QAbstractButton *button = qobject_cast<QAbstractButton *>(focusWidget()))
            button->click();
        else if (d->defaultButton)
            d->defaultButton->click();
        return;
    }
    DAbstractDialog::keyPressEvent(event);
}

}   // namespace ddtk
