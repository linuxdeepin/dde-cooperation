// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef DDTK_DDIALOG_H
#define DDTK_DDIALOG_H

#include <QDialog>
#include <QIcon>
#include <QScopedPointer>

class QAbstractButton;
class QCloseEvent;
class QKeyEvent;

namespace ddtk {

// Base class for DTK style dialogs: frameless card with the dialog background
// color, draggable by its body.
class DAbstractDialog : public QDialog
{
    Q_OBJECT

public:
    explicit DAbstractDialog(QWidget *parent = nullptr);
    ~DAbstractDialog() override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void showEvent(QShowEvent *event) override;

    void moveToCenter();

private:
    QPoint dragPosition_;
    bool mousePressed_ { false };
    bool userMoved_ { false };
};

// Look-alike of Dtk::Widget::DDialog: title bar with icon and close button,
// title/message labels, a content layout and a bottom button layout.
class DDialog : public DAbstractDialog
{
    Q_OBJECT

public:
    enum ButtonType {
        ButtonNormal,
        ButtonWarning,
        ButtonRecommend
    };

    explicit DDialog(QWidget *parent = nullptr);
    ~DDialog() override;

    QString title() const;
    QString message() const;
    QIcon icon() const;
    Qt::TextFormat textFormat() const;
    bool closeButtonVisible() const;

    int buttonCount() const;
    QList<QAbstractButton *> getButtons() const;
    QAbstractButton *getButton(int index) const;

    int contentCount() const;
    QWidget *getContent(int index) const;
    QList<QWidget *> getContents() const;

    int exec() override;

public Q_SLOTS:
    void setTitle(const QString &title);
    void setMessage(const QString &message);
    void setIcon(const QIcon &icon);
    void setTextFormat(Qt::TextFormat textFormat);
    void setWordWrapTitle(bool wordWrap);
    void setWordWrapMessage(bool wordWrap);
    void setCloseButtonVisible(bool visible);
    void setOnButtonClickedClose(bool on);

    int addButton(const QString &text, bool isDefault = false, ButtonType type = ButtonNormal);
    void insertButton(int index, QAbstractButton *button, bool isDefault = false);
    void removeButton(int index);
    void removeButton(QAbstractButton *button);
    void clearButtons();
    void setButtonText(int index, const QString &text);
    void setDefaultButton(int index);
    void setDefaultButton(QAbstractButton *button);

    void addContent(QWidget *widget, Qt::Alignment alignment = {});
    void insertContent(int index, QWidget *widget, Qt::Alignment alignment = {});
    void removeContent(QWidget *widget, bool isDelete = true);
    void clearContents(bool isDelete = true);

    void setSpacing(int spacing);
    void addSpacing(int spacing);
    void setContentLayoutContentsMargins(const QMargins &margins);
    QMargins contentLayoutContentsMargins() const;

Q_SIGNALS:
    void aboutToClose();
    void closed();
    void buttonClicked(int index, const QString &text);
    void titleChanged(const QString &title);
    void messageChanged(const QString &message);
    void textFormatChanged(Qt::TextFormat textFormat);
    void visibleChanged(bool visible);

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void rebuildButtonLayout();

    struct Private;
    QScopedPointer<Private> d;
};

}   // namespace ddtk

#endif   // DDTK_DDIALOG_H
