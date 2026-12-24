// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mdnsservice.h"
#include "dnsmessage.h"

#include <QHostAddress>
#include <QNetworkInterface>
#include <QSysInfo>
#include <QDateTime>
#include <QRandomGenerator>
#include <QRegularExpression>

namespace cooperation_core {

static const QHostAddress kMdnsV4Group("224.0.0.251");
static const QHostAddress kMdnsV6Group("ff02::fb");

MdnsService::MdnsService(QObject *parent)
    : QObject(parent)
{
    m_socketV4 = new QUdpSocket(this);
    m_socketV6 = new QUdpSocket(this);

    m_announceTimer = new QTimer(this);
    m_announceTimer->setSingleShot(false);
    connect(m_announceTimer, &QTimer::timeout, this, &MdnsService::onAnnounceTimer);

    m_cacheTimer = new QTimer(this);
    m_cacheTimer->setInterval(MDNS_CACHE_CHECK_MS);
    connect(m_cacheTimer, &QTimer::timeout, this, &MdnsService::onCacheTimer);
    m_cacheTimer->start();

    m_probeTimer = new QTimer(this);
    m_probeTimer->setSingleShot(true);
    connect(m_probeTimer, &QTimer::timeout, this, &MdnsService::onProbeTimeout);

    m_responseTimer = new QTimer(this);
    m_responseTimer->setSingleShot(true);
    connect(m_responseTimer, &QTimer::timeout, this, &MdnsService::sendScheduledResponse);

    m_browserQueryTimer = new QTimer(this);
    m_browserQueryTimer->setSingleShot(true);
    connect(m_browserQueryTimer, &QTimer::timeout, this, &MdnsService::onBrowserQueryTimer);

    connect(m_socketV4, &QUdpSocket::readyRead, this, &MdnsService::onReadyRead);
    connect(m_socketV6, &QUdpSocket::readyRead, this, &MdnsService::onReadyRead);
}

MdnsService::~MdnsService()
{
    if (m_publishing)
        sendGoodbye();
    stopBrowser();
    leaveMulticastGroups();
}

QByteArray MdnsService::serviceFullName() const
{
    return DnsMessage::fullName(m_publishName.toUtf8(),
                                m_publishType.toUtf8(),
                                m_publishDomain.toUtf8());
}

void MdnsService::joinMulticastGroups()
{
    // Bind IPv4 socket
    if (m_socketV4->state() != QAbstractSocket::BoundState) {
        m_socketV4->bind(QHostAddress::AnyIPv4, MDNS_PORT,
                         QAbstractSocket::ShareAddress | QAbstractSocket::ReuseAddressHint);
    }
    m_socketV4->joinMulticastGroup(kMdnsV4Group);

    // Bind IPv6 socket
    if (m_socketV6->state() != QAbstractSocket::BoundState) {
        m_socketV6->bind(QHostAddress::AnyIPv6, MDNS_PORT,
                         QAbstractSocket::ShareAddress | QAbstractSocket::ReuseAddressHint);
    }
    m_socketV6->joinMulticastGroup(kMdnsV6Group);

    // Join on all UP+Multicast interfaces
    const auto interfaces = QNetworkInterface::allInterfaces();
    for (const auto &iface : interfaces) {
        if (!(iface.flags() & QNetworkInterface::IsUp) ||
            !(iface.flags() & QNetworkInterface::IsRunning) ||
            !(iface.flags() & QNetworkInterface::CanMulticast))
            continue;
        m_socketV4->joinMulticastGroup(kMdnsV4Group, iface);
        m_socketV6->joinMulticastGroup(kMdnsV6Group, iface);
    }

    // Collect local addresses for responding to A/AAAA queries. Loopback,
    // duplicate and unusable addresses must never be advertised.
    m_localAddresses.clear();
    m_localSubnets.clear();
    QSet<QString> seenAddresses;
    for (const auto &iface : interfaces) {
        if (!(iface.flags() & QNetworkInterface::IsUp) ||
            !(iface.flags() & QNetworkInterface::IsRunning) ||
            !(iface.flags() & QNetworkInterface::CanMulticast) ||
            (iface.flags() & QNetworkInterface::IsLoopBack))
            continue;
        const auto entries = iface.addressEntries();
        for (const auto &entry : entries) {
            const QHostAddress ip = entry.ip();
            if (ip.isNull() || ip.isLoopback() || ip.isMulticast())
                continue;
            if (ip.protocol() == QAbstractSocket::IPv4Protocol &&
                ip.toString().startsWith(QStringLiteral("169.254.")))
                continue; // unusable IPv4 link-local address
            const QString key = ip.toString();
            if (seenAddresses.contains(key))
                continue;
            seenAddresses.insert(key);
            m_localAddresses.append(ip);
            m_localSubnets.append({ ip, entry.prefixLength() });
        }
    }
}

bool MdnsService::isOnLocalSubnet(const QHostAddress &address) const
{
    if (address.isNull())
        return false;

    for (const auto &subnet : m_localSubnets) {
        if (address.protocol() == subnet.first.protocol()
            && address.isInSubnet(subnet.first, subnet.second))
            return true;
    }
    return false;
}

void MdnsService::leaveMulticastGroups()
{
    if (m_socketV4->state() == QAbstractSocket::BoundState)
        m_socketV4->leaveMulticastGroup(kMdnsV4Group);
    if (m_socketV6->state() == QAbstractSocket::BoundState)
        m_socketV6->leaveMulticastGroup(kMdnsV6Group);
}

void MdnsService::sendMessage(const DnsMessage &msg)
{
    const QByteArray data = msg.serialize();
    const auto interfaces = QNetworkInterface::allInterfaces();

    // Send the multicast packet on every usable interface. With more than one
    // network card the kernel would otherwise pick the default route interface
    // only, so a peer on the other network would never see our announcements.
    auto sendOnAllInterfaces = [&interfaces, &data](QUdpSocket *socket,
                                                    const QHostAddress &group,
                                                    QAbstractSocket::NetworkLayerProtocol protocol) {
        if (socket->state() != QAbstractSocket::BoundState)
            return;

        bool sent = false;
        for (const auto &iface : interfaces) {
            if (!(iface.flags() & QNetworkInterface::IsUp)
                || !(iface.flags() & QNetworkInterface::IsRunning)
                || !(iface.flags() & QNetworkInterface::CanMulticast)
                || (iface.flags() & QNetworkInterface::IsLoopBack))
                continue;

            bool hasAddress = false;
            for (const auto &entry : iface.addressEntries()) {
                if (entry.ip().protocol() == protocol) {
                    hasAddress = true;
                    break;
                }
            }
            if (!hasAddress)
                continue;

            socket->setMulticastInterface(iface);
            socket->writeDatagram(data, group, MDNS_PORT);
            sent = true;
        }

        if (!sent)
            socket->writeDatagram(data, group, MDNS_PORT);
    };

    sendOnAllInterfaces(m_socketV4, kMdnsV4Group, QAbstractSocket::IPv4Protocol);
    sendOnAllInterfaces(m_socketV6, kMdnsV6Group, QAbstractSocket::IPv6Protocol);
}

DnsMessage MdnsService::buildQueryMessage(const QByteArray &name, quint16 type, bool unicast,
                                          bool includeKnownAnswers) const
{
    DnsMessage msg;
    msg.header.id = 0; // mDNS queries use ID 0
    msg.header.flags = 0;
    msg.header.qdCount = 1;

    DnsQuestion q;
    q.name = name;
    q.type = type;
    // RFC 6762 §5.4: set the QU (unicast-response) bit when a unicast
    // response is desired (e.g. during probing).
    q.qClass = unicast ? (DNS_CLASS_IN | DNS_CLASS_QU) : DNS_CLASS_IN;
    msg.questions.append(q);

    if (!includeKnownAnswers)
        return msg;

    // RFC 6762 §7.1: carry records we already have in the query so
    // responders can suppress duplicate answers. The TTL is the remaining
    // lifetime and the record is only listed while at least half of its
    // original TTL is left.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    auto appendKnown = [&msg](DnsResourceRecord rr, const QByteArray &rrName,
                              quint16 rrType, quint32 ttl) {
        rr.name = rrName;
        rr.type = rrType;
        rr.rClass = DNS_CLASS_IN; // cache-flush is valid in responses only
        rr.ttl = ttl;
        msg.answers.append(rr);
    };

