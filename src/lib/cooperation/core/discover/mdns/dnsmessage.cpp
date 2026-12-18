// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "dnsmessage.h"

#include <QDataStream>
#include <QDebug>
#include <QtEndian>

namespace cooperation_core {

// ─── Name encoding / decoding ───────────────────────────────────────────

QByteArray DnsMessage::encodeName(const QByteArray &name)
{
    // Encode a domain name as DNS labels: <len><label> ... 0x00
    // No compression is applied here for simplicity; mDNS responders
    // that receive this will parse uncompressed names correctly.
    QByteArray result;
    // Split on '.'
    QList<QByteArray> labels = name.split('.');
    for (const auto &label : labels) {
        if (label.isEmpty())
            continue;
        result.append(static_cast<char>(label.size()));
        result.append(label);
    }
    result.append(static_cast<char>(0));
    return result;
}

QByteArray DnsMessage::decodeName(const QByteArray &data, int offset, int *consumed)
{
    // Decode a DNS name, following compression pointers (RFC 1035 §4.1.4)
    QByteArray result;
    int pos = offset;
    bool jumped = false;
    int jumpedFrom = -1;
    int safety = 0;

    while (pos < data.size() && safety++ < 128) {
        quint8 len = static_cast<quint8>(data[pos]);
        if (len == 0) {
            pos++;
            break;
        }
        if ((len & 0xC0) == 0xC0) {
            // Compression pointer
            if (pos + 1 >= data.size())
                break;
            quint16 ptr = ((len & 0x3F) << 8) | static_cast<quint8>(data[pos + 1]);
            if (ptr >= static_cast<quint16>(data.size()))
                break;
            if (!jumped) {
                jumpedFrom = pos + 2;
                jumped = true;
            }
            pos = ptr;
            continue;
        }
        if ((len & 0xC0) != 0 || len > 63)
            break;
        // Normal label
        pos++;
        if (pos + len > data.size())
            break;
        if (!result.isEmpty())
            result.append('.');
        result.append(data.mid(pos, len));
        pos += len;
    }

    if (consumed) {
        if (jumped)
            *consumed = jumpedFrom - offset;
        else
            *consumed = pos - offset;
    }

    return result;
}

QByteArray DnsMessage::fullName(const QByteArray &instance, const QByteArray &type,
                                const QByteArray &domain)
{
    // Build: instance.type.domain (e.g. "myhost._cooperation._udp.local")
    QByteArray name = instance;
    if (!name.isEmpty())
        name += '.';
    name += type;
    name += '.';
    name += domain;
    return name;
}

// ─── RDATA encoding / decoding ──────────────────────────────────────────

QByteArray DnsMessage::encodeRdata(const DnsResourceRecord &rr)
{
    QByteArray rdata;
    switch (rr.type) {
    case DNS_TYPE_A: {
        quint32 ipv4 = rr.aAddress.toIPv4Address();
        for (int i = 0; i < 4; i++)
            rdata.append(static_cast<char>((ipv4 >> (24 - i * 8)) & 0xFF));
        break;
    }
    case DNS_TYPE_AAAA: {
        Q_IPV6ADDR addr = rr.aAddress.toIPv6Address();
        rdata.append(reinterpret_cast<const char *>(addr.c), 16);
        break;
    }
    case DNS_TYPE_PTR: {
        rdata = encodeName(rr.ptrName);
        break;
    }
    case DNS_TYPE_SRV: {
        rdata.resize(6);
        qToBigEndian(rr.srvPriority, reinterpret_cast<uchar *>(rdata.data()));
        qToBigEndian(rr.srvWeight, reinterpret_cast<uchar *>(rdata.data()) + 2);
        qToBigEndian(rr.srvPort, reinterpret_cast<uchar *>(rdata.data()) + 4);
        rdata += encodeName(rr.srvTarget);
        break;
    }
    case DNS_TYPE_TXT: {
        if (rr.txtEntries.isEmpty()) {
            rdata.append(static_cast<char>(0));
        } else {
            for (auto it = rr.txtEntries.constBegin(); it != rr.txtEntries.constEnd(); ++it) {
                QByteArray entry = it.key();
                if (!it.value().isEmpty()) {
                    entry += '=';
                    entry += it.value();
                }
                rdata.append(static_cast<char>(entry.size()));
                rdata += entry;
            }
        }
        break;
    }
    default:
        rdata = rr.rdata;
        break;
    }
    return rdata;
}

DnsResourceRecord DnsMessage::parseRecord(const QByteArray &data, int &offset)
{
    DnsResourceRecord rr;

    if (offset < 0 || offset >= data.size()) {
        offset = data.size();
        return rr;
    }
    int consumed = 0;
    rr.name = decodeName(data, offset, &consumed);
    offset += consumed;
    if (consumed <= 0 || offset < 0 || offset + 10 > data.size()) {
        offset = data.size();
        return rr;
    }

    rr.type   = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData() + offset));
    rr.rClass = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData() + offset + 2));
    rr.ttl    = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(data.constData() + offset + 4));
    quint16 rdlength = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData() + offset + 8));
    offset += 10;

    // Strip cache-flush bit from class
    rr.rClass &= 0x7FFF;

    int rdataStart = offset;
    if (rdataStart < 0 || rdataStart > data.size()
        || rdlength > static_cast<quint16>(data.size() - rdataStart)) {
        rr.rdata.clear();
        offset = data.size();
        return rr;
    }
    const int rdataEnd = rdataStart + rdlength;
    rr.rdata = data.mid(rdataStart, rdlength);

    // Parse RDATA based on type
    switch (rr.type) {
    case DNS_TYPE_A: {
        if (rdlength == 4 && rdataEnd <= data.size())
            rr.aAddress = QHostAddress(qFromBigEndian<quint32>(
                reinterpret_cast<const uchar *>(data.constData() + rdataStart)));
        break;
    }
    case DNS_TYPE_AAAA: {
        if (rdlength == 16 && rdataEnd <= data.size()) {
            Q_IPV6ADDR addr;
            memcpy(addr.c, data.constData() + rdataStart, 16);
            rr.aAddress = QHostAddress(addr);
        }
        break;
    }
    case DNS_TYPE_PTR: {
        int ptrConsumed = 0;
        if (rdlength > 0 && rdataStart < rdataEnd)
            rr.ptrName = decodeName(data, rdataStart, &ptrConsumed);
        break;
    }
    case DNS_TYPE_SRV: {
        if (rdlength >= 6 && rdataStart + 6 <= rdataEnd && rdataEnd <= data.size()) {
            rr.srvPriority = qFromBigEndian<quint16>(
                reinterpret_cast<const uchar *>(data.constData() + rdataStart));
            rr.srvWeight = qFromBigEndian<quint16>(
                reinterpret_cast<const uchar *>(data.constData() + rdataStart + 2));
            rr.srvPort = qFromBigEndian<quint16>(
                reinterpret_cast<const uchar *>(data.constData() + rdataStart + 4));
            int srvConsumed = 0;
            rr.srvTarget = decodeName(data, rdataStart + 6, &srvConsumed);
        }
        break;
    }
    case DNS_TYPE_TXT: {
        int txtPos = rdataStart;
        int txtEnd = rdataEnd;
        while (txtPos < txtEnd) {
            quint8 txtLen = static_cast<quint8>(data[txtPos]);
            txtPos++;
            if (txtPos + txtLen > txtEnd)
                break;
            QByteArray entry = data.mid(txtPos, txtLen);
            int eq = entry.indexOf('=');
            if (eq >= 0) {
                rr.txtEntries.insert(entry.left(eq), entry.mid(eq + 1));
            } else {
                rr.txtEntries.insert(entry, QByteArray());
            }
            txtPos += txtLen;
        }
        break;
    }
    default:
        break;
    }

    offset = rdataEnd;
    return rr;
}

