// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_FLAG_H
#define CO_FLAG_H

#include "def.h"
#include "fastring.h"
#include "mem.h"

#include <string>
#include <unordered_map>
#include <mutex>
#include <cstdlib>

namespace flag {

fastring set_value(const char* name, const fastring& value);
fastring set_value(const char* name, const char* value);
void parse(int argc, char** argv);

} // namespace flag

namespace co_flag_detail {

int register_string_flag(const char* name, fastring& flag_var, const char* help);
int register_int32_flag(const char* name, int32& flag_var, const char* help);
int register_int64_flag(const char* name, int64& flag_var, const char* help);
int register_bool_flag(const char* name, bool& flag_var, const char* help);

} // namespace co_flag_detail

#define DEF_string(name, default_val, help)                                   \
    fastring FLG_##name(default_val);                                         \
    static int _flag_reg_##name =                                            \
        ::co_flag_detail::register_string_flag(#name, FLG_##name, help);     \
    static void _flag_unused_##name() { (void) FLG_##name; (void) _flag_reg_##name; }

#define DEF_int32(name, default_val, help)                                    \
    int32 FLG_##name(default_val);                                           \
    static int _flag_reg_##name =                                            \
        ::co_flag_detail::register_int32_flag(#name, FLG_##name, help);      \
    static void _flag_unused_##name() { (void) FLG_##name; (void) _flag_reg_##name; }

#define DEF_int64(name, default_val, help)                                    \
    int64 FLG_##name(default_val);                                           \
    static int _flag_reg_##name =                                            \
        ::co_flag_detail::register_int64_flag(#name, FLG_##name, help);      \
    static void _flag_unused_##name() { (void) FLG_##name; (void) _flag_reg_##name; }

#define DEF_bool(name, default_val, help)                                     \
    bool FLG_##name(default_val);                                            \
    static int _flag_reg_##name =                                            \
        ::co_flag_detail::register_bool_flag(#name, FLG_##name, help);       \
    static void _flag_unused_##name() { (void) FLG_##name; (void) _flag_reg_##name; }

#define DEC_string(name) extern fastring FLG_##name
#define DEC_int32(name) extern int32 FLG_##name
#define DEC_int64(name) extern int64 FLG_##name
#define DEC_bool(name) extern bool FLG_##name

#endif // CO_FLAG_H