    if (type == DNS_TYPE_PTR) {
        for (auto it = m_serviceExpiry.constBegin(); it != m_serviceExpiry.constEnd(); ++it) {
            const qint64 remaining = it.value() - now;
            if (remaining < qint64(MDNS_TTL_OTHER) * 500)
                continue;
            DnsResourceRecord rr;
            rr.ptrName = it.key().toUtf8();
            appendKnown(rr, name, DNS_TYPE_PTR, static_cast<quint32>(remaining / 1000));
        }
    } else if (type == DNS_TYPE_SRV || type == DNS_TYPE_TXT) {
        const QString key = QString::fromUtf8(name);
        MdnsServiceInfo info = m_services.value(key);
        if (!info)
            info = m_pendingResolution.value(key);
        if (info) {
            if (type == DNS_TYPE_SRV) {
                const qint64 remaining = m_srvExpiry.value(key, 0) - now;
                if (remaining >= qint64(MDNS_TTL_HOST) * 500 && !info->host().isEmpty()) {
                    DnsResourceRecord rr;
                    rr.srvPriority = 0;
                    rr.srvWeight = 0;
                    rr.srvPort = info->port();
                    rr.srvTarget = info->host().toUtf8();
                    appendKnown(rr, name, DNS_TYPE_SRV, static_cast<quint32>(remaining / 1000));
                }
            } else {
                const qint64 remaining = m_txtExpiry.value(key, 0) - now;
                if (remaining >= qint64(MDNS_TTL_OTHER) * 500) {
                    DnsResourceRecord rr;
                    rr.txtEntries = info->txt();
                    appendKnown(rr, name, DNS_TYPE_TXT, static_cast<quint32>(remaining / 1000));
                }
            }
        }
    } else if (type == DNS_TYPE_A || type == DNS_TYPE_AAAA) {
        const QString host = QString::fromUtf8(name);
        const auto &expiryMap = (type == DNS_TYPE_A) ? m_addressExpiryV4 : m_addressExpiryV6;
        const qint64 remaining = expiryMap.value(host, 0) - now;
        if (remaining >= qint64(MDNS_TTL_HOST) * 500) {
            for (const auto &svc : m_services) {
                if (!svc || svc->host() != host || svc->ip().isNull())
                    continue;
                const QHostAddress ip = svc->ip();
                if ((type == DNS_TYPE_A && ip.protocol() != QAbstractSocket::IPv4Protocol) ||
                    (type == DNS_TYPE_AAAA && ip.protocol() != QAbstractSocket::IPv6Protocol))
                    continue;
                DnsResourceRecord rr;
                rr.aAddress = ip;
                appendKnown(rr, name, type, static_cast<quint32>(remaining / 1000));
                break;
            }
        }
    }

    msg.header.anCount = static_cast<quint16>(msg.answers.size());
    return msg;
}

void MdnsService::sendQuery(const QByteArray &serviceName, quint16 type, bool unicast,
                            bool includeKnownAnswers)
{
    sendMessage(buildQueryMessage(serviceName, type, unicast, includeKnownAnswers));
}

