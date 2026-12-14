// SPDX-FileCopyrightText: 2025-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "asio/ssl_context.h"
// asio::ssl::context::native_handle() 返回的是 uasio::ssl::context_impl*，
// 要取真正的 SSL_CTX* 还得再走一层。
#include "ssl/context_impl.h"

#if defined(_WIN32) || defined(_WIN64)
#include <wincrypt.h>
#endif

namespace NetUtil {
namespace Asio {

void SSLContext::set_root_certs()
{
#if defined(_WIN32) || defined(_WIN64)
    HCERTSTORE hStore = CertOpenSystemStore(0, "ROOT");
    if (hStore == nullptr)
        return;

    X509_STORE* store = X509_STORE_new();
    PCCERT_CONTEXT pContext = nullptr;
    while ((pContext = CertEnumCertificatesInStore(hStore, pContext)) != nullptr)
    {
        // Convert from DER to internal format
        X509* x509 = d2i_X509(nullptr, (const unsigned char**)&pContext->pbCertEncoded, pContext->cbCertEncoded);
        if (x509 != nullptr)
        {
            X509_STORE_add_cert(store, x509);
            X509_free(x509);
        }
    }

    CertFreeCertificateContext(pContext);
    CertCloseStore(hStore, 0);

    // Attach X509_STORE to the current SSL context
    if (auto *impl = native_handle())
        SSL_CTX_set_cert_store(impl->native_handle(), store);
#endif
}

} // namespace Asio
} // namespace NetUtil
