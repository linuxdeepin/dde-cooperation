# ddtk widget behavior tests (pure Qt, runnable on Linux and Windows).
find_package(GTest REQUIRED)
find_package(Qt6 COMPONENTS Core Gui Widgets Test REQUIRED)

set(CMAKE_AUTOMOC ON)

add_executable(ddtk_dialog_tests
    ${CMAKE_CURRENT_SOURCE_DIR}/ddialog_test.cpp
)

target_link_libraries(ddtk_dialog_tests PRIVATE
    GTest::GTest
    Qt6::Core Qt6::Gui Qt6::Widgets
    ddtk
)

add_test(NAME ddtk_dialog_tests COMMAND ddtk_dialog_tests)
