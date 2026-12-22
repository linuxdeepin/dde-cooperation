// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "commonutils.h"
#include "qtcompat.h"

#include <QNetworkInterface>
#include <QCoreApplication>
#include <QStandardPaths>
#include <QTranslator>
#include <QDir>
#include <QCommandLineParser>
#include <QSettings>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QProcess>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QUdpSocket>

using namespace deepin_cross;

//random: 13628~23628
#define WEB_MIN_PORT 13628
#define WEB_MAX_PORT 23628

static bool isVirtualInterface(const QNetworkInterface &netInterface)
{
    QString name = netInterface.name().toLower();
    if (name.startsWith("virbr") || name.startsWith("vmnet")
        || name.startsWith("docker") || name.startsWith("veth")
        || name.startsWith("br-")) {
        DLOG << "Filtering virtual interface (by name):" << netInterface.name().toStdString();
        return true;
    }

    QString humanName = netInterface.humanReadableName().toLower();
    if (humanName.contains("vmware") || humanName.contains("virtualbox")
        || humanName.contains("hyper-v") || humanName.contains("virtual ethernet")
        || humanName.contains("vethernet") || humanName.contains("bluetooth")) {
        DLOG << "Filtering virtual interface (by humanReadableName):" << netInterface.humanReadableName().toStdString();
        return true;
    }

    return false;
}

std::string CommonUitls::getIpForTarget(const QString &target)
{
    if (!target.isEmpty()) {
        const QHostAddress address(target);
        if (!address.isNull()) {
            // A UDP connect sends no packet but makes the kernel pick the
            // interface (and source address) for the target route.
            QUdpSocket probe;
            probe.connectToHost(address, 9, QIODevice::WriteOnly);
            if (probe.waitForConnected(200)) {
                const QHostAddress local = probe.localAddress();
                if (!local.isNull() && local != QHostAddress::LocalHost) {
                    DLOG << "Local IP for target" << target.toStdString() << "is"
                         << local.toString().toStdString();
                    return local.toString().toStdString();
                }
            }
        }
    }
    return getFirstIp();
}

namespace {
// Same interface selection rules as getFirstIp(): running, wired or Wi-Fi,
// and not a virtual interface.
bool isUsableLocalInterface(const QNetworkInterface &netInterface)
{
    if (!netInterface.flags().testFlag(QNetworkInterface::IsRunning)
        || (netInterface.type() != QNetworkInterface::Ethernet
            && netInterface.type() != QNetworkInterface::Wifi)) {
        return false;
    }
    return !isVirtualInterface(netInterface);
}
}   // namespace

bool CommonUitls::isLocalAddress(const QString &ip)
{
    const QHostAddress target(ip);
    if (target.isNull() || target.protocol() != QAbstractSocket::IPv4Protocol)
        return false;
    foreach (const QNetworkInterface &netInterface, QNetworkInterface::allInterfaces()) {
        if (!isUsableLocalInterface(netInterface))
            continue;
        foreach (const QNetworkAddressEntry &entry, netInterface.addressEntries()) {
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol
                && entry.ip() == target) {
                return true;
            }
        }
    }
    return false;
}

bool CommonUitls::isLocalSubnetAddress(const QString &ip)
{
    const QHostAddress target(ip);
    if (target.isNull() || target.protocol() != QAbstractSocket::IPv4Protocol)
        return false;
    foreach (const QNetworkInterface &netInterface, QNetworkInterface::allInterfaces()) {
        if (!isUsableLocalInterface(netInterface))
            continue;
        foreach (const QNetworkAddressEntry &entry, netInterface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol
                || entry.ip() == QHostAddress::LocalHost)
                continue;
            const QHostAddress mask = entry.netmask();
            if (mask.isNull() || mask.protocol() != QAbstractSocket::IPv4Protocol)
                continue;
            const quint32 localNet = entry.ip().toIPv4Address() & mask.toIPv4Address();
            const quint32 targetNet = target.toIPv4Address() & mask.toIPv4Address();
            if (localNet == targetNet)
                return true;
        }
    }
    return false;
}

std::string CommonUitls::getFirstIp()
{
    DLOG << "Getting first available IP address";
    QString ip;
    // QNetworkInterface 类提供了一个主机 IP 地址和网络接口的列表
    foreach (QNetworkInterface netInterface, QNetworkInterface::allInterfaces()) {
        if (!netInterface.flags().testFlag(QNetworkInterface::IsRunning)
            || (netInterface.type() != QNetworkInterface::Ethernet
                && netInterface.type() != QNetworkInterface::Wifi)) {
            DLOG << "netInterface name:" << netInterface.name().toStdString();
            // 跳过非运行时, 非有线，非WiFi接口
            continue;
        }

        if (isVirtualInterface(netInterface)) {
            continue;
        }

        // 每个网络接口包含 0 个或多个 IP 地址
        QList<QNetworkAddressEntry> entryList = netInterface.addressEntries();
        // 遍历每一个 IP 地址
        foreach (QNetworkAddressEntry entry, entryList) {
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && entry.ip() != QHostAddress::LocalHost) {
                //IP地址
                ip = QString(entry.ip().toString());
                DLOG << "Found available IP: " << ip.toStdString() << "on interface:" << netInterface.name().toStdString();
                return ip.toStdString();
            }
        }
    }
    return ip.toStdString();
}

