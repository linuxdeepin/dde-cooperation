// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef DDTK_DWIDGETS_H
#define DDTK_DWIDGETS_H

#include "dtheme.h"

#include <QCheckBox>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QWidget>

class QTimer;

namespace ddtk {

// QLabel with the DTK default font and palette colors.
class DLabel : public QLabel
{
    Q_OBJECT

public:
    explicit DLabel(QWidget *parent = nullptr);
    explicit DLabel(const QString &text, QWidget *parent = nullptr);
    ~DLabel() override;

    void setTextColorRole(ColorRole role);
    ColorRole textColorRole() const;

protected:
    void changeEvent(QEvent *event) override;

private:
    void init();
    ColorRole role_ { ColorRole::TextSecondary };
};

// Flat rounded button painted like the DTK button.
class DPushButton : public QPushButton
{
    Q_OBJECT

public:
    enum ButtonStyle {
        Normal,
        Suggest,
        Warning
    };

    explicit DPushButton(QWidget *parent = nullptr);
    explicit DPushButton(const QString &text, QWidget *parent = nullptr);
    ~DPushButton() override;

    void setButtonStyle(ButtonStyle style);
    ButtonStyle buttonStyle() const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    bool event(QEvent *event) override;

private:
    void init();
    QColor backgroundColor() const;
    QColor textColor() const;

    ButtonStyle style_ { Normal };
    bool hovered_ { false };
};

class DSuggestButton : public DPushButton
{
    Q_OBJECT

public:
    explicit DSuggestButton(QWidget *parent = nullptr);
    explicit DSuggestButton(const QString &text, QWidget *parent = nullptr);
};

class DWarningButton : public DPushButton
{
    Q_OBJECT

public:
    explicit DWarningButton(QWidget *parent = nullptr);
    explicit DWarningButton(const QString &text, QWidget *parent = nullptr);
};

// Check box with the DTK indicator.
class DCheckBox : public QCheckBox
{
    Q_OBJECT

public:
    explicit DCheckBox(QWidget *parent = nullptr);
    explicit DCheckBox(const QString &text, QWidget *parent = nullptr);
    ~DCheckBox() override;

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    bool event(QEvent *event) override;

private:
    bool hovered_ { false };
};

// Thin rounded progress bar with the DTK gradient.
class DProgressBar : public QProgressBar
{
    Q_OBJECT

public:
    explicit DProgressBar(QWidget *parent = nullptr);
    ~DProgressBar() override;

protected:
    void paintEvent(QPaintEvent *event) override;
};

// Three dot rotating spinner, the DTK busy indicator.
class DSpinner : public QWidget
{
    Q_OBJECT

public:
    explicit DSpinner(QWidget *parent = nullptr);
    ~DSpinner() override;

    void start();
    void stop();
    bool isPlaying() const;

    // Freezes the animation on a deterministic frame for image comparison.
    void setAngleForTest(qreal angle);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QTimer *timer_ { nullptr };
    qreal angle_ { 0 };
    bool playing_ { false };
};

}   // namespace ddtk

#endif   // DDTK_DWIDGETS_H
