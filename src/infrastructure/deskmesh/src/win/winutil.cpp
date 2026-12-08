// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "winutil.h"

#include <cstring>
#include <vector>

#include <utility>

namespace deskmesh::win {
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

bool utf8ToWide(const std::string &text, std::wstring *out)
{
    if (!out)
        return false;

    out->clear();
    if (text.empty())
        return true;

    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0)
        return false;

    std::wstring wide(static_cast<size_t>(length), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), wide.data(), length)
        != length) {
        out->clear();
        return false;
    }

    *out = std::move(wide);
    return true;
}

std::string wideToUtf8(const std::wstring &text)
{
    if (text.empty())
        return std::string();

    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0,
                                           nullptr, nullptr);
    if (length <= 0)
        return std::string();

    std::string utf8(static_cast<size_t>(length), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                            utf8.data(), length, nullptr, nullptr)
        != length) {
        return std::string();
    }
    return utf8;
}

std::string lastErrorMessage()
{
    return lastErrorMessage(GetLastError());
}

std::string lastErrorMessage(DWORD error)
{
    LPWSTR buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
            | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);

    std::string message;
    if (length > 0 && buffer) {
        std::wstring wide(buffer, length);
        while (!wide.empty() && (wide.back() == L'\r' || wide.back() == L'\n'))
            wide.pop_back();
        message = wideToUtf8(wide);
    }
    if (buffer)
        LocalFree(buffer);

    if (message.empty())
        message = "Windows error " + std::to_string(static_cast<unsigned long>(error));
    return message;
}

uint32_t codePointFromUtf16(const wchar_t *units, size_t count)
{
    if (!units || count == 0)
        return 0;

    const uint32_t first = static_cast<uint32_t>(units[0]) & 0xffffu;
    if (first >= 0xd800 && first <= 0xdbff) {
        if (count < 2)
            return 0;
        const uint32_t second = static_cast<uint32_t>(units[1]) & 0xffffu;
        if (second < 0xdc00 || second > 0xdfff)
            return 0;
        return 0x10000u + ((first - 0xd800u) << 10) + (second - 0xdc00u);
    }
    if (first >= 0xdc00 && first <= 0xdfff)
        return 0;
    return first;
}

double monitorScale(HMONITOR monitor)
{
    using GetDpiForMonitorFn = HRESULT(WINAPI *)(HMONITOR, int, UINT *, UINT *);

    static const GetDpiForMonitorFn getDpiForMonitor = [] {
        const HMODULE module = LoadLibraryW(L"Shcore.dll");
        if (!module)
            return static_cast<GetDpiForMonitorFn>(nullptr);
        return loadProcedure<GetDpiForMonitorFn>(module, "GetDpiForMonitor");
    }();

    if (!getDpiForMonitor || !monitor)
        return 1.0;

    constexpr int kMdtEffectiveDpi = 0;
    UINT dpiX = 96;
    UINT dpiY = 96;
    if (FAILED(getDpiForMonitor(monitor, kMdtEffectiveDpi, &dpiX, &dpiY)) || dpiX == 0)
        return 1.0;
    return static_cast<double>(dpiX) / 96.0;
}

} // namespace deskmesh::win
