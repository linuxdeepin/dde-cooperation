// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef IPDIRECT_PROTOCOL_H
#define IPDIRECT_PROTOCOL_H

#include <QByteArray>
#include <QString>

#include <cstdint>
#include <memory>

namespace NetUtil {
namespace Asio {
class SSLContext;
class Service;
}
}

struct ssl_st;
typedef struct ssl_st SSL;

namespace IpDirect {

// Independent, restricted request channel used for PC-to-PC IP direct connect.
// It must stay separate from the normal cooperation session (RPC/tunnel).
// v2 carries RequestIntent in the decision byte for Request frames.
inline constexpr quint8 kProtocolVersion = 2;
// Keep the IP direct listener separate from the data-transfer session port
// (DATA_SESSION_PORT = 51596); otherwise both listeners can bind the same
// TCP port with SO_REUSEPORT and incoming connections are delivered randomly.
inline constexpr quint16 kDefaultPort = 51597;
inline constexpr int kHeaderSize = 6;
inline constexpr int kMaxFrameSize = 512;
inline constexpr int kMaxPayloadSize = kMaxFrameSize - kHeaderSize;
inline constexpr int kRequestIdSize = 16;
inline constexpr int kNonceSize = 16;
inline constexpr int kMaxFingerprintBytes = 128;
inline constexpr int kMaxDeviceNameBytes = 64;
inline constexpr int kSasLength = 6;

enum class MessageType : quint8 {
    Request = 1,     // requester -> target: identity/cert fingerprint + client nonce
    Challenge = 2,   // target -> requester: server nonce/fingerprint/device + SAS
    Accept = 3,      // target -> requester: user accepted the request
    Reject = 4,      // target -> requester: rejected with an explicit reason
    Cancel = 5,      // requester -> target: requester canceled the prompt
};

// What the requester intends to do once the handshake is accepted. The target
// uses it to decide whether the request needs a visible SAS and whether the
// acceptance also authorizes the first cooperation/transfer RPC.
enum class RequestIntent : quint8 {
    Unknown = 0,
    Search = 1,
    Cooperation = 2,
    FileTransfer = 3,
};

enum class RejectReason : quint8 {
    None = 0,
    PolicyDisabled = 1,     // target's IP direct policy is disabled
    UserRejected = 2,       // target user clicked Reject
    Timeout = 3,            // no user decision / response in time
    Busy = 4,               // target has too many pending requests
    RateLimited = 5,        // source IP exceeded the request rate limit
    UnsupportedVersion = 6,
    Malformed = 7,          // invalid/out-of-bounds/malformed frame
    Replay = 8,             // duplicate requestId
    InvalidState = 9,       // wrong message for the protocol phase
    SasMismatch = 10,       // displayed SAS does not match local computation
    Canceled = 11,          // requester canceled / disconnected
    InternalError = 12,
    ConnectionFailed = 13,
};

struct Message {
    MessageType type { static_cast<MessageType>(0) };
    QByteArray requestId;
    QByteArray clientNonce;
    QByteArray serverNonce;
    QByteArray clientFingerprint;
    QByteArray serverFingerprint;
    QByteArray clientDeviceName;
    QByteArray serverDeviceName;
    QByteArray sas;
    RejectReason reason { RejectReason::None };
    RequestIntent intent { RequestIntent::Unknown };
};

// Small fixed-layout binary codec with strict bounds checking. Every frame is
// at most kMaxFrameSize bytes; there is no generic RPC/business payload field.
class RequestCodec {
public:
    struct Header {
        quint8 version { 0 };
        MessageType type { static_cast<MessageType>(0) };
        quint16 payloadLength { 0 };
    };

    static bool encode(const Message &message, QByteArray *frame,
                       QString *error = nullptr);
    static bool decode(const QByteArray &frame, Message *message,
                       QString *error = nullptr);
    // Validate the fixed 6-byte header. Returns false for incomplete data or
    // invalid magic/version/type/length.
    static bool decodeHeader(const QByteArray &data, Header *header,
                             QString *error = nullptr);

    static bool isValidMessageType(MessageType type);
    static bool isValidRejectReason(RejectReason reason);
    static bool isValidRequestIntent(RequestIntent intent);
};

QByteArray randomRequestId();
QByteArray randomNonce();

// 6-digit SAS binding both peer certificate fingerprints, both nonces and the
// request id. Both ends compute the same value from their own view; an active
// MITM terminating both sides sees different certificate pairs and SASes.
QString computeSas(const QByteArray &clientFingerprint,
                   const QByteArray &serverFingerprint,
                   const QByteArray &clientNonce,
                   const QByteArray &serverNonce,
                   const QByteArray &requestId);

// Peer certificate SHA-256 fingerprint (v2:sha256:...) from a TLS stream.
QByteArray peerCertificateFingerprint(SSL *ssl);

// Create a self-signed TLS context for the direct request channel: certificate
// chain verification is replaced by validity/key-usage validation and the
// peer certificate fingerprint is bound into the SAS. Normal session listeners
// must keep using SecureConfig's strict trust-store verification instead.
std::shared_ptr<NetUtil::Asio::SSLContext> createTlsContext(bool server);

// Truncate a device name to the maximum UTF-8 byte length of a protocol frame.
QByteArray limitedDeviceName(const QString &name);

}   // namespace IpDirect

#endif   // IPDIRECT_PROTOCOL_H
