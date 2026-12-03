# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
#
# SPDX-License-Identifier: GPL-3.0-or-later

# Self-developed mDNS/DNS-SD module (replaces QtZeroConf/BonjourSDK)

set(CMAKE_AUTOMOC ON)

add_library(mdns STATIC
    dnsmessage.cpp
    mdnsservice.cpp
)

target_include_directories(mdns PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Core Network REQUIRED)
target_link_libraries(mdns PUBLIC
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Network
)
