// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PB_LITE_SERVICE_BASE_H
#define PB_LITE_SERVICE_BASE_H

#include <cstddef>
#include <string>

namespace pb_lite {

// Abstract callback closure — replaces google::protobuf::Closure.
class Closure {
public:
    virtual ~Closure() = default;
    virtual void Run() = 0;
};

// Abstract RPC controller — replaces google::protobuf::RpcController.
class RpcController {
public:
    virtual ~RpcController() = default;
    virtual void Reset() {}
    virtual bool Failed() const { return false; }
    virtual std::string ErrorText() const { return {}; }
    virtual void StartCancel() {}
    virtual void SetFailed(const std::string & /*reason*/) {}
    virtual bool IsCanceled() const { return false; }
    virtual void NotifyOnCancel(Closure * /*callback*/) {}
};

// Abstract message — replaces google::protobuf::Message.
class Message {
public:
    virtual ~Message() = default;
    virtual Message *New() const = 0;
    virtual bool SerializeToString(std::string *output) const = 0;
    virtual bool ParseFromString(const std::string &data) = 0;
    virtual bool ParseFromArray(const void *data, int size) = 0;
    virtual size_t ByteSizeLong() const = 0;
    virtual std::string ShortDebugString() const = 0;
};

// Abstract service — replaces google::protobuf::Service.
// Method dispatch uses string names instead of MethodDescriptor.
class Service {
public:
    virtual ~Service() = default;
    virtual std::string ServiceName() const = 0;
    virtual void CallMethod(const std::string &method_name,
                            RpcController *controller,
                            const Message *request,
                            Message *response,
                            Closure *done) = 0;
    virtual Message *NewRequest(const std::string &method_name) = 0;
    virtual Message *NewResponse(const std::string &method_name) = 0;
};

// Abstract RPC channel — replaces google::protobuf::RpcChannel.
class RpcChannel {
public:
    virtual ~RpcChannel() = default;
    virtual void CallMethod(const std::string &method_full_name,
                            RpcController *controller,
                            const Message *request,
                            Message *response,
                            Closure *done) = 0;
};

} // namespace pb_lite

#endif // PB_LITE_SERVICE_BASE_H