QStringList CommonUitls::getAllLocalIPv4Addresses()
{
    DLOG << "Getting all local IPv4 addresses";
    QStringList addresses;
    foreach (const QNetworkInterface &netInterface, QNetworkInterface::allInterfaces()) {
        if (!netInterface.flags().testFlag(QNetworkInterface::IsRunning)
            || (netInterface.type() != QNetworkInterface::Ethernet
                && netInterface.type() != QNetworkInterface::Wifi)) {
            continue;
        }

        if (isVirtualInterface(netInterface)) {
            continue;
        }

        foreach (const QNetworkAddressEntry &entry, netInterface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol
                || entry.ip() == QHostAddress::LocalHost) {
                continue;
            }
            const QString address = entry.ip().toString();
            if (!addresses.contains(address)) {
                addresses.append(address);
                DLOG << "Found local IPv4: " << address.toStdString()
                     << "on interface:" << netInterface.name().toStdString();
            }
        }
    }
    return addresses;
}

void CommonUitls::loadTranslator()
{
    qInfo() << "Loading translator for locale: " << QLocale::system().name();
    QStringList translateDirs;
#ifdef _WIN32
    translateDirs << QDir::currentPath() + QDir::separator() + "translations";
#endif

    auto dataDirs = QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation);
    for (auto &dir : dataDirs) {
        translateDirs << dir + QDir::separator() + qApp->applicationName() + QDir::separator() + "translations";
    }

    auto locale = QLocale::system();
    QStringList missingQmfiles;
    QStringList translateFilenames { QString("%1_%2").arg(qApp->applicationName()).arg(QLocale::system().name()) };
    const QStringList parseLocalNameList = locale.name().split("_", SKIP_EMPTY_PARTS);
    if (parseLocalNameList.length() > 0) {
        qInfo() << "parseLocalNameList:" << parseLocalNameList;
        translateFilenames << QString("%1_%2").arg(qApp->applicationName()).arg(parseLocalNameList.at(0));
    }

    for (const auto &translateFilename : translateFilenames) {
        for (const auto &dir : translateDirs) {
            QString translatePath = dir + QDir::separator() + translateFilename;
            if (QFile::exists(translatePath + ".qm")) {
                qDebug() << "load translate" << translatePath;
                qInfo() << "Successfully loaded translator: " << translatePath;
                auto translator = new QTranslator(qApp);
                translator->load(translatePath);
                qApp->installTranslator(translator);
                qApp->setProperty("dapp_locale", locale.name());
                return;
            }
        }

        if (locale.language() != QLocale::English) {
            qInfo() << "locale language:" << locale.language();
            missingQmfiles << translateFilename + ".qm";
        }
    }

    if (missingQmfiles.size() > 0) {
        qWarning() << qApp->applicationName() << "can not find qm files" << missingQmfiles;
    }
    qInfo() << "loadTranslator end";
}

void CommonUitls::initLog()
{
    qInfo() << "Initializing logger in directory: " << logDir();
    deepin_cross::Logger::GetInstance().init(logDir().toStdString(), qApp->applicationName().toStdString());
#ifdef QT_DEBUG
    deepin_cross::g_logLevel = deepin_cross::debug;
    LOG << "Debug build, set LogLevel " << deepin_cross::g_logLevel;
#endif

#ifdef linux
    QString logConfPath = QString("/usr/share/%1/")
                                  .arg(qApp->applicationName());   //  /usr/share/xx
#else
    QString logConfPath = logDir();
#endif
    QString configFile = logConfPath + "config.conf";   //日志级别配置
    QSettings settings(configFile, QSettings::IniFormat);
#ifndef linux
    // On Windows, create config file if not exists (logDir is user-writable)
    QFile file(configFile);
    if (!file.exists()) {
        settings.setValue("g_minLogLevel", 2);
        settings.sync();
    }
#endif

#ifndef QT_DEBUG
    int level = settings.value("g_minLogLevel", 2).toInt();
    LOG << "Release build, set LogLevel " << level;
    deepin_cross::g_logLevel = static_cast<deepin_cross::LogLevel>(level);

    QTimer *timer = new QTimer();
    QObject::connect(timer, &QTimer::timeout, [configFile] {
        QSettings settings(configFile, QSettings::IniFormat);
        int level = settings.value("g_minLogLevel", 2).toInt();
        auto logLevel = static_cast<deepin_cross::LogLevel>(level);
        if (deepin_cross::g_logLevel != logLevel) {
            deepin_cross::g_logLevel = logLevel;
            LOG << "Release build, update LogLevel " << level;
        }
    });
    timer->start(2000);
#endif
    if (detailLog()) {
        qInfo() << "detailLog";
        deepin_cross::g_logLevel = deepin_cross::debug; //详细日志输出
    }
}