DnsMessage MdnsService::buildAnnouncementMessage(const DnsMessage *query) const
{
    DnsMessage msg;
    msg.header.id = 0;
    msg.header.flags = DnsFlags::QR_RESPONSE | DnsFlags::AA;
    msg.header.anCount = 0;

    const QByteArray fullName = serviceFullName();
    const QByteArray ptrName = DnsMessage::fullName("", m_publishType.toUtf8(), m_publishDomain.toUtf8());
    const QByteArray hostName = QSysInfo::machineHostName().toUtf8() + "." + m_publishDomain.toUtf8();

    // RFC 6762 §7.1: do not answer a record the querier already listed in its
    // known-answer section with at least half of the true TTL remaining.
    auto knownPtr = [query, &ptrName, &fullName]() {
        if (!query)
            return false;
        for (const auto &rr : query->answers) {
            if (rr.type == DNS_TYPE_PTR && rr.name == ptrName &&
                rr.ptrName == fullName && rr.ttl >= MDNS_TTL_OTHER / 2)
                return true;
        }
        return false;
    };
    auto knownSrv = [query, &fullName, &hostName, this]() {
        if (!query)
            return false;
        for (const auto &rr : query->answers) {
            if (rr.type == DNS_TYPE_SRV && rr.name == fullName &&
                rr.srvTarget == hostName && rr.srvPort == m_publishPort &&
                rr.ttl >= MDNS_TTL_HOST / 2)
                return true;
        }
        return false;
    };
    auto knownTxt = [query, &fullName, this]() {
        if (!query)
            return false;
        for (const auto &rr : query->answers) {
            if (rr.type == DNS_TYPE_TXT && rr.name == fullName &&
                rr.txtEntries == m_txtRecords && rr.ttl >= MDNS_TTL_OTHER / 2)
                return true;
        }
        return false;
    };
    auto knownAddress = [query, &hostName](const QHostAddress &addr, quint16 type) {
        if (!query)
            return false;
        for (const auto &rr : query->answers) {
            if (rr.type == type && rr.name == hostName &&
                rr.aAddress == addr && rr.ttl >= MDNS_TTL_HOST / 2)
                return true;
        }
        return false;
    };

    // PTR record: <type>.<domain> -> <instance>.<type>.<domain>
    if (!knownPtr()) {
        DnsResourceRecord rr;
        rr.name = ptrName;
        rr.type = DNS_TYPE_PTR;
        rr.rClass = DNS_CLASS_IN;
        rr.ttl = MDNS_TTL_OTHER;
        rr.ptrName = fullName;
        msg.answers.append(rr);
    }

    // SRV record: <instance>.<type>.<domain> -> host:port
    if (!knownSrv()) {
        DnsResourceRecord rr;
        rr.name = fullName;
        rr.type = DNS_TYPE_SRV;
        rr.rClass = DNS_CLASS_CACHE_FLUSH;
        rr.ttl = MDNS_TTL_HOST;
        rr.srvPriority = 0;
        rr.srvWeight = 0;
        rr.srvPort = m_publishPort;
        rr.srvTarget = hostName;
        msg.answers.append(rr);
    }

    // TXT record
    if (!knownTxt()) {
        DnsResourceRecord rr;
        rr.name = fullName;
        rr.type = DNS_TYPE_TXT;
        rr.rClass = DNS_CLASS_CACHE_FLUSH;
        rr.ttl = MDNS_TTL_OTHER;
        rr.txtEntries = m_txtRecords;
        msg.answers.append(rr);
    }

    // A records (IPv4)
    for (const auto &addr : m_localAddresses) {
        if (addr.protocol() != QAbstractSocket::IPv4Protocol)
            continue;
        if (knownAddress(addr, DNS_TYPE_A))
            continue;
        DnsResourceRecord rr;
        rr.name = hostName;
        rr.type = DNS_TYPE_A;
        rr.rClass = DNS_CLASS_CACHE_FLUSH;
        rr.ttl = MDNS_TTL_HOST;
        rr.aAddress = addr;
        msg.answers.append(rr);
    }

    // AAAA records (IPv6)
    for (const auto &addr : m_localAddresses) {
        if (addr.protocol() != QAbstractSocket::IPv6Protocol)
            continue;
        if (knownAddress(addr, DNS_TYPE_AAAA))
            continue;
        DnsResourceRecord rr;
        rr.name = hostName;
        rr.type = DNS_TYPE_AAAA;
        rr.rClass = DNS_CLASS_CACHE_FLUSH;
        rr.ttl = MDNS_TTL_HOST;
        rr.aAddress = addr;
        msg.answers.append(rr);
    }

    msg.header.anCount = static_cast<quint16>(msg.answers.size());
    return msg;
}

DnsMessage MdnsService::buildGoodbyeMessage()
{
    DnsMessage msg = buildAnnouncementMessage();
    // Set TTL=0 for all records (goodbye)
    for (auto &rr : msg.answers)
        rr.ttl = 0;
    return msg;
}

void MdnsService::sendUnicastResponse(const DnsMessage &query, const QByteArray &queryName,
                                      quint16 queryType, const QHostAddress &target)
{
    DnsMessage msg = buildAnnouncementMessage(&query);
    // Filter answers to only include records matching the query
    QList<DnsResourceRecord> filtered;
    for (const auto &rr : msg.answers) {
        if (rr.name == queryName && (rr.type == queryType || queryType == DNS_TYPE_ANY))
            filtered.append(rr);
    }
    if (filtered.isEmpty())
        return;
    msg.answers = filtered;
    msg.header.anCount = static_cast<quint16>(filtered.size());

    QByteArray data = msg.serialize();
    quint16 port = MDNS_PORT;
    if (target.protocol() == QAbstractSocket::IPv4Protocol && m_socketV4->state() == QAbstractSocket::BoundState)
        m_socketV4->writeDatagram(data, target, port);
    else if (target.protocol() == QAbstractSocket::IPv6Protocol && m_socketV6->state() == QAbstractSocket::BoundState)
        m_socketV6->writeDatagram(data, target, port);
}

