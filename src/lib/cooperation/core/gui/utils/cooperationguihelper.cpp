// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cooperationguihelper.h"
#include "global_defines.h"
#include "common/log.h"

#ifdef linux
#    ifndef COOPERATION_USE_DDTK
#        include <DGuiApplicationHelper>
#        include <DFontSizeManager>
#        define COOPERATION_HAS_DTK 1
DGUI_USE_NAMESPACE
#    endif
#endif

#ifdef COOPERATION_USE_DDTK
#    include <ddtk/dtheme.h>
#endif

#ifdef DTKWIDGET_CLASS_DSizeMode
#    include <DSizeMode>
DWIDGET_USE_NAMESPACE
#endif

#include <QVariant>

using namespace cooperation_core;

CooperationGuiHelper::CooperationGuiHelper(QObject *parent)
    : QObject(parent)
{
    DLOG << "Initializing GUI helper";
    initConnection();
    DLOG << "Initialization completed";
}

void CooperationGuiHelper::initConnection()
{
    DLOG << "Initializing connections";
#ifdef COOPERATION_HAS_DTK
    connect(DGuiApplicationHelper::instance(), &DGuiApplicationHelper::themeTypeChanged, this, &CooperationGuiHelper::themeTypeChanged);
    DLOG << "Connected to theme change signals";
#elif defined(COOPERATION_USE_DDTK)
    connect(ddtk::DTheme::instance(), &ddtk::DTheme::themeChanged, this, [this](bool) {
        Q_EMIT themeTypeChanged();
    });
    DLOG << "Connected to the ddtk theme change signal";
#endif
    DLOG << "Connections initialized";
}

CooperationGuiHelper *CooperationGuiHelper::instance()
{
    static CooperationGuiHelper ins;
    return &ins;
}

bool CooperationGuiHelper::autoUpdateTextColor(QWidget *widget, const QList<QColor> &colorList)
{
    DLOG << "Setting up auto text color for widget";
    if (colorList.size() != 2) {
        DLOG << "Invalid color list size:" << colorList.size();
        return false;
    }

    if (isDarkTheme()) {
        DLOG << "Current theme is dark, setting dark color";
        setFontColor(widget, colorList.last());
    } else {
        DLOG << "Current theme is light, setting light color";
        setFontColor(widget, colorList.first());
    }

    if (!widget->property("isConnected").toBool()) {
        DLOG << "Connecting theme change signals for widget";
        widget->setProperty("isConnected", true);
        connect(this, &CooperationGuiHelper::themeTypeChanged, widget, [this, widget, colorList] {
            DLOG << "Theme changed, updating widget text color";
            autoUpdateTextColor(widget, colorList);
        });
    }

    DLOG << "Auto text color setup completed";
    return true;
}

bool CooperationGuiHelper::isDarkTheme()
{
#ifdef COOPERATION_HAS_DTK
    return DGuiApplicationHelper::instance()->themeType() == DGuiApplicationHelper::DarkType;
#elif defined(COOPERATION_USE_DDTK)
    return ddtk::DTheme::instance()->isDark();
#else
    DLOG << "Non-Linux platform, default to light theme";
    return false;
#endif
}

void CooperationGuiHelper::setFontColor(QWidget *widget, QColor color)
{
    QPalette palette = widget->palette();
    palette.setColor(QPalette::WindowText, color);
    widget->setPalette(palette);
    DLOG << "Font color set successfully";
}

QIcon CooperationGuiHelper::appIcon()
{
#ifdef linux
    return QIcon::fromTheme("dde-cooperation");
#else
    return QIcon(":/icons/deepin/builtin/icons/dde-cooperation_128px.svg");
#endif
}

void CooperationGuiHelper::setLabelFont(QLabel *label, int pointSize, int minpointSize, int weight)
{
    DLOG << "Setting label font - size:" << pointSize
             << "min:" << minpointSize << "weight:" << weight;
    QFont font;
    int size = pointSize;
#ifdef DTKWIDGET_CLASS_DSizeMode
    size = DSizeModeHelper::element(minpointSize, pointSize);
    DLOG << "Adjusted font size for DSizeMode:" << size;
    QObject::connect(DGuiApplicationHelper::instance(), &DGuiApplicationHelper::sizeModeChanged, label, [pointSize, minpointSize, label] {
        DLOG << "Size mode changed, updating label font";
        int size = DSizeModeHelper::element(minpointSize, pointSize);
        QFont font;
        font.setPixelSize(size);
        label->setFont(font);
    });
#endif

    font.setPixelSize(size);
    font.setWeight((QFont::Weight)weight);

    label->setFont(font);
    DLOG << "Label font set successfully";
}

void CooperationGuiHelper::setAutoFont(QWidget *widget, int size, int weight)
{
    DLOG << "Setting auto font - size:" << size << "weight:" << weight;
#ifdef COOPERATION_HAS_DTK
    switch (size) {
    case 16:
        DFontSizeManager::instance()->bind(widget, DFontSizeManager::T5, weight);
        DLOG << "Using T5 font size";
        break;
    case 14:
        DFontSizeManager::instance()->bind(widget, DFontSizeManager::T6, weight);
        DLOG << "Using T6 font size";
        break;
    case 12:
        DFontSizeManager::instance()->bind(widget, DFontSizeManager::T8, weight);
        DLOG << "Using T8 font size";
        break;
    case 11:
        DFontSizeManager::instance()->bind(widget, DFontSizeManager::T9, weight);
        DLOG << "Using T9 font size";
        break;
    default:
        DFontSizeManager::instance()->bind(widget, DFontSizeManager::T6, weight);
        DLOG << "Using default T6 font size";
    }
#else
    DLOG << "Non-Linux platform, setting font directly";
    QFont font;
#ifdef COOPERATION_USE_DDTK
    // Map the requested pixel size to the same DTK font role that the Linux
    // implementation binds, so the rendered size matches UOS.
    ddtk::FontSize role = ddtk::T6;
    switch (size) {
    case 16:
        role = ddtk::T5;
        break;
    case 14:
        role = ddtk::T6;
        break;
    case 12:
        role = ddtk::T8;
        break;
    case 11:
        role = ddtk::T9;
        break;
    case 10:
        role = ddtk::T10;
        break;
    default:
        role = ddtk::T6;
        break;
    }
    font = ddtk::DTheme::instance()->font(role, static_cast<QFont::Weight>(weight));
#else
    font.setPixelSize(size);
    font.setWeight((QFont::Weight)weight);
#endif
    widget->setFont(font);
#endif
    DLOG << "Auto font set successfully";
}

void CooperationGuiHelper::initThemeTypeConnect(QWidget *w, const QString &lightstyle, const QString &darkstyle)
{
    if (CooperationGuiHelper::instance()->isDarkTheme())
        w->setStyleSheet(darkstyle);
    else
        w->setStyleSheet(lightstyle);
    connect(CooperationGuiHelper::instance(), &CooperationGuiHelper::themeTypeChanged, w, [w, lightstyle, darkstyle] {
        DLOG << "Theme type changed signal received";
        if (CooperationGuiHelper::instance()->isDarkTheme()) {
            DLOG << "Theme changed to dark, applying dark style";
            w->setStyleSheet(darkstyle);
        } else {
            DLOG << "Theme changed to light, applying light style";
            w->setStyleSheet(lightstyle);
        }
    });
    DLOG << "Theme connection initialized";
}
