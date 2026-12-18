// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef MDNSSERVICE_H
#define MDNSSERVICE_H

#include "mdnsserviceinfo.h"
#include "dnsmessage.h"

#include <QAbstractSocket>
#include <QHostAddress>
#include <QMap>
#include <QObject>
#include <QUdpSocket>
#include <QTimer>
#include <QSet>

namespace cooperation_core {

class MdnsService : public QObject
{
    Q_OBJECT

public:
    enum error_t {
        noError = 0,
        serviceRegistrationFailed = -1,
        serviceNameCollision = -2,
        browserFailed = -3,
    };

    explicit MdnsService(QObject *parent = nullptr);
    ~MdnsService();

    void startServicePublish(const char *name, const char *type, const char *domain, quint16 port, quint32 interface = 0);
    void stopServicePublish();
    bool publishExists();

    void startBrowser(QString type, QAbstractSocket::NetworkLayerProtocol protocol = QAbstractSocket::IPv4Protocol);
    void stopBrowser();
    bool browserExists();

    void addServiceTxtRecord(QString nameOnly);
    void addServiceTxtRecord(QString name, QString value);
    void clearServiceTxtRecords();

    QMap<QString, MdnsServiceInfo> getServices() const { return m_services; }

Q_SIGNALS:
    void servicePublished();
    void serviceNameChanged(const QString &newName);
    void error(MdnsService::error_t);
    void serviceAdded(MdnsServiceInfo);
    void serviceUpdated(MdnsServiceInfo);
    void serviceRemoved(MdnsServiceInfo);

private Q_SLOTS:
    void onReadyRead();
    void onAnnounceTimer();
    void onCacheTimer();
    void onProbeTimeout();
    void onBrowserQueryTimer();
    void sendScheduledResponse();

private:
    void joinMulticastGroups();
    void leaveMulticastGroups();
    bool isOnLocalSubnet(const QHostAddress &address) const;
    void sendMessage(const DnsMessage &msg);
    void sendQuery(const QByteArray &serviceName, quint16 type, bool unicast = false,
                   bool includeKnownAnswers = true);
    void sendMulticastResponse(const DnsMessage &query);
    void sendUnicastResponse(const DnsMessage &query, const QByteArray &queryName,
                             quint16 queryType, const QHostAddress &target);
    void sendLegacyUnicastResponse(const DnsMessage &query, const QHostAddress &target,
                                   quint16 targetPort);

    void startProbing();
    void handleProbeResponse(const DnsMessage &msg);
    QString generateAlternativeName(const QString &name) const;

    void processMessage(const DnsMessage &msg, const QHostAddress &sender, quint16 senderPort);
    void processAnswer(const DnsResourceRecord &rr);
    void handlePtrRecord(const DnsResourceRecord &rr);
    void handleSrvRecord(const DnsResourceRecord &rr);
    void handleTxtRecord(const DnsResourceRecord &rr);
    void handleARecord(const DnsResourceRecord &rr);
    void handleAAAARecord(const DnsResourceRecord &rr);

    void announceService();
    void sendGoodbye();
    void pruneExpiredCache();
    void removeService(const QString &key);

    DnsMessage buildAnnouncementMessage(const DnsMessage *query = nullptr) const;
    DnsMessage buildGoodbyeMessage();
    DnsMessage buildQueryMessage(const QByteArray &name, quint16 type, bool unicast = false,
                                 bool includeKnownAnswers = true) const;

    QByteArray serviceFullName() const;

private:
    QUdpSocket *m_socketV4 = nullptr;
    QUdpSocket *m_socketV6 = nullptr;

    // Publishing state
    bool m_publishing = false;
    QString m_publishName;
    QString m_publishType;
    QString m_publishDomain;
    quint16 m_publishPort = 0;
    QMap<QByteArray, QByteArray> m_txtRecords;
    QList<QHostAddress> m_localAddresses;
    // Local interface subnets (address + prefix), used to prefer a peer
    // address that is routable from this machine.
    QList<QPair<QHostAddress, int>> m_localSubnets;

    // Announcement
    QTimer *m_announceTimer = nullptr;
    int m_announceCount = 0;
    int m_announceIntervalMs = MDNS_ANNOUNCE_INTERVAL_MS;

    // Probing (RFC 6762 §8.1 name conflict detection)
    QTimer *m_probeTimer = nullptr;
    bool m_probing = false;
    int m_probeAttempts = 0;

