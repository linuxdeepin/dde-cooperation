// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// Renders the DDE style notification bubble used on Windows to a PNG for
// visual inspection (the UOS reference is drawn by the system notification
// server, so there is no DTK equivalent to compare against automatically).

#include <ddtk/dnotification.h>
#include <ddtk/dtheme.h>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QIcon>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    qputenv("DDTK_THEME", qEnvironmentVariable("GALLERY_THEME", "dark").toUtf8());
    ddtk::DTheme::instance()->setDark(
            qEnvironmentVariable("GALLERY_THEME", "dark") != QStringLiteral("light"));

    QString output = QStringLiteral("/tmp/ui_gallery/notification.png");
    const QStringList args = app.arguments();
    const int index = args.indexOf("--output");
    if (index >= 0 && index + 1 < args.size())
        output = args.at(index + 1);
    QDir().mkpath(QFileInfo(output).absolutePath());

    ddtk::DNotification notification;
    const bool chinese = app.arguments().contains("--zh");
    notification.setAppName(chinese ? QStringLiteral("跨端协同") : QStringLiteral("Cooperation"));
    notification.setAppIcon(QIcon::fromTheme(QStringLiteral("dde-cooperation")));
    notification.setTitle(chinese ? QStringLiteral("协同") : QStringLiteral("Cooperation"));
    notification.setBody(chinese ? QStringLiteral("收到来自 \"deep\" 的跨端协同请求")
                                : QStringLiteral("A cross-end collaboration request was received from \"deep\""));
    notification.setActions(chinese ? QStringList { QStringLiteral("reject"), QStringLiteral("拒绝"),
                                                     QStringLiteral("accept"), QStringLiteral("接受") }
                                    : QStringList { QStringLiteral("reject"), QStringLiteral("Reject"),
                                                     QStringLiteral("accept"), QStringLiteral("Accept") });
    notification.setTimeout(0);
    notification.present();
    QCoreApplication::processEvents();
    notification.grab().save(output);
    notification.dismiss();
    return 0;
}
