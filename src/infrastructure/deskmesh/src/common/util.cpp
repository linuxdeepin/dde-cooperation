// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "util.h"

#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
#elif defined(__APPLE__) || defined(__linux__)
#    include <pthread.h>
#endif

namespace deskmesh::detail {
#if defined(_WIN32)
namespace {

template <typename Function>
Function loadProcedure(HMODULE module, const char *name)
{
    const FARPROC procedure = module ? GetProcAddress(module, name) : nullptr;
    Function function = nullptr;
    static_assert(sizeof(function) == sizeof(procedure),
                  "unexpected function pointer size");
    if (procedure)
        std::memcpy(&function, &procedure, sizeof(function));
    return function;
}

} // namespace
#endif

std::string toLowerAscii(std::string value)
{
    for (char &c : value) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return value;
}

std::string getEnv(const char *name)
{
    const char *value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

bool envIsSet(const char *name)
{
    const char *value = std::getenv(name);
    return value && value[0] != '\0';
}

bool envEqualsNoCase(const char *name, const char *value)
{
    const char *actual = std::getenv(name);
    if (!actual)
        return false;
    return toLowerAscii(actual) == toLowerAscii(value);
}

void setThreadName(const char *name)
{
#if defined(_WIN32)
    using SetThreadDescriptionFn = HRESULT(WINAPI *)(HANDLE, PCWSTR);
    static const SetThreadDescriptionFn setThreadDescription =
        loadProcedure<SetThreadDescriptionFn>(GetModuleHandleW(L"kernel32.dll"),
                                              "SetThreadDescription");
    if (setThreadDescription && name) {
        wchar_t wide[64] = {};
        const int length = MultiByteToWideChar(CP_UTF8, 0, name, -1, wide,
                                               static_cast<int>(sizeof(wide) / sizeof(wide[0])));
        if (length > 0)
            setThreadDescription(GetCurrentThread(), wide);
    }
#elif defined(__APPLE__)
    // macOS accepts a single argument and silently truncates long names.
    if (name)
        pthread_setname_np(name);
#elif defined(__linux__)
    char buffer[16] = {};
    std::strncpy(buffer, name, sizeof(buffer) - 1);
    pthread_setname_np(pthread_self(), buffer);
#else
    (void)name;
#endif
}

} // namespace deskmesh::detail
