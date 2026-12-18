// SPDX-FileCopyrightText: 2025-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "filesystem.h"
#include <filesystem>
#if SYSAPI_WIN32
#include "win32/encodingutilities.h"
#endif
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <cerrno>
#include <cstring>
#if !SYSAPI_WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <vector>
#endif

namespace sslconf {

namespace {

#if SYSAPI_WIN32
std::wstring current_user_sid_string()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        throw std::runtime_error("could not open process token");

    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    std::vector<BYTE> buffer(needed);
    if (needed == 0 || !GetTokenInformation(token, TokenUser, buffer.data(), needed, &needed)) {
        CloseHandle(token);
        throw std::runtime_error("could not query process token user");
    }
    auto *user = reinterpret_cast<TOKEN_USER *>(buffer.data());
    LPWSTR sidString = nullptr;
    if (!ConvertSidToStringSidW(user->User.Sid, &sidString)) {
        CloseHandle(token);
        throw std::runtime_error("could not convert user SID");
    }
    std::wstring result(sidString);
    LocalFree(sidString);
    CloseHandle(token);
    return result;
}

void apply_owner_only_dacl(const fs::path &path)
{
    const std::wstring sddl = L"D:P(A;;FA;;;" + current_user_sid_string() + L")";
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),
                                                              SDDL_REVISION_1, &sd, nullptr))
        throw std::runtime_error("could not build owner-only security descriptor");

    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    PACL dacl = nullptr;
    if (!GetSecurityDescriptorDacl(sd, &daclPresent, &dacl, &daclDefaulted) || !daclPresent) {
        LocalFree(sd);
        throw std::runtime_error("could not extract owner-only DACL");
    }

    std::wstring nativePath = path.native();
    const DWORD rc = SetNamedSecurityInfoW(
            nativePath.data(), SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            nullptr, nullptr, dacl, nullptr);
    LocalFree(sd);
    if (rc != ERROR_SUCCESS)
        throw std::runtime_error("could not secure file permissions: " + path.u8string());
}
#endif

template<class Stream>
void open_utf8_path_impl(Stream& stream, const fs::path& path, std::ios_base::openmode mode)
{
#if SYSAPI_WIN32
    // on Windows we need to use a non-standard constructor from wchar_t* string
    // which fs::path::native() returns
    stream.open(path.native().c_str(), mode);
#else
    stream.open(path.native().c_str(), mode);
#endif
}

} // namespace

void open_utf8_path(std::ifstream& stream, const fs::path& path, std::ios_base::openmode mode)
{
    open_utf8_path_impl(stream, path, mode);
}

void open_utf8_path(std::ofstream& stream, const fs::path& path, std::ios_base::openmode mode)
{
    open_utf8_path_impl(stream, path, mode);
}

void open_utf8_path(std::fstream& stream, const fs::path& path, std::ios_base::openmode mode)
{
    open_utf8_path_impl(stream, path, mode);
}

std::FILE* fopen_utf8_path(const fs::path& path, const std::string& mode)
{
#if SYSAPI_WIN32
    auto wchar_mode = utf8_to_win_char(mode);
    return _wfopen(path.native().c_str(),
                   reinterpret_cast<wchar_t*>(wchar_mode.data()));
#else
    return std::fopen(path.native().c_str(), mode.c_str());
#endif
}

std::string read_file(const fs::path& path)
{
    std::ifstream stream;
    open_utf8_path(stream, path, std::ios::in | std::ios::binary);
    if (!stream) {
        throw std::runtime_error("could not open file for reading: " + path.u8string());
    }
    return std::string(std::istreambuf_iterator<char>(stream),
                       std::istreambuf_iterator<char>());
}

