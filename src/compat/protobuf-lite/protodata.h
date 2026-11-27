// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PB_LITE_PROTODATA_H
#define PB_LITE_PROTODATA_H

#include <cstdint>
#include <cstring>
#include <string>

#include "service_base.h"
#include "wire_codec.h"

namespace pb_lite {

// ProtoData — clean-room replacement for the generated protobuf ProtoData.
// Wire format (proto3 semantics, default values not serialized):
//   field 1 (uint32, varint)      — type
//   field 2 (string, length-delim) — msg
//   field 3 (bytes, length-delim)  — data
class ProtoData : public Message {
public:
    ProtoData() = default;
    ~ProtoData() override = default;

    Message *New() const override { return new ProtoData(); }

    // ---- field accessors ----

    uint32_t type() const { return type_; }
    void set_type(uint32_t value) { type_ = value; }
    void clear_type() { type_ = 0; }

    const std::string &msg() const { return msg_; }
    void set_msg(const std::string &value) { msg_ = value; }
    void set_msg(std::string &&value) { msg_ = std::move(value); }
    void set_msg(const char *value) { msg_ = (value ? value : ""); }
    void clear_msg() { msg_.clear(); }
    std::string *mutable_msg() { return &msg_; }

    const std::string &data() const { return data_; }
    void set_data(const std::string &value) { data_ = value; }
    void set_data(std::string &&value) { data_ = std::move(value); }
    void set_data(const char *value, size_t size) {
        data_.assign(value, size);
    }
    void set_data(const void *value, size_t size) {
        data_.assign(static_cast<const char *>(value), size);
    }
    void clear_data() { data_.clear(); }
    std::string *mutable_data() { return &data_; }

    // ---- serialization ----

    bool SerializeToString(std::string *output) const override;
    bool ParseFromString(const std::string &data_str) override;
    bool ParseFromArray(const void *data_ptr, int size) override;
    size_t ByteSizeLong() const override;
    std::string ShortDebugString() const override;

private:
    uint32_t type_{0};
    std::string msg_;
    std::string data_;
};

} // namespace pb_lite

#endif // PB_LITE_PROTODATA_H