void MdnsService::sendLegacyUnicastResponse(const DnsMessage &query, const QHostAddress &target,
                                            quint16 targetPort)
{
    DnsMessage msg = buildAnnouncementMessage(&query);
    QList<DnsResourceRecord> filtered;
    for (const auto &rr : msg.answers) {
        for (const auto &q : query.questions) {
            if (rr.name == q.name && (rr.type == q.type || q.type == DNS_TYPE_ANY)) {
                filtered.append(rr);
                break;
            }
        }
    }
    if (filtered.isEmpty())
        return;

    // RFC 6762 §6.7: conventional unicast response — repeat the query ID and
    // questions, cap TTLs at 10 seconds, and never set the cache-flush bit.
    DnsMessage resp;
    resp.header.id = query.header.id;
    resp.header.flags = DnsFlags::QR_RESPONSE | DnsFlags::AA;
    resp.questions = query.questions;
    resp.header.qdCount = static_cast<quint16>(resp.questions.size());
    for (auto &rr : filtered) {
        rr.ttl = qMin<quint32>(rr.ttl, 10);
        rr.rClass = static_cast<quint16>(rr.rClass & 0x7FFF);
    }
    resp.answers = filtered;
    resp.header.anCount = static_cast<quint16>(filtered.size());

    QByteArray data = resp.serialize();
    if (target.protocol() == QAbstractSocket::IPv4Protocol && m_socketV4->state() == QAbstractSocket::BoundState)
        m_socketV4->writeDatagram(data, target, targetPort);
    else if (target.protocol() == QAbstractSocket::IPv6Protocol && m_socketV6->state() == QAbstractSocket::BoundState)
        m_socketV6->writeDatagram(data, target, targetPort);
}

void MdnsService::startProbing()
{
    m_probing = true;
    m_probeAttempts = 0;
    // RFC 6762 §8.1: wait a random 0-250ms before the first probe query.
    QTimer::singleShot(QRandomGenerator::global()->bounded(0, MDNS_PROBE_START_DELAY_MAX_MS + 1),
                       this, &MdnsService::onProbeTimeout);
}

void MdnsService::onProbeTimeout()
{
    if (!m_probing)
        return;

    if (m_probeAttempts >= MDNS_PROBE_MAX_ATTEMPTS) {
        // No conflict detected — proceed with announcement
        m_probing = false;
        m_announceCount = 0;
        m_announceIntervalMs = MDNS_ANNOUNCE_INTERVAL_MS;
        announceService();
        m_announceTimer->setInterval(m_announceIntervalMs);
        m_announceTimer->start();
        return;
    }

    m_probeAttempts++;

    // RFC 6762 §8.1: probe by querying for our proposed service instance name.
    // A probing host must not consult its cache, so no known answers.
    QByteArray fullName = serviceFullName();
    sendQuery(fullName, DNS_TYPE_ANY, true, false);

    // Wait for responses; if none conflict, retry up to MDNS_PROBE_MAX_ATTEMPTS
    m_probeTimer->start(MDNS_PROBE_WAIT_MS);
}

void MdnsService::handleProbeResponse(const DnsMessage &msg)
{
    if (!m_probing)
        return;

    QByteArray fullName = serviceFullName();
    const QByteArray hostName = QSysInfo::machineHostName().toUtf8() + "." + m_publishDomain.toUtf8();

    // RFC 6762 §8.1: a response only proves a conflict if it contains the same
    // record name with *different* data. Another responder on this host (the
    // compatibility daemon) may legitimately advertise the same instance with
    // identical SRV/TXT records; renaming in that case makes us lose our own
    // name and show up as a second device.
    bool conflict = false;
    for (const auto &rr : msg.answers) {
        if (rr.ttl == 0)
            continue; // goodbye, the record is leaving
        if (rr.name == fullName) {
            if (rr.type == DNS_TYPE_SRV) {
                if (rr.srvTarget != hostName || rr.srvPort != m_publishPort) {
                    conflict = true;
                    break;
                }
            } else if (rr.type == DNS_TYPE_TXT) {
                if (rr.txtEntries != m_txtRecords) {
                    conflict = true;
                    break;
                }
            }
        } else if (rr.name == hostName && (rr.type == DNS_TYPE_A || rr.type == DNS_TYPE_AAAA)) {
            bool isLocalAddress = false;
            for (const auto &addr : m_localAddresses) {
                if (addr == rr.aAddress) {
                    isLocalAddress = true;
                    break;
                }
            }
            if (!isLocalAddress) {
                conflict = true;
                break;
            }
        }
    }

    if (conflict) {
        // Conflict detected — rename and restart probing
        m_publishName = generateAlternativeName(m_publishName);
        m_probeAttempts = 0;
        m_probeTimer->stop();
        Q_EMIT serviceNameChanged(m_publishName);
        onProbeTimeout();
    }
}

QString MdnsService::generateAlternativeName(const QString &name) const
{
    // RFC 6762 §8.1 / Appendix A: append "(N)" or increment existing suffix
    QRegularExpression rx(QStringLiteral("^(.*)\\((\\d+)\\)$"));
    auto match = rx.match(name);
    if (match.hasMatch()) {
        int n = match.captured(2).toInt() + 1;
        return match.captured(1) + QStringLiteral("(%1)").arg(n);
    }
    return name + QStringLiteral(" (2)");
}

void MdnsService::announceService()
{
    sendMessage(buildAnnouncementMessage());
    m_lastMulticastMs = QDateTime::currentMSecsSinceEpoch();
}

void MdnsService::sendMulticastResponse(const DnsMessage &query)
{
    // RFC 6762 §7.1: known answers are removed while building the response.
    DnsMessage response = buildAnnouncementMessage(&query);
    if (response.answers.isEmpty())
        return;

    m_pendingResponse = response;
    m_responseScheduled = true;
    // RFC 6762 §6: delay multicast responses by a random 20-120ms.
    m_responseTimer->start(QRandomGenerator::global()->bounded(
        MDNS_RESPONSE_DELAY_MIN_MS, MDNS_RESPONSE_DELAY_MAX_MS + 1));
}

