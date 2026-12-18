// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

// Address selection of the mDNS resolver: a peer with several network cards
// advertises one A record per address, we must keep the one reachable from the
// local subnets.

#include <gtest/gtest.h>

#include "lib/cooperation/core/discover/mdns/mdnsservice.h"
#include "lib/cooperation/core/discover/mdns/mdnsserviceinfo.h"

#include <QHostAddress>

using cooperation_core::DnsResourceRecord;
using cooperation_core::MdnsService;
using cooperation_core::MdnsServiceInfo;
using cooperation_core::MdnsServiceInfoData;

namespace {

constexpr quint16 kTypeA = 1;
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

TEST(MdnsServiceAddressTest, IsOnLocalSubnet)
{
    MdnsService service;
    service.m_localSubnets = { { QHostAddress("10.42.0.100"), 24 } };

    EXPECT_TRUE(service.isOnLocalSubnet(QHostAddress("10.42.0.234")));
    EXPECT_FALSE(service.isOnLocalSubnet(QHostAddress("10.8.15.62")));
    EXPECT_FALSE(service.isOnLocalSubnet(QHostAddress()));
}