    // Browsing state
    bool m_browsing = false;
    QString m_browserType;
    QTimer *m_browserQueryTimer = nullptr;
    int m_browserQueryIntervalMs = MDNS_QUERY_INITIAL_INTERVAL_MS;
    bool m_browserQueryFirst = true;

    // Service cache
    QMap<QString, MdnsServiceInfo> m_services;

    // Service lifetime: instance name -> PTR expiry timestamp (ms since epoch).
    // PTR records use the long TTL and are what keeps a service in the list.
    QMap<QString, qint64> m_serviceExpiry;

    // Record freshness: RFC 6762 §10 recommends 120s for records containing a
    // host name (SRV/A/AAAA) and 75min for the others (PTR/TXT). Keeping these
    // separate prevents a 120s A record from deleting the whole service.
    QMap<QString, qint64> m_srvExpiry;
    QMap<QString, qint64> m_txtExpiry;
    QMap<QString, qint64> m_addressExpiryV4; // host name -> A expiry
    QMap<QString, qint64> m_addressExpiryV6; // host name -> AAAA expiry

    // Pending SRV/TXT/A resolution: instance name -> partial info
    QMap<QString, MdnsServiceInfo> m_pendingResolution;

    // Rate limiting: host name -> timestamp (ms) of the last A/AAAA query.
    // An SRV record is part of every announcement, so querying the host
    // address for each SRV makes the query trigger an announcement which
    // triggers another query, flooding the socket and the GUI thread.
    QMap<QString, qint64> m_lastAddressQuery;

    // Rate limiting: service instance -> timestamp of the last SRV/TXT query.
    QMap<QString, qint64> m_lastSrvQuery;
    // Backoff for repeated SRV/TXT resolution attempts.
    QMap<QString, int> m_srvQueryInterval;

    // RFC 6762 §6: multicast the same record at most once per second.
    // Every announcement contains all our records, so one global timestamp is
    // sufficient and stricter than tracking each record separately.
    qint64 m_lastMulticastMs = 0;

    // RFC 6762 §6: responses should be delayed by a random 20-120ms.
    QTimer *m_responseTimer = nullptr;
    bool m_responseScheduled = false;
    DnsMessage m_pendingResponse;

    // Cache pruning timer
    QTimer *m_cacheTimer = nullptr;

    // mDNS constants
    static constexpr quint16 MDNS_PORT = 5353;
    // RFC 6762 §10: 120s for records named by or containing a host name.
    static constexpr quint32 MDNS_TTL_HOST = 120;   // SRV / A / AAAA
    // RFC 6762 §10: 75 minutes for the other records.
    static constexpr quint32 MDNS_TTL_OTHER = 4500; // PTR / TXT
    static constexpr int MDNS_ANNOUNCE_INTERVAL_MS = 1000;
    static constexpr int MDNS_ANNOUNCE_COUNT = 3;
    static constexpr int MDNS_CACHE_CHECK_MS = 5000;
    static constexpr int MDNS_PROBE_WAIT_MS = 250;  // RFC 6762 §8.1
    static constexpr int MDNS_PROBE_MAX_ATTEMPTS = 3;
    static constexpr int MDNS_PROBE_START_DELAY_MAX_MS = 250; // RFC 6762 §8.1
    static constexpr int MDNS_ADDRESS_QUERY_INTERVAL_MS = 5000; // per host
    static constexpr int MDNS_RESOLVE_RETRY_MS = 5000; // SRV/TXT retry
    static constexpr int MDNS_RESPONSE_MIN_INTERVAL_MS = 1000; // per record
    static constexpr int MDNS_RESPONSE_DELAY_MIN_MS = 20; // RFC 6762 §6
    static constexpr int MDNS_RESPONSE_DELAY_MAX_MS = 120;
    static constexpr int MDNS_QUERY_FIRST_DELAY_MIN_MS = 20; // RFC 6762 §5.2
    static constexpr int MDNS_QUERY_FIRST_DELAY_MAX_MS = 120;
    static constexpr int MDNS_QUERY_INITIAL_INTERVAL_MS = 1000;
    static constexpr int MDNS_QUERY_MAX_INTERVAL_MS = 3600000; // 60 minutes
    static constexpr quint16 DNS_CLASS_QU = 0x8000; // QU bit in question class
};

} // namespace cooperation_core

#endif // MDNSSERVICE_H
