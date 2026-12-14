# SPDX-FileCopyrightText: 2025 - 2026 UnionTech Software Technology Co., Ltd.
#
# SPDX-License-Identifier: GPL-3.0-or-later

# Android 侧的 OpenSSL 只能来自 $ANDROID_HOME/android_openssl（KDAB 的
# android_openssl 预编译包，不是 NDK/SDK 组件）：
#   * NDK 不带 OpenSSL，sysroot 里既没有 openssl 头也没有 libssl/libcrypto；
#   * 平台自带的 libssl.so/libcrypto.so 是 BoringSSL，不在 NDK 稳定 ABI 清单里，
#     Google 不支持应用直接链接，API 也与 OpenSSL 不同。
# 该预编译包的库名带版本后缀（libssl_3.so / libssl_1_1.so），不符合 FindOpenSSL
# 的约定，因此这里直接给出路径，不走 find_package(OpenSSL)。
#
# 桌面端（Linux/Windows）不使用本模块：由 find_package(OpenSSL) 取系统版本 ——
# Qt5 的 UOS V20 环境是 OpenSSL 1.1.1，Qt6 的新系统一般是 3.x，源码里用
# OPENSSL_VERSION_NUMBER 分支兼容两种。
#
# 用法：include(android-openssl) 后调用 dde_android_openssl()

set(DDE_ANDROID_OPENSSL_SERIES "ssl_3" CACHE STRING
    "Android 侧 OpenSSL 预编译库系列：ssl_3 或 ssl_1.1")

macro(dde_android_openssl)
    if (NOT DEFINED ENV{ANDROID_HOME})
        message(FATAL_ERROR "ANDROID_HOME环境变量未设置！")
    endif()

    set(_openssl_root "$ENV{ANDROID_HOME}/android_openssl")
    set(_openssl_dir "${_openssl_root}/${DDE_ANDROID_OPENSSL_SERIES}")
    set(_openssl_abi "${CMAKE_ANDROID_ARCH_ABI}")

    if (DDE_ANDROID_OPENSSL_SERIES STREQUAL "ssl_1.1")
        set(_openssl_suffix "1_1")
    else()
        set(_openssl_suffix "3")
    endif()

    set(_openssl_crypto "${_openssl_dir}/${_openssl_abi}/libcrypto_${_openssl_suffix}.so")
    set(_openssl_ssl "${_openssl_dir}/${_openssl_abi}/libssl_${_openssl_suffix}.so")
    if (NOT EXISTS "${_openssl_ssl}" OR NOT EXISTS "${_openssl_crypto}")
        message(FATAL_ERROR
            "未找到 ${DDE_ANDROID_OPENSSL_SERIES} 预编译 OpenSSL（ABI: ${_openssl_abi}）："
            "${_openssl_dir}\n"
            "请检查 $ANDROID_HOME/android_openssl 是否完整，"
            "或用 -DDDE_ANDROID_OPENSSL_SERIES=ssl_1.1 回退到 1.1 系列。")
    endif()

    set(OPENSSL_ROOT_DIR "${_openssl_dir}/${_openssl_abi}")
    set(OPENSSL_INCLUDE_DIR "${_openssl_dir}/include")
    set(OPENSSL_LIBRARIES "${_openssl_crypto}" "${_openssl_ssl}")
    set(OPENSSL_VERSION "${DDE_ANDROID_OPENSSL_SERIES}")

    message(STATUS "Android OpenSSL: ${OPENSSL_VERSION} (${_openssl_abi}) -> ${_openssl_dir}")
endmacro()
