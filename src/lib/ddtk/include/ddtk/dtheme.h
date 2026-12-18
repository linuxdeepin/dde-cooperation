// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef DDTK_DTHEME_H
#define DDTK_DTHEME_H

#include <QColor>
#include <QFont>
#include <QObject>

class QTimer;

namespace ddtk {

// Color roles used by the widgets of this compatibility layer. The values are
// derived from the real DTK light/dark palettes so the Windows rendering can
// match the UOS one.
enum class ColorRole {
    WindowBackground,
    ContentBackground,
    BaseBackground,
    TextPrimary,
    TextSecondary,
    TextTips,
    ButtonBackground,
    ButtonHover,
    ButtonPressed,
    ButtonDisabled,
    SuggestBackground,
    SuggestHover,
    SuggestPressed,
    WarningBackground,
    WarningHover,
    WarningText,
    ItemBackground,
    Border,
    ProgressChannel,
    ProgressStart,
    ProgressMiddle,
    ProgressEnd,
    CheckBoxBorder,
    CheckBoxBackground,
    CheckBoxChecked,
    CheckMark,
    NotificationBackground,
    NotificationActionBackground,
    NotificationActionHover,
    ButtonGradientTop,
    ButtonGradientBottom,
    SuggestGradientTop,
    SuggestGradientBottom
};

// DTK font size roles (T1..T10). Only the ones used by the cooperation UI are
// exposed; the numeric values follow the DTK defaults.
enum FontSize {
    T1 = 0,
    T2,
    T3,
    T4,
    T5,
    T6,
    T7,
    T8,
    T9,
    T10
};

// Process wide theme state. On Windows it follows the system application
// theme (light/dark); DDTK_THEME=light|dark overrides it for tests.
class DTheme : public QObject
{
    Q_OBJECT

public:
    static DTheme *instance();

    bool isDark() const;
    QColor color(ColorRole role) const;
    int fontPixelSize(FontSize size) const;
    QFont font(FontSize size, QFont::Weight weight = QFont::Normal) const;

    // Test/override hook. Emits themeChanged() when the value changes.
    void setDark(bool dark);

Q_SIGNALS:
    void themeChanged(bool dark);

private:
    explicit DTheme(QObject *parent = nullptr);
    Q_DISABLE_COPY(DTheme)

    void followSystemTheme();
    bool readSystemDark() const;

    bool dark_ { false };
    bool overridden_ { false };
};

}   // namespace ddtk

#endif   // DDTK_DTHEME_H
