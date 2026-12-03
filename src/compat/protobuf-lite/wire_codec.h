// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PB_LITE_WIRE_CODEC_H
#define PB_LITE_WIRE_CODEC_H

#include <cstdint>
#include <cstring>
#include <string>
#include <stdexcept>

namespace pb_lite {

// Wire types (subset of protobuf wire format)
enum WireType {
    WIRETYPE_VARINT = 0,
    WIRETYPE_LENGTH_DELIMITED = 2,
};

// Encode an unsigned 64-bit value as a varint into the output string.
inline void writeVarint(std::string &out, uint64_t value) {
    while (value >= 0x80) {
        out.push_back(static_cast<char>((value & 0x7F) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}

// Decode a varint from the data pointer; advances the pointer and decrements
// remaining bytes.  Returns false on truncation.
inline bool readVarint(const char *&ptr, int &remaining, uint64_t &value) {
    value = 0;
    int shift = 0;
    while (remaining > 0) {
        uint8_t byte = static_cast<uint8_t>(*ptr);
        --remaining;
        ++ptr;
        value |= static_cast<uint64_t>(byte & 0x7F) << shift;
        if ((byte & 0x80) == 0)
            return true;
        shift += 7;
        if (shift >= 64)
            return false;
    }
    return false;
}

// Build a tag from field number and wire type.
inline uint32_t makeTag(uint32_t field_number, WireType wire_type) {
    return (field_number << 3) | static_cast<uint32_t>(wire_type);
}

// Parse a tag, returning false at end-of-buffer (which is normal).
// Sets field_number and wire_type on success.
inline bool parseTag(const char *&ptr, int &remaining, uint32_t &field_number, WireType &wire_type) {
    if (remaining <= 0)
        return false;
    uint64_t tag;
    if (!readVarint(ptr, remaining, tag))
        return false;
    field_number = static_cast<uint32_t>(tag >> 3);
    wire_type = static_cast<WireType>(tag & 0x07);
    return true;
}

// Write a length-delimited field (tag + length + data).
inline void writeLengthDelimited(std::string &out, uint32_t field_number,
                                 const void *data, size_t size) {
    writeVarint(out, makeTag(field_number, WIRETYPE_LENGTH_DELIMITED));
    writeVarint(out, static_cast<uint64_t>(size));
    out.append(static_cast<const char *>(data), size);
}

// Write a varint field (tag + value).
inline void writeVarintField(std::string &out, uint32_t field_number, uint64_t value) {
    writeVarint(out, makeTag(field_number, WIRETYPE_VARINT));
    writeVarint(out, value);
}

// Read a length-delimited field's data from the buffer.
// Returns false on truncation.
inline bool readLengthDelimited(const char *&ptr, int &remaining, std::string &value) {
    uint64_t len;
    if (!readVarint(ptr, remaining, len))
        return false;
    if (len > static_cast<uint64_t>(remaining))
        return false;
    value.assign(ptr, static_cast<size_t>(len));
    ptr += static_cast<size_t>(len);
    remaining -= static_cast<int>(len);
    return true;
}

// Skip a field of the given wire type starting at ptr.
// Returns false on truncation.
inline bool skipField(const char *&ptr, int &remaining, WireType wire_type) {
    switch (wire_type) {
    case WIRETYPE_VARINT: {
        uint64_t dummy;
        return readVarint(ptr, remaining, dummy);
    }
    case WIRETYPE_LENGTH_DELIMITED: {
        uint64_t len;
        if (!readVarint(ptr, remaining, len))
            return false;
        if (len > static_cast<uint64_t>(remaining))
            return false;
        ptr += static_cast<size_t>(len);
        remaining -= static_cast<int>(len);
        return true;
    }
    default:
        // Unsupported wire type in this lite implementation.
        return false;
    }
}

} // namespace pb_lite

#endif // PB_LITE_WIRE_CODEC_H
