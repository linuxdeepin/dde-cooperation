// SPDX-FileCopyrightText: 2023-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef COMMONUTILS_H
#define COMMONUTILS_H

#include "log.h"

#include <QString>
#include <QStringList>

namespace deepin_cross {
class CommonUitls
{
public:
    static std::string getFirstIp();

    // Every usable local IPv4 address (running wired/Wi-Fi, non-virtual,
    // non-loopback), so multi-homed hosts can show all addresses a peer may
    // reach instead of only the interface that happens to come first.
    static QStringList getAllLocalIPv4Addresses();

    // Local address the kernel would use to reach `target`. On a multi-homed
    // host this is the only reliable choice for messages that tell the peer how
    // to connect back; falls back to getFirstIp() when target is empty.
    static std::string getIpForTarget(const QString &target);

    // True when `ip` is one of this host's non-loopback IPv4 interface
    // addresses.
    static bool isLocalAddress(const QString &ip);

    // True when `ip` shares an IPv4 subnet with any local non-virtual
    // interface. On a multi-homed host (wired + Wi-Fi) peers on every
    // attached network must be accepted, not just the one getFirstIp() picks.
    static bool isLocalSubnetAddress(const QString &ip);

    static void loadTranslator();

    static void initLog();

    static void shutdownLog();

    static QString elidedText(const QString &text, Qt::TextElideMode mode, int maxLength);

    static bool isFirstStart();

    static QString tipConfPath();

    static QString generateRandomPassword();

    static int getAvailablePort();

    static QString ipcServerName(const QString &appName);
private:
    static QString logDir();
    static bool detailLog();
    static bool isProcessRunning(const QString &processName);
    static bool isPortInUse(int port);
};
}

#endif   // COMMONUTILS_H
