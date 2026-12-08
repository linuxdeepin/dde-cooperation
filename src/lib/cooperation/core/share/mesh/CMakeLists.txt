# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
#
# SPDX-License-Identifier: GPL-3.0-or-later

# Protocol 1.6 cooperation implementation (wire codec, sessions, platform glue).
# Kept as a static library so unit tests can link it without the hidden
# visibility of cooperation-core.

# PNG is only needed to bridge platforms whose clipboard exposes image/png
# (X11). Windows uses native CF_DIB through image/bmp, so the product still
# builds there when libpng is unavailable (install the vcpkg port to enable
# image clipboard between Windows and X11 peers).
find_package(PNG QUIET)
if(PNG_FOUND)
    set(COOP_BARRIER_PNG_LIBRARY PNG::PNG)
    message(STATUS "coop-mesh: PNG clipboard bridge enabled")
else()
    set(COOP_BARRIER_PNG_LIBRARY "")
    message(WARNING "coop-mesh: libpng not found; image/png clipboard fallback disabled")
endif()

add_library(coop-mesh STATIC
    protocol_types.cpp
    protocol_codec.cpp
    secure_stream.cpp
    keymap.cpp
    clipboard_codec.cpp
    clipboard_stream.cpp
    server_config.cpp
    session.cpp
    client_session.cpp
    server_session.cpp
    edge_switch.cpp
)

target_include_directories(coop-mesh
    PUBLIC
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}
    PRIVATE
        ${CMAKE_SOURCE_DIR}/src/infrastructure/sslconf/src
)

# netutil (uasio + asio compatibility) is part of the public TLS stream type.
target_link_libraries(coop-mesh
    PUBLIC
        netutil
        deskmesh
    PRIVATE
        sslconf
        ${COOP_BARRIER_PNG_LIBRARY}
)

if(PNG_FOUND)
    # Propagate to mesh_tests so PNG-specific unit tests compile only when
    # the codec actually has the bridge.
    target_compile_definitions(coop-mesh PUBLIC COOP_MESH_HAVE_PNG=1)
endif()

if(FPIC)
    set_target_properties(coop-mesh PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
