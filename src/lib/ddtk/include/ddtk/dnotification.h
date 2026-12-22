// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef DDTK_DNOTIFICATION_H
#define DDTK_DNOTIFICATION_H

#include <QIcon>
#include <QStringList>
#include <QWidget>

class QLabel;
class QTimer;
class QVBoxLayout;
class QAbstractButton;

namespace ddtk {

class DLabel;

// A DDE style notification bubble. It mirrors the bubble drawn by the UOS
// notification server: rounded dark/light card in the bottom right corner of
// the screen, app icon and name, title, body, action buttons and close button.
class DNotification : public QWidget
{
    Q_OBJECT

public:
    explicit DNotification(QWidget *parent = nullptr);
    ~DNotification() override;

    void setAppName(const QString &name);
    void setAppIcon(const QIcon &icon);
    void setTitle(const QString &title);
    void setBody(const QString &body);
    // Flat list of pairs: action id, user visible label, ...
    void setActions(const QStringList &actions);
    // Action id rendered as the highlighted primary button (empty = none).
    void setSuggestAction(const QString &actionId);
    void setTimeout(int milliseconds);
    void setTimestamp(const QString &timestamp);

    uint id() const;
    void setId(uint id);

    // Shows the bubble and registers it in the on screen stack.
    void present();
    // Hides the bubble and removes it from the stack.
    void dismiss();

Q_SIGNALS:
    void actionInvoked(const QString &action);
    void dismissed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            QEnterEvent *event
#else
            QEvent *event
#endif
            ) override;
    void leaveEvent(QEvent *event) override;

private:
    void relayout();
    void updateSize();
    void rebuildActions();

    QStringList actions_;
    QString suggestAction_;
    DLabel *appNameLabel_ { nullptr };
    DLabel *titleLabel_ { nullptr };
    DLabel *bodyLabel_ { nullptr };
    DLabel *timestampLabel_ { nullptr };
    QAbstractButton *closeButton_ { nullptr };
    QLabel *iconLabel_ { nullptr };
    QWidget *actionArea_ { nullptr };
    QVBoxLayout *actionLayout_ { nullptr };
    QTimer *timeout_ { nullptr };
    int timeoutMs_ { 0 };
    uint id_ { 0 };
};

}   // namespace ddtk

#endif   // DDTK_DNOTIFICATION_H
