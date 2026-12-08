# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
#
# SPDX-License-Identifier: GPL-3.0-or-later

find_package(GTest REQUIRED)

add_executable(mesh_tests
    protocol_test.cpp
    tls_test.cpp
    keymap_test.cpp
    clipboard_test.cpp
    server_config_test.cpp
    client_session_test.cpp
    server_session_test.cpp
    edge_switch_test.cpp
)

target_include_directories(mesh_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/infrastructure/sslconf/src
)

target_link_libraries(mesh_tests PRIVATE
    coop-mesh
    sslconf
    GTest::GTest
    GTest::Main
)

add_test(NAME mesh_tests COMMAND mesh_tests)
