// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "protodata.h"

namespace pb_lite {

bool ProtoData::SerializeToString(std::string *output) const {
    output->clear();
    // Proto3 semantics: only non-default values are serialized.
    if (type_ != 0)
        writeVarintField(*output, 1, static_cast<uint64_t>(type_));
    if (!msg_.empty())
        writeLengthDelimited(*output, 2, msg_.data(), msg_.size());
    if (!data_.empty())
        writeLengthDelimited(*output, 3, data_.data(), data_.size());
    return true;
}

bool ProtoData::ParseFromArray(const void *data_ptr, int size) {
    type_ = 0;
    msg_.clear();
    data_.clear();

    const char *ptr = static_cast<const char *>(data_ptr);
    int remaining = size;

    while (remaining > 0) {
        uint32_t field_number;
        WireType wire_type;
        if (!parseTag(ptr, remaining, field_number, wire_type))
            return false;

        switch (field_number) {
        case 1:
            if (wire_type != WIRETYPE_VARINT)
                return skipField(ptr, remaining, wire_type);
            {
                uint64_t val;
                if (!readVarint(ptr, remaining, val))
                    return false;
                type_ = static_cast<uint32_t>(val);
            }
            break;
        case 2:
            if (wire_type != WIRETYPE_LENGTH_DELIMITED)
                return skipField(ptr, remaining, wire_type);
            if (!readLengthDelimited(ptr, remaining, msg_))
                return false;
            break;
        case 3:
            if (wire_type != WIRETYPE_LENGTH_DELIMITED)
                return skipField(ptr, remaining, wire_type);
            if (!readLengthDelimited(ptr, remaining, data_))
                return false;
            break;
        default:
            if (!skipField(ptr, remaining, wire_type))
                return false;
            break;
        }
    }
    return true;
}

bool ProtoData::ParseFromString(const std::string &data_str) {
    return ParseFromArray(data_str.data(), static_cast<int>(data_str.size()));
}

size_t ProtoData::ByteSizeLong() const {
    size_t total = 0;
    if (type_ != 0) {
        total += 1; // tag
        uint64_t val = type_;
        do { ++total; val >>= 7; } while (val);
    }
    if (!msg_.empty()) {
        total += 1; // tag
        size_t len = msg_.size();
        do { ++total; len >>= 7; } while (len);
        total += msg_.size();
    }
    if (!data_.empty()) {
        total += 1; // tag
        size_t len = data_.size();
        do { ++total; len >>= 7; } while (len);
        total += data_.size();
    }
    return total;
}

std::string ProtoData::ShortDebugString() const {
    std::string result;
    result += "type: ";
    result += std::to_string(type_);
    result += " msg: \"";
    result += msg_;
    result += "\" data: ";
    result += std::to_string(data_.size());
    result += "bytes";
    return result;
}

} // namespace pb_lite
