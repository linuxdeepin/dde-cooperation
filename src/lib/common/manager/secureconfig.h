// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef SECURECONFIG_H
#define SECURECONFIG_H

#include "asio/ssl_context.h"

class SecureConfig {
public:
    static std::shared_ptr<NetUtil::Asio::SSLContext> serverContext();

    static std::shared_ptr<NetUtil::Asio::SSLContext> clientContext();

    // Explicitly relaxed contexts used ONLY by the data-transfer pairing
    // session before the peer certificate has been pinned. They still validate
    // certificate validity/key usage but not the trust database. File transfer
    // workers and cooperation always use the strict contexts above.
    static std::shared_ptr<NetUtil::Asio::SSLContext> pairingServerContext();
    static std::shared_ptr<NetUtil::Asio::SSLContext> pairingClientContext();

private:
};

#endif // SECURECONFIG_H
