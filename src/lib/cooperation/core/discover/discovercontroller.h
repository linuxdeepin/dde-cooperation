// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef DISCOVERYCONTROLLER_H
#define DISCOVERYCONTROLLER_H

#include "global_defines.h"
#include "discover/deviceinfo.h"
#include <QObject>
#include "mdns/mdnsservice.h"

typedef QMap<QString, QString> StringMap;
Q_DECLARE_METATYPE(StringMap)

namespace cooperation_core {

class DiscoverControllerPrivate;
class DiscoverController : public QObject
{
    Q_OBJECT
public:
    static DiscoverController *instance();

    void init();

    void publish();
    void unpublish();
    void updatePublish();
    void refresh();
    void startDiscover();

    QList<DeviceInfoPointer> getOnlineDeviceList() const;
    DeviceInfoPointer findDeviceByIP(const QString &ip);
    static DeviceInfoPointer selfInfo();

    void updateDeviceState(const DeviceInfoPointer info);

    static bool isZeroConfDaemonActive();
    static bool openZeroConfDaemonDailog();

Q_SIGNALS:
    void deviceOnline(const QList<DeviceInfoPointer> &infoList);
    void deviceOffline(const QString &ip);
    void discoveryFinished(bool hasFound);


public Q_SLOTS:
    void updateHistoryDevices(const QMap<QString, QString> &connectMap);
    void onConnectHistoryUpdated();
    // Called when an explicit IP search ends without a result (for example the
    // peer rejected or canceled the IP direct request) so the UI can leave the
    // scanning page.
    void finishSearchWithoutResult();

private Q_SLOTS:
    void addService(MdnsServiceInfo zcs);
    void removeService(MdnsServiceInfo zcs);
    void updateService(MdnsServiceInfo zcs);

    void onDConfigValueChanged(const QString &config, const QString &key);
    void onAppAttributeChanged(const QString &group, const QString &key, const QVariant &value);

    void addSearchDeivce(const QString &info);

private:
    explicit DiscoverController(QObject *parent = nullptr);
    ~DiscoverController();

    void initZeroConf();
    void initConnect();
    void connectZeroConfSignals();
    void startServiceWaitLoop();
    void collectAvahiDevices();
    void collectOfflineHistoryDevices();
    void addPreservedHistoryDevices(const QList<DeviceInfoPointer> &preservedDevices);
    void addSearchDeviceIfExists();
    void refreshDeviceList();
    void finishDiscovery();
    void finishDiscoveryWithError(const QString &errorMsg);
    bool isVaildDevice(const DeviceInfoPointer info);
    DeviceInfoPointer parseDeviceJson(const QString &info);
    DeviceInfoPointer parseDeviceService(MdnsServiceInfo zcs);
    void deviceLosted(const QString &ip);

private:
    QSharedPointer<DiscoverControllerPrivate> d { nullptr };

    QString _connectedDevice;
    QStringList _historyDevices;
};

}   // namespace cooperation_core

#endif   // DISCOVERYCONTROLLER_H