void write_file(const fs::path& path, const char* data, std::size_t size)
{
#if SYSAPI_WIN32
    std::ofstream stream;
    open_utf8_path(stream, path, std::ios::out | std::ios::binary);
    if (!stream)
        throw std::runtime_error("could not open file for writing: " + path.u8string());
    stream.write(data, static_cast<std::streamsize>(size));
    if (!stream)
        throw std::runtime_error("could not write file: " + path.u8string());
    stream.close();
    apply_owner_only_dacl(path);
#else
    const int fd = ::open(path.native().c_str(), O_WRONLY | O_CREAT | O_TRUNC,
                          S_IRUSR | S_IWUSR);
    if (fd < 0)
        throw std::runtime_error("could not open file for writing: " + path.u8string());
    if (::fchmod(fd, S_IRUSR | S_IWUSR) != 0) {
        const int err = errno;
        ::close(fd);
        throw std::runtime_error("could not secure file permissions: " + path.u8string()
                                 + ": " + std::strerror(err));
    }
    const char *cursor = data;
    std::size_t remaining = size;
    while (remaining > 0) {
        const ssize_t written = ::write(fd, cursor, remaining);
        if (written < 0) {
            if (errno == EINTR)
                continue;
            const int err = errno;
            ::close(fd);
            throw std::runtime_error("could not write file: " + path.u8string()
                                     + ": " + std::strerror(err));
        }
        cursor += written;
        remaining -= static_cast<std::size_t>(written);
    }
    if (::close(fd) != 0)
        throw std::runtime_error("could not close file: " + path.u8string());
#endif
}

void enforce_private_file_permissions(const fs::path& path)
{
#if SYSAPI_WIN32
    apply_owner_only_dacl(path);
#else
    if (::chmod(path.native().c_str(), S_IRUSR | S_IWUSR) != 0) {
        throw std::runtime_error("could not secure file permissions: " + path.u8string()
                                 + ": " + std::strerror(errno));
    }
#endif
}

void enforce_private_directory_permissions(const fs::path& path)
{
#if SYSAPI_WIN32
    apply_owner_only_dacl(path);
#else
    if (::chmod(path.native().c_str(), S_IRWXU) != 0) {
        throw std::runtime_error("could not secure directory permissions: " + path.u8string()
                                 + ": " + std::strerror(errno));
    }
#endif
}

bool has_owner_only_permissions(const fs::path& path)
{
#if SYSAPI_WIN32
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD rc = GetNamedSecurityInfoW(path.native().c_str(), SE_FILE_OBJECT,
                                          DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                          &dacl, nullptr, &sd);
    if (rc != ERROR_SUCCESS || !sd || !dacl) {
        if (sd)
            LocalFree(sd);
        return false;
    }

    std::wstring ownerSid;
    try {
        ownerSid = current_user_sid_string();
    } catch (...) {
        LocalFree(sd);
        return false;
    }

    bool ownerOnly = true;
    ACL_SIZE_INFORMATION info {};
    if (!GetAclInformation(dacl, &info, sizeof(info), AclSizeInformation) || info.AceCount == 0)
        ownerOnly = false;
    for (DWORD i = 0; ownerOnly && i < info.AceCount; ++i) {
        void *ace = nullptr;
        if (!GetAce(dacl, i, &ace)) {
            ownerOnly = false;
            break;
        }
        auto *header = static_cast<ACE_HEADER *>(ace);
        if ((header->AceFlags & INHERITED_ACE) != 0
            || header->AceType != ACCESS_ALLOWED_ACE_TYPE) {
            ownerOnly = false;
            break;
        }
        auto *allowed = reinterpret_cast<ACCESS_ALLOWED_ACE *>(ace);
        PSID sid = reinterpret_cast<PSID>(&allowed->SidStart);
        LPWSTR sidString = nullptr;
        if (!ConvertSidToStringSidW(sid, &sidString)) {
            ownerOnly = false;
            break;
        }
        const std::wstring sidValue(sidString);
        LocalFree(sidString);
        if (sidValue != ownerSid)
            ownerOnly = false;
    }
    LocalFree(sd);
    return ownerOnly;
#else
    struct stat st {};
    if (::stat(path.native().c_str(), &st) != 0)
        return false;
    const mode_t mode = st.st_mode & 0777;
    if (S_ISDIR(st.st_mode))
        return mode == 0700;
    return mode == 0600;
#endif
}
} // namespace sslconf