// ─── Full message serialization ─────────────────────────────────────────

QByteArray DnsMessage::serialize() const
{
    QByteArray result;

    // Header (12 bytes)
    result.resize(12);
    qToBigEndian(header.id,      reinterpret_cast<uchar *>(result.data()));
    qToBigEndian(header.flags,   reinterpret_cast<uchar *>(result.data()) + 2);
    qToBigEndian(header.qdCount, reinterpret_cast<uchar *>(result.data()) + 4);
    qToBigEndian(header.anCount, reinterpret_cast<uchar *>(result.data()) + 6);
    qToBigEndian(header.nsCount, reinterpret_cast<uchar *>(result.data()) + 8);
    qToBigEndian(header.arCount, reinterpret_cast<uchar *>(result.data()) + 10);

    // Questions
    for (const auto &q : questions) {
        result += encodeName(q.name);
        QByteArray qMeta(4, '\0');
        qToBigEndian(q.type,   reinterpret_cast<uchar *>(qMeta.data()));
        qToBigEndian(q.qClass, reinterpret_cast<uchar *>(qMeta.data()) + 2);
        result += qMeta;
    }

    // Answers
    for (const auto &rr : answers) {
        result += encodeName(rr.name);
        QByteArray rrMeta(10, '\0');
        quint16 netType = rr.type;
        // RFC 6762 §10.2: the cache-flush bit is only valid on unique records
        // in responses (SRV/TXT/A/AAAA). Shared records (service PTR) and
        // known-answer records in queries must not set it, so the caller
        // decides via rClass instead of forcing it here.
        quint16 netClass = rr.rClass;
        qToBigEndian(netType,  reinterpret_cast<uchar *>(rrMeta.data()));
        qToBigEndian(netClass, reinterpret_cast<uchar *>(rrMeta.data()) + 2);
        qToBigEndian(rr.ttl,   reinterpret_cast<uchar *>(rrMeta.data()) + 4);
        QByteArray rdata = encodeRdata(rr);
        qToBigEndian(static_cast<quint16>(rdata.size()),
                     reinterpret_cast<uchar *>(rrMeta.data()) + 8);
        result += rrMeta;
        result += rdata;
    }

    // Authorities
    for (const auto &rr : authorities) {
        result += encodeName(rr.name);
        QByteArray rrMeta(10, '\0');
        qToBigEndian(rr.type,   reinterpret_cast<uchar *>(rrMeta.data()));
        qToBigEndian(rr.rClass, reinterpret_cast<uchar *>(rrMeta.data()) + 2);
        qToBigEndian(rr.ttl,    reinterpret_cast<uchar *>(rrMeta.data()) + 4);
        QByteArray rdata = encodeRdata(rr);
        qToBigEndian(static_cast<quint16>(rdata.size()),
                     reinterpret_cast<uchar *>(rrMeta.data()) + 8);
        result += rrMeta;
        result += rdata;
    }

    // Additionals
    for (const auto &rr : additionals) {
        result += encodeName(rr.name);
        QByteArray rrMeta(10, '\0');
        qToBigEndian(rr.type,   reinterpret_cast<uchar *>(rrMeta.data()));
        qToBigEndian(rr.rClass, reinterpret_cast<uchar *>(rrMeta.data()) + 2);
        qToBigEndian(rr.ttl,    reinterpret_cast<uchar *>(rrMeta.data()) + 4);
        QByteArray rdata = encodeRdata(rr);
        qToBigEndian(static_cast<quint16>(rdata.size()),
                     reinterpret_cast<uchar *>(rrMeta.data()) + 8);
        result += rrMeta;
        result += rdata;
    }

    return result;
}

