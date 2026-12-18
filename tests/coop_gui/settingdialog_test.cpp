// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>
#include <QEvent>
#include <QShowEvent>
#include <QKeyEvent>
#include <QCoreApplication>
#include "gui/dialogs/settingdialog.h"
#include "gui/dialogs/settingdialog_p.h"
#include "configs/settings/configmanager.h"
#include "configs/dconfig/dconfigmanager.h"
#include "utils/cooperationutil.h"

using cooperation_core::SettingDialog;
using cooperation_core::CooperationUtil;

// SettingDialog 公开 API 极简(ctor + eventFilter/showEvent/keyPressEvent);
// 710 行主体在 SettingDialogPrivate::initWindow(构造时执行,覆盖 UI 搭建)。
// 依赖 ConfigManager/DConfigManager/CooperationUtil/ReportLogManager 单例。

TEST(SettingDialogTest, ConstructDoesNotCrash)
{
    EXPECT_NO_FATAL_FAILURE({ SettingDialog dlg; });
}

TEST(SettingDialogTest, ShowEventLoadsConfigDoesNotCrash)
{
    SettingDialog dlg;
    QShowEvent show;
    EXPECT_NO_FATAL_FAILURE(QCoreApplication::sendEvent(&dlg, &show));
}

// keyPressEvent:linux 下基本转发;非 linux 处理 Enter。发 Escape 不崩。
TEST(SettingDialogTest, KeyPressEventDoesNotCrash)
{
    SettingDialog dlg;
    QKeyEvent key(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    EXPECT_NO_FATAL_FAILURE(QCoreApplication::sendEvent(&dlg, &key));
}

// eventFilter 处理 ContentWidget/MainWidget 的 Paint 事件。
TEST(SettingDialogTest, EventFilterPaintOnUnnamedWidgetReturnsFalse)
{
    SettingDialog dlg;
    QWidget child;
    child.setObjectName("RandomName");
    QEvent paint(QEvent::Paint);
    // 非 ContentWidget/MainWidget → 不消费,返回 base eventFilter(此处只验不崩)
    EXPECT_NO_FATAL_FAILURE(dlg.eventFilter(&child, &paint));
}

// eventFilter 对 ContentWidget 的 Paint 走绘制圆角/矩形分支。
TEST(SettingDialogTest, EventFilterPaintOnContentWidgetDoesNotCrash)
{
    SettingDialog dlg;
    QWidget child;
    child.setObjectName("ContentWidget");
    child.resize(100, 100);
    QEvent paint(QEvent::Paint);
    EXPECT_NO_FATAL_FAILURE(dlg.eventFilter(&child, &paint));
}

TEST(SettingDialogTest, IpDirectSettingIndependent)
{
    ConfigManager *cm = ConfigManager::instance();
    const QVariant oldIpDirect = cm->appAttribute(AppSettings::GenericGroup, AppSettings::IpDirectModeKey);
    const QVariant discoveryBefore = cm->appAttribute(AppSettings::GenericGroup, AppSettings::DiscoveryModeKey);
    const QVariant dconfigDiscoveryBefore = DConfigManager::instance()->value(
            kDefaultCfgPath, DConfigKey::DiscoveryModeKey, QVariant());

    CooperationUtil::setIpDirectAllowed(false);
    SettingDialog dlg;
    ASSERT_NE(dlg.d->findCB, nullptr);
    ASSERT_NE(dlg.d->ipDirectCB, nullptr);
    EXPECT_NE(dlg.d->findCB, dlg.d->ipDirectCB);
    EXPECT_EQ(dlg.d->ipDirectCB->count(), 2);
    EXPECT_NE(dlg.d->ipDirectCB->itemText(0), dlg.d->ipDirectCB->itemText(1));

    dlg.loadConfig();
    EXPECT_EQ(dlg.d->ipDirectCB->currentIndex(), 1);
    EXPECT_FALSE(CooperationUtil::isIpDirectAllowed());
    // The discovery setting is stored and loaded independently.
    EXPECT_EQ(cm->appAttribute(AppSettings::GenericGroup, AppSettings::DiscoveryModeKey), discoveryBefore);
    EXPECT_EQ(DConfigManager::instance()->value(kDefaultCfgPath, DConfigKey::DiscoveryModeKey, QVariant()),
              dconfigDiscoveryBefore);
    EXPECT_NE(std::string(DConfigKey::IpDirectModeKey), std::string(DConfigKey::DiscoveryModeKey));
    EXPECT_NE(std::string(AppSettings::IpDirectModeKey), std::string(AppSettings::DiscoveryModeKey));

    CooperationUtil::setIpDirectAllowed(true);
    dlg.loadConfig();
    EXPECT_EQ(dlg.d->ipDirectCB->currentIndex(), 0);
    EXPECT_TRUE(CooperationUtil::isIpDirectAllowed());

    if (oldIpDirect.isValid())
        cm->setAppAttribute(AppSettings::GenericGroup, AppSettings::IpDirectModeKey, oldIpDirect);
}