void MdnsService::sendScheduledResponse()
{
    if (!m_responseScheduled)
        return;
    m_responseScheduled = false;
    if (!m_publishing || m_probing || m_pendingResponse.answers.isEmpty())
        return;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // A forced announcement (startup or probe defense) may have been sent while
    // the random response delay was running. It already carried every record,
    // so sending this one too would multicast the same data twice inside the
    // RFC 6762 §6 one-second window.
    if (now - m_lastMulticastMs < MDNS_RESPONSE_MIN_INTERVAL_MS) {
        m_pendingResponse = DnsMessage();
        return;
    }

    sendMessage(m_pendingResponse);
    m_pendingResponse = DnsMessage();
    m_lastMulticastMs = now;
}

void MdnsService::sendGoodbye()
{
    sendMessage(buildGoodbyeMessage());
}

void MdnsService::onAnnounceTimer()
{
    m_announceCount++;
    if (m_announceCount >= MDNS_ANNOUNCE_COUNT) {
        m_announceTimer->stop();
        Q_EMIT servicePublished();
        return;
    }
    announceService();
    // RFC 6762 §8.3: after the two announcements one second apart, the
    // interval between unsolicited responses must at least double.
    m_announceIntervalMs = qMin(m_announceIntervalMs * 2, MDNS_QUERY_MAX_INTERVAL_MS);
    m_announceTimer->setInterval(m_announceIntervalMs);
}

void MdnsService::onCacheTimer()
{
    pruneExpiredCache();
}

void MdnsService::pruneExpiredCache()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    // 1. Service lifetime is governed by the PTR record (long TTL). A 120s
    //    SRV/TXT/A record expiring must not remove the service itself.
    for (auto it = m_serviceExpiry.begin(); it != m_serviceExpiry.end();) {
        if (it.value() <= now) {
            const QString key = it.key();
            it = m_serviceExpiry.erase(it);
            removeService(key);
        } else {
            ++it;
        }
    }

    // Repeated SRV/TXT resolution uses the RFC 6762 §5.2 backoff: 5s, 10s,
    // 20s, ... capped at one hour.
    auto querySrv = [this, now](const QString &key, bool wantSrv, bool wantTxt) {
        const int interval = m_srvQueryInterval.value(key, MDNS_RESOLVE_RETRY_MS);
        if (now - m_lastSrvQuery.value(key, 0) < interval)
            return;
        m_lastSrvQuery.insert(key, now);
        m_srvQueryInterval.insert(key, qMin(interval * 2, MDNS_QUERY_MAX_INTERVAL_MS));
        if (wantSrv)
            sendQuery(key.toUtf8(), DNS_TYPE_SRV);
        if (wantTxt)
            sendQuery(key.toUtf8(), DNS_TYPE_TXT);
    };

    // 2. Pending services: keep asking for SRV/TXT records.
    for (auto it = m_pendingResolution.constBegin(); it != m_pendingResolution.constEnd(); ++it)
        querySrv(it.key(), true, true);

    // 3. Known services: refresh only the records that actually expired
    //    (SRV 120s, TXT 75min).
    for (auto it = m_services.constBegin(); it != m_services.constEnd(); ++it) {
        const QString key = it.key();
        const bool srvExpired = m_srvExpiry.value(key, 0) <= now;
        const bool txtExpired = m_txtExpiry.value(key, 0) <= now;
        if (srvExpired || txtExpired)
            querySrv(key, srvExpired, txtExpired);
    }

    // 4. Host addresses expire after 120s. Drop the stale address, tell the
    //    UI, and query it again (rate-limited).
    auto expireAddresses = [this, now](QMap<QString, qint64> &expiryMap, quint16 type) {
        const auto protocol = (type == DNS_TYPE_A) ? QAbstractSocket::IPv4Protocol
                                                   : QAbstractSocket::IPv6Protocol;
        for (auto it = expiryMap.begin(); it != expiryMap.end();) {
            if (it.value() > now) {
                ++it;
                continue;
            }
            const QString host = it.key();
            it = expiryMap.erase(it);

            for (auto sit = m_services.begin(); sit != m_services.end(); ++sit) {
                MdnsServiceInfo info = sit.value();
                if (!info || info->host() != host)
                    continue;
                const QHostAddress ip = info->ip();
                if (ip.isNull() || ip.protocol() != protocol)
                    continue;
                info->setIp(QHostAddress());
                Q_EMIT serviceUpdated(info);
            }
            for (auto pit = m_pendingResolution.begin(); pit != m_pendingResolution.end(); ++pit) {
                MdnsServiceInfo info = pit.value();
                if (!info || info->host() != host)
                    continue;
                const QHostAddress ip = info->ip();
                if (!ip.isNull() && ip.protocol() == protocol)
                    info->setIp(QHostAddress());
            }

            if (now - m_lastAddressQuery.value(host, 0) >= MDNS_ADDRESS_QUERY_INTERVAL_MS) {
                m_lastAddressQuery.insert(host, now);
                sendQuery(host.toUtf8(), type);
            }
        }
    };
    expireAddresses(m_addressExpiryV4, DNS_TYPE_A);
    expireAddresses(m_addressExpiryV6, DNS_TYPE_AAAA);

    // Drop stale rate-limit bookkeeping so it cannot grow without bound.
    const qint64 queryCutoff = now - MDNS_ADDRESS_QUERY_INTERVAL_MS * 12LL;
    for (auto it = m_lastAddressQuery.begin(); it != m_lastAddressQuery.end();) {
        if (it.value() < queryCutoff)
            it = m_lastAddressQuery.erase(it);
        else
            ++it;
    }
    const qint64 srvCutoff = now - MDNS_QUERY_MAX_INTERVAL_MS;
    for (auto it = m_lastSrvQuery.begin(); it != m_lastSrvQuery.end();) {
        if (it.value() < srvCutoff)
            it = m_lastSrvQuery.erase(it);
        else
            ++it;
    }
}

