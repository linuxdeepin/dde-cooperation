// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

// Address selection of the mDNS resolver: a peer with several network cards
// advertises one A record per address, we must keep the one reachable from the
// local subnets.

#include <gtest/gtest.h>

#include "lib/cooperation/core/discover/mdns/mdnsservice.h"
#include "lib/cooperation/core/discover/mdns/mdnsserviceinfo.h"
#include "lib/cooperation/core/discover/mdns/dnsmessage.h"

#include <QHostAddress>

using cooperation_core::DnsResourceRecord;
using cooperation_core::MdnsService;
using cooperation_core::MdnsServiceInfo;
using cooperation_core::MdnsServiceInfoData;

namespace {

constexpr quint16 kTypeA = 1;
constexpr quint16 kTypeAAAA = 28;
const QByteArray kHost = "uzero-PC.local.";

DnsResourceRecord makeARecord(const QHostAddress &address)
{
    DnsResourceRecord rr;
    rr.name = kHost;
    rr.type = kTypeA;
    rr.rClass = 0x8001;   // cache flush + IN
    rr.ttl = 120;
    rr.aAddress = address;
    return rr;
}

DnsResourceRecord makeAAAARecord(const QHostAddress &address)
{
    DnsResourceRecord rr;
    rr.name = kHost;
    rr.type = kTypeAAAA;
    rr.rClass = 0x8001;
    rr.ttl = 120;
    rr.aAddress = address;
    return rr;
}

}   // namespace

TEST(MdnsServiceAddressTest, PrefersAddressOnLocalSubnet)
{
    MdnsService service;
    service.m_localSubnets = { { QHostAddress("10.42.0.100"), 24 } };

    MdnsServiceInfo info(new MdnsServiceInfoData);
    info->setHost(QString::fromUtf8(kHost));
    service.m_services.insert(QStringLiteral("instance"), info);

    // First record from the unreachable wired network.
    service.handleARecord(makeARecord(QHostAddress("10.8.15.62")));
    EXPECT_EQ(QHostAddress("10.8.15.62"), info->ip());

    // The wireless address shares our subnet and must win.
    service.handleARecord(makeARecord(QHostAddress("10.42.0.234")));
    EXPECT_EQ(QHostAddress("10.42.0.234"), info->ip());

    // A repeated announcement of the unreachable address must not undo it.
    service.handleARecord(makeARecord(QHostAddress("10.8.15.62")));
    EXPECT_EQ(QHostAddress("10.42.0.234"), info->ip());
}

TEST(MdnsServiceAddressTest, PrefersIPv4OverIPv6LinkLocal)
{
    MdnsService service;
    service.m_localSubnets = { { QHostAddress("10.8.12.63"), 24 },
                               { QHostAddress("fe80::1"), 64 } };

    MdnsServiceInfo info(new MdnsServiceInfoData);
    info->setHost(QString::fromUtf8(kHost));
    service.m_services.insert(QStringLiteral("instance"), info);

    service.handleAAAARecord(makeAAAARecord(QHostAddress("fe80::e797:4996:d2a8:a864")));
    EXPECT_EQ(QHostAddress("fe80::e797:4996:d2a8:a864"), info->ip());

    // The IPv4 A record must replace the link-local IPv6 address even though
    // the link-local address also matches a local fe80::/64 subnet.
    service.handleARecord(makeARecord(QHostAddress("10.8.12.104")));
    EXPECT_EQ(QHostAddress("10.8.12.104"), info->ip());

    // A repeated AAAA must not undo the IPv4 address.
    service.handleAAAARecord(makeAAAARecord(QHostAddress("fe80::e797:4996:d2a8:a864")));
    EXPECT_EQ(QHostAddress("10.8.12.104"), info->ip());
}

TEST(MdnsServiceAddressTest, IsOnLocalSubnet)
{
    MdnsService service;
    service.m_localSubnets = { { QHostAddress("10.42.0.100"), 24 } };

    EXPECT_TRUE(service.isOnLocalSubnet(QHostAddress("10.42.0.234")));
    EXPECT_FALSE(service.isOnLocalSubnet(QHostAddress("10.8.15.62")));
    EXPECT_FALSE(service.isOnLocalSubnet(QHostAddress()));
}

namespace {
void append16(QByteArray &out, quint16 v)
{
    out.append(static_cast<char>((v >> 8) & 0xff));
    out.append(static_cast<char>(v & 0xff));
}
void append32(QByteArray &out, quint32 v)
{
    append16(out, static_cast<quint16>(v >> 16));
    append16(out, static_cast<quint16>(v & 0xffff));
}
}

TEST(MdnsParserSecurityTest, DnsBoundsRdLengthBeyondPacketRejected)
{
    using namespace cooperation_core;
    QByteArray pkt;
    pkt.append(QByteArray(12, '\0')); // header, anCount set below
    pkt[7] = 1; // anCount=1
    // owner name: single label "a" + terminating zero
    pkt.append('\1'); pkt.append('a'); pkt.append('\0');
    append16(pkt, DNS_TYPE_A);
    append16(pkt, 1);
    append32(pkt, 60);
    append16(pkt, 100); // rdlength far beyond remaining bytes
    int offset = 12;
    DnsResourceRecord rr = DnsMessage::parseRecord(pkt, offset);
    EXPECT_TRUE(rr.rdata.isEmpty());
    EXPECT_TRUE(rr.aAddress.isNull());
    EXPECT_EQ(offset, pkt.size());
    EXPECT_NO_FATAL_FAILURE((void)DnsMessage::parse(pkt));
}

TEST(MdnsParserSecurityTest, MalformedPacketTruncatedSectionsSafe)
{
    using namespace cooperation_core;
    QByteArray pkt;
    pkt.append(QByteArray(12, '\0'));
    pkt[5] = 1; // qdCount=1
    pkt[7] = 1; // anCount=1
    pkt.append('\3'); pkt.append("abc"); // missing terminator/bounds
    EXPECT_NO_FATAL_FAILURE((void)DnsMessage::parse(pkt));
    QByteArray shortPkt(5, '\0');
    EXPECT_NO_FATAL_FAILURE((void)DnsMessage::parse(shortPkt));
}

TEST(MdnsParserSecurityTest, MalformedPacketCompressionPointerBounds)
{
    using namespace cooperation_core;
    QByteArray pkt;
    pkt.append(QByteArray(12, '\0'));
    pkt.append(static_cast<char>(0xC0)); // pointer to...
    pkt.append(static_cast<char>(0xFF)); // ...out of range
    int consumed = 0;
    const QByteArray name = DnsMessage::decodeName(pkt, 12, &consumed);
    EXPECT_TRUE(name.isEmpty());
    EXPECT_LE(consumed, pkt.size());
    // Self-referential compression pointer must terminate safely.
    QByteArray loop;
    loop.append(QByteArray(12, '\0'));
    loop.append(static_cast<char>(0xC0));
    loop.append(static_cast<char>(12));
    consumed = 0;
    EXPECT_NO_FATAL_FAILURE((void)DnsMessage::decodeName(loop, 12, &consumed));
}
