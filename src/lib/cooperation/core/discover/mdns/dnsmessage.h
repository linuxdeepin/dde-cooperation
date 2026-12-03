// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef DNSMESSAGE_H
#define DNSMESSAGE_H

#include <QByteArray>
#include <QHostAddress>
#include <QMap>
#include <QString>
#include <QList>

namespace cooperation_core {

// DNS record types (RFC 1035 + RFC 2782)
enum DnsRecordType : quint16 {
    DNS_TYPE_A     = 1,
    DNS_TYPE_PTR   = 12,
    DNS_TYPE_TXT   = 16,
    DNS_TYPE_AAAA  = 28,
    DNS_TYPE_SRV   = 33,
    DNS_TYPE_NSEC  = 47,
    DNS_TYPE_ANY   = 255,
};

// DNS classes
enum DnsRecordClass : quint16 {
    DNS_CLASS_IN   = 1,
    DNS_CLASS_CACHE_FLUSH = 0x8001, // mDNS cache-flush bit
};

// DNS message flags
namespace DnsFlags {
    constexpr quint16 QR_RESPONSE   = 0x8000;
    constexpr quint16 AA            = 0x0400;
    constexpr quint16 QU            = 0x4000; // unicast response
}

// DNS header (12 bytes)
struct DnsHeader {
    quint16 id       = 0;
    quint16 flags    = 0;
    quint16 qdCount  = 0;
    quint16 anCount  = 0;
    quint16 nsCount  = 0;
    quint16 arCount  = 0;
};

// DNS question
struct DnsQuestion {
    QByteArray name;    // e.g. "_cooperation._udp.local"
    quint16 type   = 0;
    quint16 qClass = DNS_CLASS_IN;
};

// DNS resource record
struct DnsResourceRecord {
    QByteArray name;
    quint16 type     = 0;
    quint16 rClass   = DNS_CLASS_IN;
    quint32 ttl      = 0;
    QByteArray rdata;

    // Parsed convenience fields
    QHostAddress aAddress;           // A / AAAA
    QByteArray ptrName;              // PTR target
    QByteArray srvTarget;            // SRV target host
    quint16 srvPort    = 0;          // SRV port
    quint16 srvPriority = 0;
    quint16 srvWeight  = 0;
    QMap<QByteArray, QByteArray> txtEntries; // TXT
};

// Full DNS message
struct DnsMessage {
    DnsHeader header;
    QList<DnsQuestion> questions;
    QList<DnsResourceRecord> answers;
    QList<DnsResourceRecord> authorities;
    QList<DnsResourceRecord> additionals;

    QByteArray serialize() const;
    static DnsMessage parse(const QByteArray &data);

    // Name encoding helpers (with compression support)
    static QByteArray encodeName(const QByteArray &name);
    static QByteArray decodeName(const QByteArray &data, int offset, int *consumed = nullptr);

    // Record encoding/decoding helpers
    static QByteArray encodeRdata(const DnsResourceRecord &rr);
    static DnsResourceRecord parseRecord(const QByteArray &data, int &offset);

    // Utility: build a fully qualified domain name
    static QByteArray fullName(const QByteArray &instance, const QByteArray &type,
                               const QByteArray &domain);
};

} // namespace cooperation_core

#endif // DNSMESSAGE_H