void MdnsService::removeService(const QString &key)
{
    m_serviceExpiry.remove(key);
    m_srvExpiry.remove(key);
    m_txtExpiry.remove(key);
    m_lastSrvQuery.remove(key);
    m_srvQueryInterval.remove(key);
    MdnsServiceInfo info = m_services.take(key);
    m_pendingResolution.remove(key);
    if (info)
        Q_EMIT serviceRemoved(info);
}

void MdnsService::startServicePublish(const char *name, const char *type, const char *domain, quint16 port, quint32 interface)
{
    Q_UNUSED(interface)

    if (m_publishing)
        stopServicePublish();

    m_publishName = QString::fromUtf8(name);
    m_publishType = QString::fromUtf8(type);
    m_publishDomain = QString::fromUtf8(domain);
    m_publishPort = port;
    m_publishing = true;

    joinMulticastGroups();

    // RFC 6762 §8.1: probe for name conflicts before announcing
    startProbing();
}

void MdnsService::stopServicePublish()
{
    if (!m_publishing)
        return;

    m_probeTimer->stop();
    m_probing = false;
    m_announceTimer->stop();
    m_responseTimer->stop();
    m_responseScheduled = false;
    m_pendingResponse = DnsMessage();
    sendGoodbye();
    m_publishing = false;
}

bool MdnsService::publishExists()
{
    return m_publishing;
}

void MdnsService::startBrowser(QString type, QAbstractSocket::NetworkLayerProtocol protocol)
{
    Q_UNUSED(protocol)

    if (m_browsing)
        return;

    m_browsing = true;
    m_browserType = type;

    joinMulticastGroups();

    m_browserQueryFirst = true;
    m_browserQueryIntervalMs = MDNS_QUERY_INITIAL_INTERVAL_MS;
    // RFC 6762 §5.2: delay the first query by a random 20-120ms.
    m_browserQueryTimer->start(QRandomGenerator::global()->bounded(
        MDNS_QUERY_FIRST_DELAY_MIN_MS, MDNS_QUERY_FIRST_DELAY_MAX_MS + 1));
}

void MdnsService::stopBrowser()
{
    m_browserQueryTimer->stop();
    m_browsing = false;
}

void MdnsService::onBrowserQueryTimer()
{
    if (!m_browsing)
        return;

    const QByteArray ptrName = m_browserType.toUtf8() + ".local";
    sendQuery(ptrName, DNS_TYPE_PTR);

    // RFC 6762 §5.2: the first retry is one second later, then the interval
    // between successive queries at least doubles (capped at one hour).
    if (m_browserQueryFirst) {
        m_browserQueryFirst = false;
        m_browserQueryIntervalMs = MDNS_QUERY_INITIAL_INTERVAL_MS;
    } else {
        m_browserQueryIntervalMs = qMin(m_browserQueryIntervalMs * 2,
                                        MDNS_QUERY_MAX_INTERVAL_MS);
    }
    m_browserQueryTimer->start(m_browserQueryIntervalMs);
}

bool MdnsService::browserExists()
{
    return m_browsing;
}

void MdnsService::addServiceTxtRecord(QString nameOnly)
{
    m_txtRecords.insert(nameOnly.toUtf8(), QByteArray());
}

void MdnsService::addServiceTxtRecord(QString name, QString value)
{
    m_txtRecords.insert(name.toUtf8(), value.toUtf8());
}

void MdnsService::clearServiceTxtRecords()
{
    m_txtRecords.clear();
}

void MdnsService::onReadyRead()
{
    QUdpSocket *sock = qobject_cast<QUdpSocket *>(sender());
    if (!sock)
        return;

    while (sock->hasPendingDatagrams()) {
        QByteArray data;
        data.resize(sock->pendingDatagramSize());
        QHostAddress sender;
        quint16 senderPort = 0;
        sock->readDatagram(data.data(), data.size(), &sender, &senderPort);

        DnsMessage msg = DnsMessage::parse(data);
        processMessage(msg, sender, senderPort);
    }
}

