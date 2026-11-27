// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef MDNSSERVICEINFO_H
#define MDNSSERVICEINFO_H

#include <QHostAddress>
#include <QMutex>
#include <QMutexLocker>
#include <QSharedPointer>
#include <QMap>
#include <QString>
#include <QMetaType>

namespace cooperation_core {

class MdnsServiceInfoData
{
    Q_GADGET
    Q_PROPERTY(QString name READ name)
    Q_PROPERTY(QString type READ type)
    Q_PROPERTY(QString domain READ domain)
    Q_PROPERTY(QString host READ host)

public:
    inline QString name() const { return m_name; }
    inline QString type() const { return m_type; }
    inline QString domain() const { return m_domain; }
    inline QString host() const { return m_host; }

    QHostAddress ip()
    {
        QMutexLocker locker(&m_lock);
        return m_ip;
    }
    inline quint32 interfaceIndex() const { return m_interfaceIndex; }
    quint16 port() const { return m_port; }
    QMap<QByteArray, QByteArray> txt() const { return m_txt; }

    void setIp(const QHostAddress &ip)
    {
        QMutexLocker locker(&m_lock);
        m_ip = ip;
    }
    void setName(const QString &name) { m_name = name; }
    void setType(const QString &type) { m_type = type; }
    void setDomain(const QString &domain) { m_domain = domain; }
    void setHost(const QString &host) { m_host = host; }
    void setInterfaceIndex(quint32 idx) { m_interfaceIndex = idx; }
    void setPort(quint16 port) { m_port = port; }
    void setTxt(const QMap<QByteArray, QByteArray> &txt) { m_txt = txt; }

private:
    QString m_name;
    QString m_type;
    QString m_domain;
    QString m_host;
    QHostAddress m_ip;
    quint32 m_interfaceIndex = 0;
    quint16 m_port = 0;
    QMap<QByteArray, QByteArray> m_txt;
    QMutex m_lock;
};

typedef QSharedPointer<MdnsServiceInfoData> MdnsServiceInfo;

} // namespace cooperation_core

Q_DECLARE_METATYPE(cooperation_core::MdnsServiceInfo)

#endif // MDNSSERVICEINFO_H
