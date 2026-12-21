# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: GPL-3.0-or-later

# IP direct end-to-end helper and local CTest entry. The same helper is used
# by run-ipdirect-e2e.sh in --remote mode to exercise two real endpoints.

find_package(Qt6 REQUIRED COMPONENTS Core Network)

set(CMAKE_AUTOMOC ON)

add_executable(ipdirect_e2e ipdirect_e2e.cpp)
target_link_libraries(ipdirect_e2e PRIVATE
    Qt6::Core Qt6::Network
    sessionmanager session httpweb sslconf logging)
target_include_directories(ipdirect_e2e PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/lib/common
    ${CMAKE_SOURCE_DIR}/src/lib/common/manager
    ${CMAKE_SOURCE_DIR}/src/lib/common/session
    ${CMAKE_SOURCE_DIR}/src/lib/common/httpweb
    ${CMAKE_SOURCE_DIR}/src/infrastructure/sslconf/include
    ${CMAKE_SOURCE_DIR}/src/infrastructure/json)

add_test(NAME ipdirect_e2e_local
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/run-ipdirect-e2e.sh
            --local
            --helper $<TARGET_FILE:ipdirect_e2e>)

# Cooperation / clipboard / input / file-transfer end-to-end helper. The same
# binary drives both endpoints; run-cooperation-e2e.sh orchestrates it in
# --local or --remote mode.
find_package(X11 QUIET)

add_executable(cooperation_e2e cooperation_e2e.cpp)
target_link_libraries(cooperation_e2e PRIVATE
    Qt6::Core Qt6::Network
    coop-mesh sessionmanager httpweb sslconf logging)
target_include_directories(cooperation_e2e PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/lib/common
    ${CMAKE_SOURCE_DIR}/src/lib/common/manager
    ${CMAKE_SOURCE_DIR}/src/lib/common/session
    ${CMAKE_SOURCE_DIR}/src/lib/common/httpweb
    ${CMAKE_SOURCE_DIR}/src/infrastructure/sslconf/include
    ${CMAKE_SOURCE_DIR}/src/infrastructure/json
    ${CMAKE_SOURCE_DIR}/src/infrastructure/deskmesh/include
    ${CMAKE_SOURCE_DIR}/src/lib/cooperation/core/share)

if(X11_FOUND AND X11_Xtst_LIB)
    target_compile_definitions(cooperation_e2e PRIVATE COOP_E2E_HAVE_X11=1)
    target_include_directories(cooperation_e2e PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(cooperation_e2e PRIVATE ${X11_LIBRARIES} ${X11_Xtst_LIB})
endif()

add_test(NAME cooperation_e2e_local
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/run-cooperation-e2e.sh
            --local
            --helper $<TARGET_FILE:cooperation_e2e>)
set_tests_properties(cooperation_e2e_local PROPERTIES
    SKIP_RETURN_CODE 2
    TIMEOUT 240)
