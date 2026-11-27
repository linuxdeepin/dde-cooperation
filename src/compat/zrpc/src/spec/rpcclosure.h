// SPDX-FileCopyrightText: 2023 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef ZRPC_RPCCLOSURE_H
#define ZRPC_RPCCLOSURE_H

#include "service_base.h"
#include <functional>
#include <memory>
#include "zrpc_defines.h"

namespace zrpc_ns {

class ZRpcClosure : public pb_lite::Closure {
public:
    typedef std::shared_ptr<ZRpcClosure> ptr;
    explicit ZRpcClosure(std::function<void()> cb)
        : m_cb(cb) {}

    ~ZRpcClosure() = default;

    void Run() {
        if (m_cb) {
            m_cb();
        }
    }

private:
    std::function<void()> m_cb{nullptr};
};

} // namespace zrpc_ns

#endif
