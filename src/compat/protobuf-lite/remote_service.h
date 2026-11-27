// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PB_LITE_REMOTE_SERVICE_H
#define PB_LITE_REMOTE_SERVICE_H

#include <string>

#include "protodata.h"
#include "service_base.h"

namespace pb_lite {

// RemoteService — abstract service base for the "proto_msg" RPC method.
// Replaces the protobuf-generated RemoteService.
class RemoteService : public Service {
public:
    static constexpr const char *kServiceName = "RemoteService";
    static constexpr const char *kProtoMsgMethod = "proto_msg";

    std::string ServiceName() const override { return kServiceName; }

    // Subclasses implement this; default is a no-op.
    virtual void proto_msg(RpcController *controller,
                           const ProtoData *request,
                           ProtoData *response,
                           Closure *done) = 0;

    void CallMethod(const std::string &method_name,
                    RpcController *controller,
                    const Message *request,
                    Message *response,
                    Closure *done) override {
        if (method_name == kProtoMsgMethod) {
            proto_msg(controller,
                      static_cast<const ProtoData *>(request),
                      static_cast<ProtoData *>(response),
                      done);
        }
    }

    Message *NewRequest(const std::string &method_name) override {
        if (method_name == kProtoMsgMethod)
            return new ProtoData();
        return nullptr;
    }

    Message *NewResponse(const std::string &method_name) override {
        if (method_name == kProtoMsgMethod)
            return new ProtoData();
        return nullptr;
    }
};

// RemoteService_Stub — client-side stub that forwards to an RpcChannel.
// Replaces the protobuf-generated RemoteService_Stub.
class RemoteService_Stub : public RemoteService {
public:
    explicit RemoteService_Stub(RpcChannel *channel)
        : m_channel(channel) {}

    void proto_msg(RpcController *controller,
                   const ProtoData *request,
                   ProtoData *response,
                   Closure *done) override {
        m_channel->CallMethod(
            std::string(kServiceName) + "." + kProtoMsgMethod,
            controller, request, response, done);
    }

private:
    RpcChannel *m_channel;
};

} // namespace pb_lite

#endif // PB_LITE_REMOTE_SERVICE_H
