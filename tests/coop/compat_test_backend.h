// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef COMPAT_TEST_BACKEND_H
#define COMPAT_TEST_BACKEND_H

#include <QObject>
#include <QString>

// Minimal SlotIPC subject standing in for dde-cooperation-daemon in tests.
class CompatTestBackend : public QObject
{
    Q_OBJECT
public:
    explicit CompatTestBackend(QObject *parent = nullptr)
        : QObject(parent)
    {
    }

    int bindCalls { 0 };
    int statusCalls { 0 };
    int lastStatus { -1 };

public slots:
    QString bindSignal(const QString &appName, const QString &signalName)
    {
        Q_UNUSED(appName)
        Q_UNUSED(signalName)
        ++bindCalls;
        return QStringLiteral("testsession");
    }

    void updateCooperationStatus(int status)
    {
        ++statusCalls;
        lastStatus = status;
    }

signals:
    void cooperationSignal(int type, const QString &message);
};

#endif   // COMPAT_TEST_BACKEND_H
