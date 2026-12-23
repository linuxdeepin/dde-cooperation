// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// Position tests for the ddtk dialog compatible with DTK behavior.

#include <ddtk/ddialog.h>

#include <gtest/gtest.h>

#include <QApplication>
#include <QCursor>
#include <QLabel>
#include <QScreen>
#include <QThread>
#include <QWidget>

namespace {

void settleEvents()
{
    for (int i = 0; i < 20; ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(10);
    }
}

}   // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

TEST(DDialogTest, CentersOnParentWindow)
{
    QWidget parent;
    parent.setGeometry(320, 180, 800, 600);
    parent.show();
    settleEvents();

    ddtk::DDialog dialog(&parent);
    dialog.resize(380, 240);
    dialog.show();
    settleEvents();

    const QPoint expected = parent.geometry().center();
    const QPoint actual = dialog.geometry().center();
    EXPECT_LE((expected - actual).manhattanLength(), 4)
            << "expected " << expected.x() << "," << expected.y()
            << " got " << actual.x() << "," << actual.y();

    dialog.hide();
    parent.hide();
}

TEST(DDialogTest, WindowTitleIsShownInTitleBar)
{
    ddtk::DDialog dialog;
    auto *titleLabel = dialog.findChild<QLabel *>("WindowTitleLabel");
    ASSERT_NE(titleLabel, nullptr);
    EXPECT_TRUE(titleLabel->isHidden());

    dialog.setWindowTitle(QStringLiteral("IP Direct Connection"));
    EXPECT_EQ(titleLabel->text(), QStringLiteral("IP Direct Connection"));
    EXPECT_FALSE(titleLabel->isHidden());

    dialog.setWindowTitle(QString());
    EXPECT_TRUE(titleLabel->text().isEmpty());
    EXPECT_TRUE(titleLabel->isHidden());
}

TEST(DDialogTest, CentersOnScreenWithoutParent)
{
    ddtk::DDialog dialog;
    dialog.resize(380, 240);
    dialog.show();
    settleEvents();

    QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    ASSERT_NE(nullptr, screen);

    const QPoint expected = screen->availableGeometry().center();
    const QPoint actual = dialog.geometry().center();
    EXPECT_LE((expected - actual).manhattanLength(), 4)
            << "expected " << expected.x() << "," << expected.y()
            << " got " << actual.x() << "," << actual.y();

    dialog.hide();
}
