// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipdirect_protocol.h"
#include "sslcertconf.h"

#include "asio/ssl_context.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QUuid>

#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <algorithm>
#include <cstring>
#include <string>

namespace IpDirect {

namespace {

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool isSasFormatValid(const QByteArray &sas)
{
    if (sas.size() != kSasLength)
        return false;
    for (char ch : sas) {
        if (ch < '0' || ch > '9')
            return false;
    }
    return true;
}

bool isShortFieldValid(const QByteArray &value, int maxBytes)
{
    return value.size() <= maxBytes
            && std::find(value.cbegin(), value.cend(), '\0') == value.cend();
}

int ipDirectVerifyCallback(int preverify_ok, X509_STORE_CTX *ctx)
{
    (void)preverify_ok;
    if (!ctx)
        return 0;
    X509 *cert = X509_STORE_CTX_get_current_cert(ctx);
    if (!cert)
        return 0;

    SslCertConf::TrustRole role = SslCertConf::TrustRole::Server;
    const int exIndex = SSL_get_ex_data_X509_STORE_CTX_idx();
    if (exIndex >= 0) {
        SSL *ssl = static_cast<SSL *>(X509_STORE_CTX_get_ex_data(ctx, exIndex));
        if (ssl && SSL_is_server(ssl))
            role = SslCertConf::TrustRole::Client;
    }

    std::string reason;
    return SslCertConf::isCertificateValidForRole(cert, role, &reason) ? 1 : 0;
}

}   // namespace

bool RequestCodec::isValidMessageType(MessageType type)
{
    switch (type) {
    case MessageType::Request:
    case MessageType::Challenge:
    case MessageType::Accept:
    case MessageType::Reject:
    case MessageType::Cancel:
        return true;
    }
    return false;
}

bool RequestCodec::isValidRejectReason(RejectReason reason)
{
    switch (reason) {
    case RejectReason::None:
    case RejectReason::PolicyDisabled:
    case RejectReason::UserRejected:
    case RejectReason::Timeout:
    case RejectReason::Busy:
    case RejectReason::RateLimited:
    case RejectReason::UnsupportedVersion:
    case RejectReason::Malformed:
    case RejectReason::Replay:
    case RejectReason::InvalidState:
    case RejectReason::SasMismatch:
    case RejectReason::Canceled:
    case RejectReason::InternalError:
    case RejectReason::ConnectionFailed:
        return true;
    }
    return false;
}

bool RequestCodec::isValidRequestIntent(RequestIntent intent)
{
    switch (intent) {
    case RequestIntent::Unknown:
    case RequestIntent::Search:
    case RequestIntent::Cooperation:
    case RequestIntent::FileTransfer:
        return true;
    }
    return false;
}

bool RequestCodec::encode(const Message &message, QByteArray *frame, QString *error)
{
    if (!frame)
        return fail(error, QStringLiteral("null frame output"));
    frame->clear();

    if (!isValidMessageType(message.type))
        return fail(error, QStringLiteral("invalid message type"));
    if (!isValidRequestIntent(message.intent))
        return fail(error, QStringLiteral("invalid request intent"));
    if (!isValidRejectReason(message.reason))
        return fail(error, QStringLiteral("invalid reject reason"));
    if (message.type == MessageType::Reject && message.intent != RequestIntent::Unknown)
        return fail(error, QStringLiteral("unexpected intent on reject frame"));
    if (message.type != MessageType::Request && message.intent != RequestIntent::Unknown)
        return fail(error, QStringLiteral("unexpected intent on non-request frame"));
    if (message.type == MessageType::Reject && message.reason == RejectReason::None)
        return fail(error, QStringLiteral("reject frame requires a reason"));
    if (message.type != MessageType::Reject && message.reason != RejectReason::None)
        return fail(error, QStringLiteral("unexpected reason on non-reject frame"));

    if (message.requestId.size() > kRequestIdSize
        || (!message.requestId.isEmpty() && message.requestId.size() != kRequestIdSize))
        return fail(error, QStringLiteral("invalid request id length"));
    if (message.clientNonce.size() > kNonceSize
        || (!message.clientNonce.isEmpty() && message.clientNonce.size() != kNonceSize))
        return fail(error, QStringLiteral("invalid client nonce length"));
    if (message.serverNonce.size() > kNonceSize
        || (!message.serverNonce.isEmpty() && message.serverNonce.size() != kNonceSize))
        return fail(error, QStringLiteral("invalid server nonce length"));

    if (!isShortFieldValid(message.clientFingerprint, kMaxFingerprintBytes)
        || !isShortFieldValid(message.serverFingerprint, kMaxFingerprintBytes))
        return fail(error, QStringLiteral("invalid fingerprint length"));
    if (!isShortFieldValid(message.clientDeviceName, kMaxDeviceNameBytes)
        || !isShortFieldValid(message.serverDeviceName, kMaxDeviceNameBytes))
        return fail(error, QStringLiteral("invalid device name length"));

    if (!message.sas.isEmpty() && !isSasFormatValid(message.sas))
        return fail(error, QStringLiteral("invalid SAS format"));

    const int payloadLength = 48
            + 1 + 5 // reason + five length bytes
            + message.sas.size()
            + message.clientFingerprint.size()
            + message.serverFingerprint.size()
            + message.clientDeviceName.size()
            + message.serverDeviceName.size();
    if (payloadLength > kMaxPayloadSize)
        return fail(error, QStringLiteral("frame too large"));

    QByteArray payload;
    payload.reserve(payloadLength);
    auto appendFixed16 = [&payload](const QByteArray &value) {
        payload.append(value);
        if (value.size() < kNonceSize)
            payload.append(QByteArray(kNonceSize - value.size(), '\0'));
    };
    appendFixed16(message.requestId);
    appendFixed16(message.clientNonce);
    appendFixed16(message.serverNonce);
    const quint8 decisionOrIntent = message.type == MessageType::Request
            ? static_cast<quint8>(message.intent)
            : static_cast<quint8>(message.reason);
    payload.append(static_cast<char>(decisionOrIntent));
    payload.append(static_cast<char>(message.clientFingerprint.size()));
    payload.append(static_cast<char>(message.serverFingerprint.size()));
    payload.append(static_cast<char>(message.clientDeviceName.size()));
    payload.append(static_cast<char>(message.serverDeviceName.size()));
    payload.append(static_cast<char>(message.sas.size()));
    payload.append(message.sas);
    payload.append(message.clientFingerprint);
    payload.append(message.serverFingerprint);
    payload.append(message.clientDeviceName);
    payload.append(message.serverDeviceName);

    QByteArray out;
    out.reserve(kHeaderSize + payload.size());
    out.append('I');
    out.append('D');
    out.append(static_cast<char>(kProtocolVersion));
    out.append(static_cast<char>(message.type));
    out.append(static_cast<char>((payload.size() >> 8) & 0xff));
    out.append(static_cast<char>(payload.size() & 0xff));
    out.append(payload);
    *frame = out;
    return true;
}

bool RequestCodec::decodeHeader(const QByteArray &data, Header *header, QString *error)
{
    if (!header)
        return fail(error, QStringLiteral("null header output"));
    if (data.size() < kHeaderSize)
        return fail(error, QStringLiteral("incomplete header"));
    if (data.at(0) != 'I' || data.at(1) != 'D')
        return fail(error, QStringLiteral("invalid magic"));

    const quint8 version = static_cast<quint8>(data.at(2));
    if (version != kProtocolVersion)
        return fail(error, QStringLiteral("unsupported version"));

    const MessageType type = static_cast<MessageType>(static_cast<quint8>(data.at(3)));
    if (!isValidMessageType(type))
        return fail(error, QStringLiteral("invalid message type"));

    const quint16 payloadLength =
            (static_cast<quint16>(static_cast<quint8>(data.at(4))) << 8)
            | static_cast<quint16>(static_cast<quint8>(data.at(5)));
    if (payloadLength > kMaxPayloadSize)
        return fail(error, QStringLiteral("frame too large"));

    header->version = version;
    header->type = type;
    header->payloadLength = payloadLength;
    return true;
}

bool RequestCodec::decode(const QByteArray &frame, Message *message, QString *error)
{
    if (!message)
        return fail(error, QStringLiteral("null message output"));
    *message = Message {};
    if (frame.size() < kHeaderSize)
        return fail(error, QStringLiteral("incomplete frame"));
    if (frame.size() > kMaxFrameSize)
        return fail(error, QStringLiteral("frame too large"));

    Header header;
    if (!decodeHeader(frame, &header, error))
        return false;
    if (frame.size() != kHeaderSize + header.payloadLength)
        return fail(error, QStringLiteral("frame length mismatch"));

    const QByteArray payload = frame.mid(kHeaderSize, header.payloadLength);
    if (payload.size() < 54)
        return fail(error, QStringLiteral("payload too short"));

    Message result;
    result.type = header.type;
    auto trimAllZero = [](const QByteArray &value) {
        for (char ch : value) {
            if (ch != '\0')
                return value;
        }
        return QByteArray();
    };
    result.requestId = trimAllZero(payload.mid(0, kRequestIdSize));
    result.clientNonce = trimAllZero(payload.mid(16, kNonceSize));
    result.serverNonce = trimAllZero(payload.mid(32, kNonceSize));
    const quint8 byte48 = static_cast<quint8>(payload.at(48));
    if (result.type == MessageType::Request) {
        result.intent = static_cast<RequestIntent>(byte48);
        if (!isValidRequestIntent(result.intent))
            return fail(error, QStringLiteral("invalid request intent"));
        result.reason = RejectReason::None;
    } else {
        result.reason = static_cast<RejectReason>(byte48);
        if (!isValidRejectReason(result.reason))
            return fail(error, QStringLiteral("invalid reject reason"));
        result.intent = RequestIntent::Unknown;
    }

    auto readLength = [&payload](int offset, int maxValue, int *value) {
        const int length = static_cast<quint8>(payload.at(offset));
        if (length > maxValue)
            return false;
        *value = length;
        return true;
    };
    int clientFpLen = 0;
    int serverFpLen = 0;
    int clientNameLen = 0;
    int serverNameLen = 0;
    int sasLen = 0;
    if (!readLength(49, kMaxFingerprintBytes, &clientFpLen)
        || !readLength(50, kMaxFingerprintBytes, &serverFpLen)
        || !readLength(51, kMaxDeviceNameBytes, &clientNameLen)
        || !readLength(52, kMaxDeviceNameBytes, &serverNameLen)
        || !readLength(53, kSasLength, &sasLen)) {
        return fail(error, QStringLiteral("field length out of bounds"));
    }
    if (sasLen != 0 && sasLen != kSasLength)
        return fail(error, QStringLiteral("invalid SAS length"));

    const int totalVariable = sasLen + clientFpLen + serverFpLen + clientNameLen + serverNameLen;
    if (54 + totalVariable != payload.size())
        return fail(error, QStringLiteral("variable field bounds mismatch"));

    int offset = 54;
    auto readField = [&payload, &offset](int length) {
        const QByteArray value = payload.mid(offset, length);
        offset += length;
        return value;
    };
    result.sas = readField(sasLen);
    result.clientFingerprint = readField(clientFpLen);
    result.serverFingerprint = readField(serverFpLen);
    result.clientDeviceName = readField(clientNameLen);
    result.serverDeviceName = readField(serverNameLen);

    if (!result.sas.isEmpty() && !isSasFormatValid(result.sas))
        return fail(error, QStringLiteral("invalid SAS format"));
    if (!isShortFieldValid(result.clientFingerprint, kMaxFingerprintBytes)
        || !isShortFieldValid(result.serverFingerprint, kMaxFingerprintBytes)
        || !isShortFieldValid(result.clientDeviceName, kMaxDeviceNameBytes)
        || !isShortFieldValid(result.serverDeviceName, kMaxDeviceNameBytes))
        return fail(error, QStringLiteral("invalid field contents"));
    if (result.type == MessageType::Reject && result.reason == RejectReason::None)
        return fail(error, QStringLiteral("reject frame requires a reason"));
    if (result.type != MessageType::Reject && result.reason != RejectReason::None)
        return fail(error, QStringLiteral("unexpected reason on non-reject frame"));
    if (result.type != MessageType::Request && result.intent != RequestIntent::Unknown)
        return fail(error, QStringLiteral("unexpected intent on non-request frame"));

    *message = result;
    return true;
}

QByteArray randomRequestId()
{
    return QUuid::createUuid().toRfc4122();
}

QByteArray randomNonce()
{
    QByteArray nonce(kNonceSize, '\0');
    for (int i = 0; i < kNonceSize; i += 4) {
        const quint32 value = QRandomGenerator::system()->generate();
        nonce[i + 0] = static_cast<char>((value >> 24) & 0xff);
        nonce[i + 1] = static_cast<char>((value >> 16) & 0xff);
        nonce[i + 2] = static_cast<char>((value >> 8) & 0xff);
        nonce[i + 3] = static_cast<char>(value & 0xff);
    }
    return nonce;
}

QString computeSas(const QByteArray &clientFingerprint,
                   const QByteArray &serverFingerprint,
                   const QByteArray &clientNonce,
                   const QByteArray &serverNonce,
                   const QByteArray &requestId)
{
    if (clientFingerprint.isEmpty() || serverFingerprint.isEmpty()
        || clientNonce.size() != kNonceSize || serverNonce.size() != kNonceSize
        || requestId.size() != kRequestIdSize) {
        return QString();
    }

    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArrayLiteral("dde-cooperation-ipdirect-sas-v1"));
    auto addLengthPrefixed = [&hash](const QByteArray &value) {
        const quint32 size = static_cast<quint32>(value.size());
        char prefix[4] = {
            static_cast<char>((size >> 24) & 0xff),
            static_cast<char>((size >> 16) & 0xff),
            static_cast<char>((size >> 8) & 0xff),
            static_cast<char>(size & 0xff),
        };
        hash.addData(QByteArray(prefix, sizeof(prefix)));
        hash.addData(value);
    };
    addLengthPrefixed(clientFingerprint);
    addLengthPrefixed(serverFingerprint);
    addLengthPrefixed(clientNonce);
    addLengthPrefixed(serverNonce);
    addLengthPrefixed(requestId);

