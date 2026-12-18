# Windows notification helper and DDE style bubble tests. Both are pure Qt, so
# they can be compiled and executed on the Linux test machine too.
set(CD ${CMAKE_SOURCE_DIR}/src/lib/cooperation/core)

find_package(GTest REQUIRED)
find_package(Qt6 COMPONENTS Core Gui Widgets Test REQUIRED)

set(CMAKE_AUTOMOC ON)

add_executable(noticeutil_win_tests
    ${CMAKE_CURRENT_SOURCE_DIR}/noticeutil_win_test.cpp
    ${CD}/net/win/noticeutil.cpp
    ${CD}/gui/utils/cooperationguihelper.cpp
    ${CMAKE_SOURCE_DIR}/src/common/logger.cpp
)

target_compile_definitions(noticeutil_win_tests PRIVATE DDTK_FORCE_COMPAT)
target_include_directories(noticeutil_win_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CD}
    ${CMAKE_SOURCE_DIR}/src/lib/common
    ${CMAKE_SOURCE_DIR}/src/infrastructure/logging/include
    ${CMAKE_SOURCE_DIR}/src/infrastructure/basekit/include
    ${CMAKE_SOURCE_DIR}/src/infrastructure/fmt/include
)
target_link_libraries(noticeutil_win_tests PRIVATE
    GTest::GTest
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test
    ddtk logging basekit fmt
)

add_test(NAME noticeutil_win_tests COMMAND noticeutil_win_tests)
