// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef ZRPC_RPCCHANNEL_H
#define ZRPC_RPCCHANNEL_H

#include <memory>
#include "service_base.h"
#include "netaddress.h"
// #include "co/tcp.h"

namespace zrpc_ns {

class ZRPC_API ZRpcChannel : public pb_lite::RpcChannel {

public:
    typedef std::shared_ptr<ZRpcChannel> ptr;
    ZRpcChannel(NetAddress::ptr addr, const bool isLong);
    ~ZRpcChannel() override;

    void CallMethod(const std::string &method_full_name,
                    pb_lite::RpcController *controller,
                    const pb_lite::Message *request,
                    pb_lite::Message *response,
                    pb_lite::Closure *done) override;

private:
    NetAddress::ptr m_addr;
    bool isLongConnect { false };
};

} // namespace zrpc

#endif