    const QByteArray digest = hash.result();
    quint32 value = 0;
    for (int i = 0; i < 4; ++i)
        value = (value << 8) | static_cast<quint8>(digest.at(i));
    value %= 1000000u;
    return QStringLiteral("%1").arg(value, kSasLength, 10, QLatin1Char('0'));
}

QByteArray peerCertificateFingerprint(SSL *ssl)
{
    if (!ssl)
        return {};
    X509 *cert = SSL_get1_peer_certificate(ssl);
    if (!cert)
        return {};
    const std::string fp = SslCertConf::fingerprintOfCertificate(cert);
    X509_free(cert);
    return QByteArray::fromStdString(fp);
}

std::shared_ptr<NetUtil::Asio::SSLContext> createTlsContext(bool server)
{
    try {
        // Keep an already configured certificate profile (for example an
        // explicit profile used by tests or isolated deployments); only
        // create the default certificate when none is available yet.
        const std::string currentCert = SslCertConf::ins()->getCertificatePath();
        if (currentCert.empty()
            || !QFileInfo::exists(QString::fromStdString(currentCert))) {
            const std::string configDir =
                    QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation).toStdString();
            if (!SslCertConf::ins()->generateCertificate(configDir))
                return nullptr;
        }
        const std::string certfile = SslCertConf::ins()->getCertificatePath();

        auto context = std::make_shared<NetUtil::Asio::SSLContext>(asio::ssl::context::tlsv13);
        context->use_certificate_file(certfile, asio::ssl::context::pem);
        context->use_rsa_private_key_file(certfile, asio::ssl::context::pem);
        context->set_verify_callback(&ipDirectVerifyCallback);
        const auto mode = static_cast<asio::ssl::verify_mode>(
                static_cast<int>(asio::ssl::verify_peer)
                | (server ? static_cast<int>(asio::ssl::verify_fail_if_no_peer_cert) : 0));
        context->set_verify_mode(mode);
        return context;
    } catch (...) {
        return nullptr;
    }
}

QByteArray limitedDeviceName(const QString &name)
{
    QByteArray bytes = name.toUtf8();
    if (bytes.size() <= kMaxDeviceNameBytes)
        return bytes;
    QString shortened = name;
    while (!shortened.isEmpty() && shortened.toUtf8().size() > kMaxDeviceNameBytes)
        shortened.chop(1);
    return shortened.toUtf8();
}

}   // namespace IpDirect