DnsMessage DnsMessage::parse(const QByteArray &data)
{
    DnsMessage msg;

    if (data.size() < 12)
        return msg;

    msg.header.id      = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData()));
    msg.header.flags   = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData()) + 2);
    msg.header.qdCount = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData()) + 4);
    msg.header.anCount = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData()) + 6);
    msg.header.nsCount = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData()) + 8);
    msg.header.arCount = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData()) + 10);

    int offset = 12;

    // Questions
    for (int i = 0; i < msg.header.qdCount && offset < data.size(); i++) {
        DnsQuestion q;
        int consumed = 0;
        q.name = decodeName(data, offset, &consumed);
        offset += consumed;
        if (offset + 4 > data.size())
            break;
        q.type   = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData() + offset));
        q.qClass = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(data.constData() + offset + 2));
        offset += 4;
        msg.questions.append(q);
    }

    // Answers
    for (int i = 0; i < msg.header.anCount && offset < data.size(); i++) {
        msg.answers.append(parseRecord(data, offset));
    }

    // Authorities
    for (int i = 0; i < msg.header.nsCount && offset < data.size(); i++) {
        msg.authorities.append(parseRecord(data, offset));
    }

    // Additionals
    for (int i = 0; i < msg.header.arCount && offset < data.size(); i++) {
        msg.additionals.append(parseRecord(data, offset));
    }

    return msg;
}

} // namespace cooperation_core