void MdnsService::processMessage(const DnsMessage &msg, const QHostAddress &sender, quint16 senderPort)
{
    bool isResponse = (msg.header.flags & DnsFlags::QR_RESPONSE);

    // RFC 6762 §8.1: check probe responses during probing phase
    if (isResponse && m_probing) {
        handleProbeResponse(msg);
        if (m_probing)
            return;
        // Probing finished successfully — fall through to process answers
    }

    if (!isResponse) {
        // This is a query — check if it asks about our service
        // Only respond after probing is complete
        if (!m_publishing || m_probing)
            return;

        // RFC 6762 §6.7: a query from a source port other than 5353 comes from
        // a one-shot resolver; answer it with a conventional unicast response
        // that repeats the query ID and question, with TTLs capped at 10s.
        if (senderPort != MDNS_PORT) {
            sendLegacyUnicastResponse(msg, sender, senderPort);
            return;
        }

        QByteArray fullName = serviceFullName();
        QByteArray ptrName = DnsMessage::fullName("", m_publishType.toUtf8(), m_publishDomain.toUtf8());
        QByteArray hostName = QSysInfo::machineHostName().toUtf8() + "." + m_publishDomain.toUtf8();

        bool shouldRespond = false;
        bool wantUnicast = false;
        QByteArray matchedName;
        quint16 matchedType = DNS_TYPE_ANY;
        for (const auto &q : msg.questions) {
            // RFC 6762 §5.4: strip QU bit from class before comparison
            quint16 qClass = q.qClass & ~DNS_CLASS_QU;
            Q_UNUSED(qClass)
            bool qu = (q.qClass & DNS_CLASS_QU);

            if ((q.name == ptrName && (q.type == DNS_TYPE_PTR || q.type == DNS_TYPE_ANY))) {
                shouldRespond = true;
                wantUnicast = qu;
                matchedName = q.name;
                matchedType = q.type;
                break;
            }
            if ((q.name == fullName && (q.type == DNS_TYPE_SRV || q.type == DNS_TYPE_TXT || q.type == DNS_TYPE_ANY))) {
                shouldRespond = true;
                wantUnicast = qu;
                matchedName = q.name;
                matchedType = q.type;
                break;
            }
            if ((q.name == hostName && (q.type == DNS_TYPE_A || q.type == DNS_TYPE_AAAA || q.type == DNS_TYPE_ANY))) {
                shouldRespond = true;
                wantUnicast = qu;
                matchedName = q.name;
                matchedType = q.type;
                break;
            }
        }
        if (shouldRespond) {
            if (wantUnicast) {
                // RFC 6762 §5.4: send a unicast response to the querier.
                sendUnicastResponse(msg, matchedName, matchedType, sender);
            } else {
                const qint64 now = QDateTime::currentMSecsSinceEpoch();
                // RFC 6762 §6: multicast the same record at most once per
                // second. Announcements carry all our records, so a single
                // global timestamp is sufficient (and stricter than tracking
                // every record separately). This also bounds the work caused
                // by a query flood from a broken peer.
                if (m_responseScheduled ||
                    now - m_lastMulticastMs < MDNS_RESPONSE_MIN_INTERVAL_MS) {
                    return;
                }
                sendMulticastResponse(msg);
            }
        }
        return;
    }

    // Process answers only while browsing, and only records belonging to the
    // browsed service type (otherwise unrelated mDNS traffic pollutes the
    // service cache).
    if (!m_browsing)
        return;

    const QByteArray browseName = DnsMessage::fullName("", m_browserType.toUtf8(),
                                                       "local");
    for (const auto &rr : msg.answers) {
        if (rr.type == DNS_TYPE_PTR) {
            if (rr.name == browseName)
                processAnswer(rr);
            continue;
        }

        const QString key = QString::fromUtf8(rr.name);
        if (rr.type == DNS_TYPE_A || rr.type == DNS_TYPE_AAAA) {
            // A/AAAA records are keyed by host name, not by service instance
            // name, so accept them when a cached (or pending) service uses
            // that host. Without this they never reach handleARecord() and the
            // address stays unresolved, which also keeps re-triggering the
            // address query.
            bool knownHost = false;
            for (const auto &svc : m_services) {
                if (svc && svc->host() == key) {
                    knownHost = true;
                    break;
                }
            }
            if (!knownHost) {
                for (const auto &svc : m_pendingResolution) {
                    if (svc && svc->host() == key) {
                        knownHost = true;
                        break;
                    }
                }
            }
            if (knownHost)
                processAnswer(rr);
            continue;
        }

        if (m_pendingResolution.contains(key) || m_services.contains(key))
            processAnswer(rr);
    }
}

void MdnsService::processAnswer(const DnsResourceRecord &rr)
{
    // Goodbye (TTL=0, RFC 6762 §10.1): expire the record.
    if (rr.ttl == 0) {
        if (rr.type == DNS_TYPE_PTR) {
            removeService(QString::fromUtf8(rr.ptrName));
        } else if (rr.type == DNS_TYPE_SRV || rr.type == DNS_TYPE_TXT) {
            const QString key = QString::fromUtf8(rr.name);
            if (rr.type == DNS_TYPE_SRV)
                m_srvExpiry.insert(key, 0);
            else
                m_txtExpiry.insert(key, 0);
            // Allow an immediate refresh; pruneExpiredCache() applies backoff.
            m_lastSrvQuery.remove(key);
            m_srvQueryInterval.insert(key, MDNS_RESOLVE_RETRY_MS);
        } else if (rr.type == DNS_TYPE_A || rr.type == DNS_TYPE_AAAA) {
            const QString host = QString::fromUtf8(rr.name);
            auto &expiryMap = (rr.type == DNS_TYPE_A) ? m_addressExpiryV4 : m_addressExpiryV6;
            const auto protocol = (rr.type == DNS_TYPE_A) ? QAbstractSocket::IPv4Protocol
                                                          : QAbstractSocket::IPv6Protocol;
            // Mark the address as expired so pruneExpiredCache() clears it and
            // re-resolves it (rate-limited).
            expiryMap.insert(host, 0);
            m_lastAddressQuery.remove(host);

            for (auto it = m_services.begin(); it != m_services.end(); ++it) {
                MdnsServiceInfo info = it.value();
                if (info && info->host() == host && !info->ip().isNull() &&
                    info->ip().protocol() == protocol) {
                    info->setIp(QHostAddress());
                    Q_EMIT serviceUpdated(info);
                }
            }
            for (auto it = m_pendingResolution.begin(); it != m_pendingResolution.end(); ++it) {
                MdnsServiceInfo info = it.value();
                if (info && info->host() == host && !info->ip().isNull() &&
                    info->ip().protocol() == protocol)
                    info->setIp(QHostAddress());
            }
        }
        return;
    }

    switch (rr.type) {
    case DNS_TYPE_PTR:
        handlePtrRecord(rr);
        break;
    case DNS_TYPE_SRV:
        handleSrvRecord(rr);
        break;
    case DNS_TYPE_TXT:
        handleTxtRecord(rr);
        break;
    case DNS_TYPE_A:
        handleARecord(rr);
        break;
    case DNS_TYPE_AAAA:
        handleAAAARecord(rr);
        break;
    default:
        break;
    }
}