void CommonUitls::shutdownLog()
{
    qInfo() << "Shutting down logger";
    deepin_cross::Logger::GetInstance().stop();
}

QString CommonUitls::elidedText(const QString &text, Qt::TextElideMode mode, int maxLength)
{
    qDebug() << "elidedText text:" << text << "mode:" << mode << "maxLength:" << maxLength;
    if (text.length() <= maxLength)
        return text;

    QString tmpText(text);
    switch (mode) {
    case Qt::ElideLeft:
        tmpText = tmpText.right(maxLength);
        tmpText.insert(0, "...");
        break;
    case Qt::ElideMiddle: {
        int charsToRemove = tmpText.length() - maxLength + 3;   // 3 represents the length of "..."
        int startRemoveIndex = (tmpText.length() - charsToRemove) / 2;
        tmpText.remove(startRemoveIndex, charsToRemove);
        tmpText.insert(startRemoveIndex, "...");
    } break;
    case Qt::ElideRight:
        tmpText = tmpText.left(maxLength) + "...";
        break;
    default:
        break;
    }

    qDebug() << "elidedText result:" << tmpText;
    return tmpText;
}

QString CommonUitls::tipConfPath()
{
    qInfo() << "tipConfPath";
    return logDir() + "tip.flag";
}

QString CommonUitls::logDir()
{
    qInfo() << "logDir";
    QString logPath = QString("%1/%2/%3/")
                              .arg(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation))
                              .arg(qApp->organizationName())
                              .arg(qApp->applicationName());   //~/.cache/deepin/xx

    QDir logDir(logPath);
    if (!logDir.exists()) {
        qInfo() << "logDir not exists";
        QDir().mkpath(logPath);
    }

    qInfo() << "logDir:" << logPath;
    return logPath;
}

bool CommonUitls::detailLog()
{
    qInfo() << "detailLog";
    QCommandLineParser parser;
    // 添加自定义选项和参数"-d"
    QCommandLineOption option("d", "Enable detail log");
    parser.addOption(option);

    // 解析命令行参数
    const auto &args = qApp->arguments();
    if (args.size() != 2 || !args.contains("-d")) {
        qInfo() << "false! args size:" << args.size();
        return false;
    }

    parser.process(args);

    // 判断选项是否存在
    bool detailMode = parser.isSet(option);
    qInfo() << "detailLog detailMode:" << detailMode;
    return detailMode;
}

bool CommonUitls::isProcessRunning(const QString &processName)
{
    qInfo() << "Checking if process is running: " << processName;
    QProcess ps;
    ps.start("pidof", QStringList() << processName);
    ps.waitForFinished();
    return ps.exitCode() == 0;
}

bool CommonUitls::isFirstStart()
{
    qInfo() << "isFirstStart";
    QString flagPath = QString("%1/%2/%3/first_run.flag")
                               .arg(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation))
                               .arg(qApp->organizationName())
                               .arg(qApp->applicationName());   //~/.cache/deepin/xx

    QFile flag(flagPath);
    if (flag.exists()) {
        qInfo() << "isFirstStart false";
        return false;
    }
    qInfo() << "isFirstStart true";
    if (flag.open(QIODevice::WriteOnly)) {
        LOG << "FirstStart";
        flag.close();
    } else {
        WLOG << "FirstStart Failed to create file: " << flagPath.toStdString();
    }
    return true;
}

QString CommonUitls::generateRandomPassword()
{
    qInfo() << "generateRandomPassword";
    QString password;
    for (int i = 0; i < 6; ++i) {
        int digit = QRandomGenerator::global()->bounded(10); // 生成0到9之间的随机数字
        password.append(QString::number(digit));
    }
    return password;
}

// 获取一个未被占用的随机端口
int CommonUitls::getAvailablePort()
{
    qInfo() << "Finding available port between " << WEB_MIN_PORT << " and " << WEB_MAX_PORT;
    QRandomGenerator *generator = QRandomGenerator::global();
    while (true) {
        int port = generator->bounded(WEB_MIN_PORT, WEB_MAX_PORT);
        if (!isPortInUse(port)) {
            qInfo() << "Found available port: " << port;
            return port;
        }
    }
}

// 检查端口是否被占用
bool CommonUitls::isPortInUse(int port)
{
    qInfo() << "isPortInUse port:" << port;
    QTcpSocket socket;
    socket.connectToHost("127.0.0.1", port);
    if (socket.waitForConnected(500)) {
        socket.disconnectFromHost();
        return true;
    }
    return false;
}

QString CommonUitls::ipcServerName(const QString &appName)
{
    qInfo() << "Generating IPC server name for application: " << appName;
    QString key = appName + ".ipc";
    // create ipc socket under user's tmp
    QString userKey = QString("%1/%2").arg(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation), key);
    if (userKey.isEmpty()) {
        qInfo() << "userKey is empty";
        userKey = QString("%1/%2").arg(QStandardPaths::writableLocation(QStandardPaths::TempLocation), key);
    }
    return userKey;
}