// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ddtk/dtheme.h"

#include <QApplication>
#include <QPalette>
#include <QSettings>
#include <QStyleHints>
#include <QTimer>

namespace ddtk {

namespace {

struct Palette {
    QColor window;
    QColor content;
    QColor base;
    QColor textPrimary;
    QColor textSecondary;
    QColor textTips;
    QColor button;
    QColor buttonHover;
    QColor buttonPressed;
    QColor buttonDisabled;
    QColor suggest;
    QColor suggestHover;
    QColor suggestPressed;
    QColor warning;
    QColor warningHover;
    QColor warningText;
    QColor item;
    QColor border;
    QColor progressChannel;
    QColor progressStart;
    QColor progressMiddle;
    QColor progressEnd;
    QColor checkBorder;
    QColor checkBackground;
    QColor checkChecked;
    QColor checkMark;
    QColor notifBackground;
    QColor notifAction;
    QColor notifActionHover;
    QColor buttonGradientTop;
    QColor buttonGradientBottom;
    QColor suggestGradientTop;
    QColor suggestGradientBottom;
};

// Values sampled from a real DTK6 dialog rendering (light and dark) so the
// Windows look-alike produces the same colors as UOS.
Palette lightPalette()
{
    return Palette {
        QColor("#F8F8F8"), QColor("#FFFFFF"), QColor("#FFFFFF"),
        QColor(0, 0, 0, 230), QColor(0, 0, 0, 179), QColor(99, 99, 99, 178),
        QColor("#E5E5E5"), QColor("#DEDEDE"), QColor("#D2D2D2"), QColor("#F0F0F0"),
        QColor("#2A76E8"), QColor("#2270DE"), QColor("#1B6AD5"),
        QColor("#E5E5E5"), QColor("#DEDEDE"), QColor("#FF6A00"),
        QColor(0, 0, 0, 13), QColor(219, 219, 219),
        QColor("#E0E0E0"), QColor("#206FE7"), QColor("#417FE9"), QColor("#6199EE"),
        QColor(105, 105, 105), QColor("#F8F8F8"), QColor("#1F6EE7"), QColor("#FFFFFF"),
        QColor("#FFFFFF"), QColor(0, 0, 0, 16), QColor(0, 0, 0, 26),
        QColor("#E6E6E6"), QColor("#E3E3E3"), QColor("#347CE9"), QColor("#1F6EE7")
    };
}

Palette darkPalette()
{
    return Palette {
        QColor("#252525"), QColor("#2A2A2A"), QColor("#2E2E2E"),
        QColor(255, 255, 255, 230), QColor(255, 255, 255, 179), QColor(124, 124, 124, 178),
        QColor("#313131"), QColor("#3A3A3A"), QColor("#282828"), QColor("#2B2B2B"),
        QColor("#1B3D77"), QColor("#224784"), QColor("#153463"),
        QColor("#434343"), QColor("#4D4D4D"), QColor("#FF7A1A"),
        QColor(255, 255, 255, 13), QColor(90, 90, 90),
        QColor("#3A3A3A"), QColor("#034DCB"), QColor("#165FAE"), QColor("#297AFC"),
        QColor(125, 125, 125), QColor("#121212"), QColor("#024CCA"), QColor("#FFFFFF"),
        QColor("#181818"), QColor(255, 255, 255, 20), QColor(255, 255, 255, 33),
        QColor("#484848"), QColor("#414141"), QColor("#025AE6"), QColor("#024CCA")
    };
}

const Palette &paletteFor(bool dark)
{
    static const Palette light = lightPalette();
    static const Palette darkP = darkPalette();
    return dark ? darkP : light;
}

}   // namespace

DTheme::DTheme(QObject *parent)
    : QObject(parent)
{
    const QString override = qEnvironmentVariable("DDTK_THEME");
    if (!override.isEmpty()) {
        overridden_ = true;
        dark_ = override.compare("dark", Qt::CaseInsensitive) == 0;
        return;
    }

    dark_ = readSystemDark();
    followSystemTheme();
}

DTheme *DTheme::instance()
{
    static DTheme theme;
    return &theme;
}

bool DTheme::readSystemDark() const
{
#ifdef Q_OS_WIN
    QSettings personalize(
            "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            QSettings::NativeFormat);
    const int appsUseLightTheme = personalize.value("AppsUseLightTheme", 1).toInt();
    return appsUseLightTheme == 0;
#else
    // Development/test builds on Linux: follow the application palette.
    const QColor window = qApp ? qApp->palette().color(QPalette::Window) : QColor("#F8F8F8");
    return window.lightness() < 128;
#endif
}

void DTheme::followSystemTheme()
{
#ifdef Q_OS_WIN
#    if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
            [this](Qt::ColorScheme scheme) {
                if (!overridden_)
                    setDark(scheme == Qt::ColorScheme::Dark);
            });
#    else
    // Qt5/older Qt6: the Windows setting has no Qt signal, poll the registry.
    QTimer *timer = new QTimer(this);
    timer->setInterval(2000);
    connect(timer, &QTimer::timeout, this, [this] {
        if (!overridden_)
            setDark(readSystemDark());
    });
    timer->start();
#    endif
#endif
}

bool DTheme::isDark() const
{
    return dark_;
}

void DTheme::setDark(bool dark)
{
    if (dark_ == dark)
        return;
    dark_ = dark;
    Q_EMIT themeChanged(dark_);
}

QColor DTheme::color(ColorRole role) const
{
    const Palette &p = paletteFor(dark_);
    switch (role) {
    case ColorRole::WindowBackground:
        return p.window;
    case ColorRole::ContentBackground:
        return p.content;
    case ColorRole::BaseBackground:
        return p.base;
    case ColorRole::TextPrimary:
        return p.textPrimary;
    case ColorRole::TextSecondary:
        return p.textSecondary;
    case ColorRole::TextTips:
        return p.textTips;
    case ColorRole::ButtonBackground:
        return p.button;
    case ColorRole::ButtonHover:
        return p.buttonHover;
    case ColorRole::ButtonPressed:
        return p.buttonPressed;
    case ColorRole::ButtonDisabled:
        return p.buttonDisabled;
    case ColorRole::SuggestBackground:
        return p.suggest;
    case ColorRole::SuggestHover:
        return p.suggestHover;
    case ColorRole::SuggestPressed:
        return p.suggestPressed;
    case ColorRole::WarningBackground:
        return p.warning;
    case ColorRole::WarningHover:
        return p.warningHover;
    case ColorRole::WarningText:
        return p.warningText;
    case ColorRole::ItemBackground:
        return p.item;
    case ColorRole::Border:
        return p.border;
    case ColorRole::ProgressChannel:
        return p.progressChannel;
    case ColorRole::ProgressStart:
        return p.progressStart;
    case ColorRole::ProgressMiddle:
        return p.progressMiddle;
    case ColorRole::ProgressEnd:
        return p.progressEnd;
    case ColorRole::CheckBoxBorder:
        return p.checkBorder;
    case ColorRole::CheckBoxBackground:
        return p.checkBackground;
    case ColorRole::CheckBoxChecked:
        return p.checkChecked;
    case ColorRole::CheckMark:
        return p.checkMark;
    case ColorRole::NotificationBackground:
        return p.notifBackground;
    case ColorRole::NotificationActionBackground:
        return p.notifAction;
    case ColorRole::NotificationActionHover:
        return p.notifActionHover;
    case ColorRole::ButtonGradientTop:
        return p.buttonGradientTop;
    case ColorRole::ButtonGradientBottom:
        return p.buttonGradientBottom;
    case ColorRole::SuggestGradientTop:
        return p.suggestGradientTop;
    case ColorRole::SuggestGradientBottom:
        return p.suggestGradientBottom;
    }
    return QColor();
}

int DTheme::fontPixelSize(FontSize size) const
{
    // Effective DTK font sizes in the default "comfortable" size mode (the
    // base T scale is scaled by 1.125 when a widget is polished).
    static const int sizes[] = { 45, 34, 27, 23, 18, 16, 15, 14, 12, 11 };
    const int index = static_cast<int>(size);
    if (index < 0 || index >= static_cast<int>(sizeof(sizes) / sizeof(sizes[0])))
        return sizes[static_cast<int>(T6)];
    return sizes[index];
}

QFont DTheme::font(FontSize size, QFont::Weight weight) const
{
    QFont f = qApp ? qApp->font() : QFont();
    const QString family = qEnvironmentVariable("DDTK_FONT_FAMILY");
    if (!family.isEmpty())
        f.setFamily(family);
    f.setPixelSize(fontPixelSize(size));
    f.setWeight(weight);
    return f;
}

}   // namespace ddtk