void MdnsService::handlePtrRecord(const DnsResourceRecord &rr)
{
    const QString key = QString::fromUtf8(rr.ptrName);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 expiry = now + rr.ttl * 1000LL;

    if (m_services.contains(key) || m_pendingResolution.contains(key)) {
        // A PTR refresh only extends the service lifetime; no data changed.
        m_serviceExpiry.insert(key, expiry);
        return;
    }

    // New service discovered via PTR — resolve SRV/TXT.
    MdnsServiceInfo info(new MdnsServiceInfoData());
    info->setName(key.section('.', 0, 0));
    info->setType(m_browserType);
    info->setDomain("local");
    m_pendingResolution.insert(key, info);
    m_serviceExpiry.insert(key, expiry);
    m_lastSrvQuery.insert(key, now);
    m_srvQueryInterval.insert(key, MDNS_RESOLVE_RETRY_MS);

    sendQuery(rr.ptrName, DNS_TYPE_SRV);
    sendQuery(rr.ptrName, DNS_TYPE_TXT);
}

void MdnsService::handleSrvRecord(const DnsResourceRecord &rr)
{
    const QString key = QString::fromUtf8(rr.name);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 expiry = now + rr.ttl * 1000LL;

    const bool pending = m_pendingResolution.contains(key);
    MdnsServiceInfo info = pending ? m_pendingResolution.value(key) : m_services.value(key);
    if (!info)
        return;

    const QString newHost = QString::fromUtf8(rr.srvTarget);
    const bool changed = (info->host() != newHost || info->port() != rr.srvPort);
    if (info->host() != newHost) {
        info->setHost(newHost);
        // The cached address belongs to the previous host.
        info->setIp(QHostAddress());
    }
    info->setPort(rr.srvPort);
    m_srvExpiry.insert(key, expiry);
    m_lastSrvQuery.remove(key);
    m_srvQueryInterval.insert(key, MDNS_RESOLVE_RETRY_MS);

    // Resolve the host address only when it is not known yet, and at most
    // once per MDNS_ADDRESS_QUERY_INTERVAL_MS. An SRV record is part of every
    // announcement, so querying unconditionally here makes the A query trigger
    // an announcement containing the same SRV record, which triggers the next
    // query, and so on — a packet storm that runs on the GUI thread.
    if (info->ip().isNull() &&
        now - m_lastAddressQuery.value(newHost, 0) >= MDNS_ADDRESS_QUERY_INTERVAL_MS) {
        m_lastAddressQuery.insert(newHost, now);
        sendQuery(rr.srvTarget, DNS_TYPE_A);
        sendQuery(rr.srvTarget, DNS_TYPE_AAAA);
    }

    if (pending) {
        m_pendingResolution.remove(key);
        m_services.insert(key, info);
        Q_EMIT serviceAdded(info);
    } else if (changed) {
        Q_EMIT serviceUpdated(info);
    }
}

void MdnsService::handleTxtRecord(const DnsResourceRecord &rr)
{
    const QString key = QString::fromUtf8(rr.name);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 expiry = now + rr.ttl * 1000LL;

    const bool pending = m_pendingResolution.contains(key);
    MdnsServiceInfo info = pending ? m_pendingResolution.value(key) : m_services.value(key);
    if (!info)
        return;

    const bool changed = (info->txt() != rr.txtEntries);
    info->setTxt(rr.txtEntries);
    m_txtExpiry.insert(key, expiry);
    m_lastSrvQuery.remove(key);
    m_srvQueryInterval.insert(key, MDNS_RESOLVE_RETRY_MS);

    if (!pending && changed)
        Q_EMIT serviceUpdated(info);
}

void MdnsService::handleARecord(const DnsResourceRecord &rr)
{
    const qint64 expiry = QDateTime::currentMSecsSinceEpoch() + rr.ttl * 1000LL;
    const QString hostKey = QString::fromUtf8(rr.name);

    // Address freshness is per host and per record type (A/AAAA).
    m_addressExpiryV4.insert(hostKey, expiry);

    // Update all services that have this host
    for (auto it = m_services.begin(); it != m_services.end(); ++it) {
        MdnsServiceInfo info = it.value();
        if (!info || info->host() != hostKey)
            continue;

        const QHostAddress current = info->ip();
        if (current == rr.aAddress)
            continue;
        // A host with several network cards advertises one A record per
        // address. Keep the one that is reachable from our own subnets instead
        // of whichever record arrived last. IPv4 always wins over a stored
        // IPv6 address (a link-local AAAA may arrive first and also match a
        // local fe80::/64 subnet).
        if (current.protocol() == QAbstractSocket::IPv4Protocol
            && (isOnLocalSubnet(current) || !isOnLocalSubnet(rr.aAddress)))
            continue;

        info->setIp(rr.aAddress);
        Q_EMIT serviceUpdated(info);
    }
    for (auto it = m_pendingResolution.begin(); it != m_pendingResolution.end(); ++it) {
        MdnsServiceInfo info = it.value();
        if (!info || info->host() != hostKey)
            continue;
        const QHostAddress current = info->ip();
        if (current.protocol() == QAbstractSocket::IPv4Protocol
            && (isOnLocalSubnet(current) || !isOnLocalSubnet(rr.aAddress)))
            continue;
        info->setIp(rr.aAddress);
    }
}

void MdnsService::handleAAAARecord(const DnsResourceRecord &rr)
{
    const qint64 expiry = QDateTime::currentMSecsSinceEpoch() + rr.ttl * 1000LL;
    const QString hostKey = QString::fromUtf8(rr.name);

    m_addressExpiryV6.insert(hostKey, expiry);

    for (auto it = m_services.begin(); it != m_services.end(); ++it) {
        MdnsServiceInfo info = it.value();
        if (info && info->host() == hostKey) {
            // Prefer IPv4 if already set; otherwise use IPv6.
            if (info->ip().isNull()) {
                info->setIp(rr.aAddress);
                Q_EMIT serviceUpdated(info);
            }
        }
    }
    for (auto it = m_pendingResolution.begin(); it != m_pendingResolution.end(); ++it) {
        MdnsServiceInfo info = it.value();
        if (info && info->host() == hostKey && info->ip().isNull())
            info->setIp(rr.aAddress);
    }
}

} // namespace cooperation_core
