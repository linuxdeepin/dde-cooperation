# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
#
# SPDX-License-Identifier: GPL-3.0-or-later

# Vendored deskmesh platform layer (input capture/injection, clipboard,
# screen layout, hotkeys) built as a private static library. The upstream
# standalone build (shared library, tools, tests, install rules, Qt adapter)
# is intentionally not used here; the protocol layer lives in cooperation-core.

cmake_minimum_required(VERSION 3.13)

project(deskmesh VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(DESKMESH_ABI_VERSION 0)

if(APPLE)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 17)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

if(WIN32)
    # user32 provides input injection, hooks, clipboard and hotkeys.
elseif(APPLE)
    find_library(COCOA_FRAMEWORK Cocoa REQUIRED)
    find_library(CARBON_FRAMEWORK Carbon REQUIRED)
    find_library(APPLICATION_SERVICES_FRAMEWORK ApplicationServices REQUIRED)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11 xtst xfixes xrandr xi)

    # Detected so the Wayland backend can report an actionable reason. The
    # backend itself is still a stub; this mirrors the upstream standalone
    # build so diagnostics match between consumers.
    pkg_check_modules(LIBEI QUIET libei)
    if(LIBEI_FOUND)
        add_compile_definitions(DESKMESH_HAVE_LIBEI=1)
    endif()

    # Native Wayland backend: input injection, treeland cooperation capture,
    # clipboard and screen layout. Protocol XMLs are vendored so the build does
    # not depend on the host wayland-protocols version.
    pkg_check_modules(WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
    pkg_check_modules(XKBCOMMON QUIET IMPORTED_TARGET xkbcommon)
    find_program(WAYLAND_SCANNER wayland-scanner)
    if(WAYLAND_CLIENT_FOUND AND XKBCOMMON_FOUND AND WAYLAND_SCANNER)
        set(DESKMESH_WAYLAND TRUE)
    endif()
endif()

if(DESKMESH_WAYLAND)
    set(DESKMESH_PROTOCOL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/protocols)
    set(DESKMESH_PROTOCOL_OUT ${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols)
    file(MAKE_DIRECTORY ${DESKMESH_PROTOCOL_OUT})

    # xml basename : generated basename
    set(DESKMESH_WAYLAND_PROTOCOLS
        treeland-cooperation-unstable-v1:treeland-cooperation
        virtual-keyboard-unstable-v1:virtual-keyboard
        wlr-virtual-pointer-unstable-v1:virtual-pointer
        ext-data-control-v1:ext-data-control
        security-context-v1:security-context
        xdg-output-unstable-v1:xdg-output)

    set(DESKMESH_WAYLAND_GENERATED)
    foreach(entry IN LISTS DESKMESH_WAYLAND_PROTOCOLS)
        string(REPLACE ":" ";" parts ${entry})
        list(GET parts 0 xml_name)
        list(GET parts 1 code_name)
        set(xml ${DESKMESH_PROTOCOL_DIR}/${xml_name}.xml)
        set(header ${DESKMESH_PROTOCOL_OUT}/${code_name}-client-protocol.h)
        set(source ${DESKMESH_PROTOCOL_OUT}/${code_name}-protocol.c)
        add_custom_command(
            OUTPUT ${header} ${source}
            COMMAND ${WAYLAND_SCANNER} client-header ${xml} ${header}
            COMMAND ${WAYLAND_SCANNER} private-code ${xml} ${source}
            DEPENDS ${xml}
            VERBATIM)
        list(APPEND DESKMESH_WAYLAND_GENERATED ${header} ${source})
    endforeach()
endif()

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/include/deskmesh/version.h.in
    ${CMAKE_CURRENT_BINARY_DIR}/generated/deskmesh/version.h
    @ONLY)

set(DESKMESH_SOURCES
    src/common/filelist.cpp
    src/common/keysym.cpp
    src/common/layout.cpp
    src/common/log.cpp
    src/common/util.cpp
    src/factory.cpp
    src/nullbackend.cpp)

if(WIN32)
    list(APPEND DESKMESH_SOURCES
        src/win/win_keymap.cpp
        src/win/winutil.cpp
        src/win/winbackend.cpp
        src/win/wininjector.cpp
        src/win/winclipboard.cpp
        src/win/winscreenlayout.cpp
        src/win/winhotkey.cpp
        src/win/wincapture.cpp)
elseif(APPLE)
    list(APPEND DESKMESH_SOURCES
        src/mac/mac_keymap.cpp
        src/mac/macbackend.cpp
        src/mac/macinjector.cpp
        src/mac/maccapture.cpp
        src/mac/macclipboard.mm
        src/mac/macscreenlayout.cpp
        src/mac/machotkey.cpp)
else()
    list(APPEND DESKMESH_SOURCES
        src/common/x11util.cpp
        src/x11/x11backend.cpp
        src/x11/x11keymap.cpp
        src/x11/x11clipboard.cpp
        src/x11/x11screenlayout.cpp
        src/x11/x11hotkey.cpp
        src/x11/x11capture.cpp
        src/wayland/waylandbackend.cpp)
    if(DESKMESH_WAYLAND)
        list(APPEND DESKMESH_SOURCES
            ${DESKMESH_WAYLAND_GENERATED}
            src/wayland/waylandconnection.cpp
            src/wayland/waylandinjector.cpp
            src/wayland/waylandcapture.cpp
            src/wayland/waylandclipboard.cpp
            src/wayland/waylandscreenlayout.cpp)
    endif()
endif()

add_library(deskmesh STATIC ${DESKMESH_SOURCES})
add_library(deskmesh::deskmesh ALIAS deskmesh)

target_include_directories(deskmesh
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${DESKMESH_PROTOCOL_OUT})

# Static linkage: consumers must not see dllimport on Windows.
target_compile_definitions(deskmesh PUBLIC DESKMESH_STATIC=1)

if(WIN32)
    target_link_libraries(deskmesh PRIVATE user32)
elseif(APPLE)
    target_link_libraries(deskmesh PRIVATE
        ${COCOA_FRAMEWORK}
        ${CARBON_FRAMEWORK}
        ${APPLICATION_SERVICES_FRAMEWORK})
else()
    target_link_libraries(deskmesh PRIVATE PkgConfig::X11)
    if(DESKMESH_WAYLAND)
        target_compile_definitions(deskmesh PRIVATE DESKMESH_HAVE_WAYLAND=1)
        target_link_libraries(deskmesh PRIVATE
            PkgConfig::WAYLAND_CLIENT
            PkgConfig::XKBCOMMON)
    endif()
endif()

if(MSVC)
    # 这是 vendored 的平台层：保留 /W4 提示，但 MSVC 的 /W4 细节告警
    # 不作为构建失败条件，否则 Win32 后端的移植无法推进。
    target_compile_options(deskmesh PRIVATE /W4 /WX- /permissive- /utf-8)
else()
    target_compile_options(deskmesh PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(APPLE)
    set_source_files_properties(src/mac/macclipboard.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()
