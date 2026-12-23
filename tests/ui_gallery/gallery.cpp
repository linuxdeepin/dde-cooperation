// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// Renders the cooperation dialogs and saves them as PNG. The same source is
// built twice: once against the real DTK (Linux reference) and once against
// the ddtk look-alike layer used on Windows. A script compares both outputs.

#include "global_defines.h"
#include "gui/utils/cooperationguihelper.h"
#include "net/helper/dialogs/cooperationdialog.h"
#include "net/helper/dialogs/cooperationtaskdialog.h"
#include "net/helper/dialogs/ipdirectdialog.h"

#include <QApplication>
#include <QAbstractButton>
#include <QCursor>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFont>
#include <QLabel>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <cstdio>
#include <functional>

#ifdef GALLERY_USE_DTK
#    include <DApplication>
#    include <DGuiApplicationHelper>
DWIDGET_USE_NAMESPACE
#endif

#ifdef COOPERATION_USE_DDTK
#    include <ddtk/dtheme.h>
#endif

using namespace cooperation_core;

namespace {

QString outputDir()
{
    const QStringList args = qApp->arguments();
    const int index = args.indexOf("--output");
    if (index >= 0 && index + 1 < args.size())
        return args.at(index + 1);
    return QStringLiteral("/tmp/ui_gallery");
}

bool lightTheme()
{
    return qEnvironmentVariable("GALLERY_THEME").compare("light", Qt::CaseInsensitive) == 0;
}

void applyTheme()
{
    qputenv("DDTK_THEME", lightTheme() ? "light" : "dark");
#ifdef GALLERY_USE_DTK
    DGuiApplicationHelper::instance()->setPaletteType(
            lightTheme() ? DGuiApplicationHelper::LightType : DGuiApplicationHelper::DarkType);
#endif
#ifdef COOPERATION_USE_DDTK
    ddtk::DTheme::instance()->setDark(!lightTheme());
#endif
}

void freezeAnimations(QWidget *widget)
{
    if (auto *spinner = widget->findChild<CooperationSpinner *>())
        spinner->stop();
}

void capture(QWidget *widget, const QString &name)
{
    widget->show();
    QCoreApplication::processEvents();
    widget->raise();
    widget->activateWindow();
    // Window activation is asynchronous on X11; the active/inactive button
    // rendering differs, so wait for a stable state before grabbing.
    for (int i = 0; i < 50 && !widget->isActiveWindow(); ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(5);
    }
    freezeAnimations(widget);
    // Focus highlights depend on the window activation order; pin the focus on
    // the dialog itself so both renderings show unfocused buttons.
    const auto buttons = widget->findChildren<QAbstractButton *>();
    for (QAbstractButton *button : buttons)
        button->clearFocus();
    widget->setFocus(Qt::OtherFocusReason);
    QCoreApplication::processEvents();
    if (qEnvironmentVariableIsSet("GALLERY_DEBUG")) {
        const QFont appFont = qApp->font();
        printf("%s/app font family=%s pixel=%d point=%.2f weight=%d dpi=%d textWidth=%d\n", qPrintable(name),
               qPrintable(appFont.family()), appFont.pixelSize(), appFont.pointSizeF(),
               int(appFont.weight()), int(QFontMetrics(appFont).fontDpi()),
               QFontMetrics(appFont).horizontalAdvance(
                       "A cross-end collaboration request was received"));
        const auto labels = widget->findChildren<QLabel *>();
        for (QLabel *label : labels) {
            const QFont f = label->font();
            const QColor c = label->palette().color(label->foregroundRole());
            printf("%s/%s family=%s pixel=%d point=%.2f weight=%d role=%d color=(%d,%d,%d,%d) text=%s\n",
                   qPrintable(name), qPrintable(label->objectName()),
                   qPrintable(f.family()), f.pixelSize(), f.pointSizeF(), int(f.weight()),
                   int(label->foregroundRole()), c.red(), c.green(), c.blue(), c.alpha(),
                   qPrintable(label->text().left(32)));
        }
        const auto buttons = widget->findChildren<QAbstractButton *>();
        for (QAbstractButton *button : buttons) {
            const QRect r = button->geometry();
            printf("%s/button %s text=%s pixel=%d point=%.2f weight=%d geom=(%d,%d,%d,%d)\n",
                   qPrintable(name), button->metaObject()->className(),
                   qPrintable(button->text()), button->font().pixelSize(),
                   button->font().pointSizeF(), int(button->font().weight()),
                   r.x(), r.y(), r.width(), r.height());
        }
    }
    const QString path = outputDir() + "/" + name + ".png";
    widget->grab().save(path);
    widget->hide();
}

struct State
{
    QString name;
    std::function<void(QWidget *)> setup;
};

}   // namespace

