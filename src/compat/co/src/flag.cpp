// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "co/flag.h"

#include <cstdlib>
#include <cstring>

namespace co_flag_detail {

struct FlagEntry {
    enum Type { STRING, INT32, INT64, BOOL } type;
    void* ptr;
};

static std::unordered_map<std::string, FlagEntry>& flag_registry() {
    static std::unordered_map<std::string, FlagEntry> registry;
    return registry;
}

static std::mutex& flag_mutex() {
    static std::mutex m;
    return m;
}

int register_string_flag(const char* name, fastring& flag_var, const char* /*help*/) {
    std::lock_guard<std::mutex> lk(flag_mutex());
    flag_registry()[name] = {FlagEntry::STRING, &flag_var};
    return 0;
}

int register_int32_flag(const char* name, int32& flag_var, const char* /*help*/) {
    std::lock_guard<std::mutex> lk(flag_mutex());
    flag_registry()[name] = {FlagEntry::INT32, &flag_var};
    return 0;
}

int register_int64_flag(const char* name, int64& flag_var, const char* /*help*/) {
    std::lock_guard<std::mutex> lk(flag_mutex());
    flag_registry()[name] = {FlagEntry::INT64, &flag_var};
    return 0;
}

int register_bool_flag(const char* name, bool& flag_var, const char* /*help*/) {
    std::lock_guard<std::mutex> lk(flag_mutex());
    flag_registry()[name] = {FlagEntry::BOOL, &flag_var};
    return 0;
}

} // namespace co_flag_detail

namespace flag {

fastring set_value(const char* name, const fastring& value) {
    std::lock_guard<std::mutex> lk(co_flag_detail::flag_mutex());
    auto& reg = co_flag_detail::flag_registry();
    auto it = reg.find(name);
    if (it == reg.end()) return fastring("flag not found: ") + name;

    auto& entry = it->second;
    switch (entry.type) {
        case co_flag_detail::FlagEntry::STRING:
            *static_cast<fastring*>(entry.ptr) = value;
            break;
        case co_flag_detail::FlagEntry::INT32:
            *static_cast<int32*>(entry.ptr) = static_cast<int32>(std::strtol(value.c_str(), nullptr, 10));
            break;
        case co_flag_detail::FlagEntry::INT64:
            *static_cast<int64*>(entry.ptr) = static_cast<int64>(std::strtoll(value.c_str(), nullptr, 10));
            break;
        case co_flag_detail::FlagEntry::BOOL:
            *static_cast<bool*>(entry.ptr) =
                (value == "true" || value == "1" || value == "yes" || value == "on");
            break;
    }
    return value;
}

fastring set_value(const char* name, const char* value) {
    return set_value(name, fastring(value ? value : ""));
}

void parse(int /*argc*/, char** /*argv*/) {
    // no-op: flags use defaults set by DEF_* macros
}

} // namespace flag

// Define FLG_log_detail here (default true per user confirmation)
DEF_bool(log_detail, true, "enable detail logs")