int main(int argc, char *argv[])
{
#ifdef GALLERY_USE_DTK
    DApplication app(argc, argv);
#else
    QApplication app(argc, argv);
#endif
    app.setApplicationName("dde-cooperation");
    QApplication::setFont(QFont(QStringLiteral("Source Han Sans SC")));

    const QStringList arguments = app.arguments();
#ifdef GALLERY_USE_DTK
    // The DTK palette type is a session wide setting. The comparison script
    // reads the current value and restores it afterwards.
    if (arguments.contains("--print-palette")) {
        printf("%d\n", int(DGuiApplicationHelper::instance()->paletteType()));
        return 0;
    }
    const int paletteIndex = arguments.indexOf("--palette");
    if (paletteIndex >= 0 && paletteIndex + 1 < arguments.size()) {
        DGuiApplicationHelper::instance()->setPaletteType(
                static_cast<DGuiApplicationHelper::ColorType>(
                        arguments.at(paletteIndex + 1).toInt()));
        // Give the helper time to persist the change before the process exits.
        QTimer timer;
        timer.setSingleShot(true);
        QEventLoop loop;
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        timer.start(500);
        loop.exec();
        return 0;
    }
#endif

    QCursor::setPos(0, 0);
    applyTheme();

    QDir().mkpath(outputDir());

    const QList<State> states {
        { "close_confirm",
          [](QWidget *widget) {
              auto *dialog = static_cast<CooperationDialog *>(widget);
              dialog->setIcon(CooperationGuiHelper::appIcon());
              dialog->setTitle(QObject::tr("Please select your operation"));
              auto *content = new QWidget(dialog);
              auto *layout = new QVBoxLayout(content);
              auto *minimise = new CooperationCheckBox(QObject::tr("Minimise to system tray"));
              minimise->setChecked(true);
              auto *exit = new CooperationCheckBox(QObject::tr("Exit"));
              auto *remember = new CooperationCheckBox(QObject::tr("No more enquiries"));
              layout->addWidget(minimise);
              layout->addWidget(exit);
              layout->addWidget(remember);
              dialog->addContent(content);
              dialog->addButton(QObject::tr("Cancel"));
              dialog->addButton(QObject::tr("Confirm"), true, CooperationDialog::ButtonWarning);
          } },
        { "task_confirm",
          [](QWidget *widget) {
              static_cast<CooperationTaskDialog *>(widget)->switchConfirmPage(
                      QObject::tr("Cooperation"),
                      QObject::tr("A cross-end collaboration request was received from \"deep\""));
          } },
        { "task_wait",
          [](QWidget *widget) {
              static_cast<CooperationTaskDialog *>(widget)->switchWaitPage(
                      QObject::tr("Requesting collaborate to \"deep\""));
          } },
        { "task_fail_retry",
          [](QWidget *widget) {
              static_cast<CooperationTaskDialog *>(widget)->switchFailPage(
                      QObject::tr("Unable to collaborate to \"deep\""),
                      QObject::tr("The other party does not confirm, please try again later"), true);
          } },
        { "task_fail_no_retry",
          [](QWidget *widget) {
              static_cast<CooperationTaskDialog *>(widget)->switchFailPage(
                      QObject::tr("Unable to collaborate to \"deep\""),
                      QObject::tr("\"deep\" has rejected your request for collaboration"), false);
          } },
        { "task_info",
          [](QWidget *widget) {
              static_cast<CooperationTaskDialog *>(widget)->switchInfomationPage(
                      QObject::tr("Cooperation"),
                      QObject::tr("Coordination with \"deep\" has ended"));
          } },
        { "trans_confirm",
          [](QWidget *widget) {
              static_cast<CooperationTransDialog *>(widget)->showConfirmDialog(QStringLiteral("deep"));
          } },
        { "trans_wait",
          [](QWidget *widget) {
              static_cast<CooperationTransDialog *>(widget)->showWaitConfirmDialog();
          } },
        { "trans_progress",
          [](QWidget *widget) {
              auto *dialog = static_cast<CooperationTransDialog *>(widget);
              dialog->showProgressDialog(QObject::tr("Sending files to \"deep\""));
              dialog->updateProgress(42, QStringLiteral("00:01:23"));
          } },
        { "trans_result_ok",
          [](QWidget *widget) {
              static_cast<CooperationTransDialog *>(widget)->showResultDialog(
                      true, QObject::tr("File sent successfully"), false);
          } },
        { "trans_result_fail",
          [](QWidget *widget) {
              static_cast<CooperationTransDialog *>(widget)->showResultDialog(
                      false, QObject::tr("File read/write exception"), false);
          } },
        { "ipdirect_prompt",
          [](QWidget *widget) {
              static_cast<IpDirectDialog *>(widget)->showPrompt(
                      QStringLiteral("192.168.10.8"), QStringLiteral("Alice-PC"),
                      QStringLiteral("123456"), 600000);
          } },
        { "ipdirect_waiting",
          [](QWidget *widget) {
              static_cast<IpDirectDialog *>(widget)->showWaiting(
                      QStringLiteral("Alice-PC"), QStringLiteral("192.168.10.8"),
                      QStringLiteral("123456"), 600000);
          } },
        { "ipdirect_result",
          [](QWidget *widget) {
              static_cast<IpDirectDialog *>(widget)->showRejected(
                      IpDirect::RejectReason::PolicyDisabled, QStringLiteral("Alice-PC"));
          } },
    };

    for (const State &state : states) {
        QWidget *widget = nullptr;
        if (state.name == "close_confirm")
            widget = new CooperationDialog;
        else if (state.name.startsWith("task"))
            widget = new CooperationTaskDialog;
        else if (state.name.startsWith("ipdirect"))
            widget = new IpDirectDialog;
        else
            widget = new CooperationTransDialog;
        state.setup(widget);
        capture(widget, state.name);
        delete widget;
    }

    return 0;
}
