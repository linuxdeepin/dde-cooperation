# Dialog image comparison: renders the same dialogs with the real DTK and with
# the ddtk look-alike layer, then compares both screenshots.
set(CD ${CMAKE_SOURCE_DIR}/src/lib/cooperation/core)

set(GALLERY_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/gallery.cpp
    ${CMAKE_SOURCE_DIR}/src/common/logger.cpp
    ${CD}/net/helper/dialogs/cooperationdialog.cpp
    ${CD}/net/helper/dialogs/cooperationtaskdialog.cpp
    ${CD}/net/helper/dialogs/ipdirectdialog.cpp
    ${CD}/gui/utils/cooperationguihelper.cpp
)

find_package(Qt6 COMPONENTS Core Gui Widgets REQUIRED)

set(CMAKE_AUTOMOC ON)

function(add_gallery target)
    add_executable(${target} ${GALLERY_SOURCES})
    target_include_directories(${target} PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CD}
        ${CMAKE_SOURCE_DIR}/src/lib/common
        ${CMAKE_SOURCE_DIR}/src/infrastructure/logging/include
        ${CMAKE_SOURCE_DIR}/src/infrastructure/basekit/include
        ${CMAKE_SOURCE_DIR}/src/infrastructure/fmt/include
    )
    target_link_libraries(${target} PRIVATE
        Qt6::Core Qt6::Gui Qt6::Widgets
        logging basekit fmt
    )
endfunction()

add_gallery(ui_gallery_ddtk)
target_compile_definitions(ui_gallery_ddtk PRIVATE DDTK_FORCE_COMPAT)
target_link_libraries(ui_gallery_ddtk PRIVATE ddtk)

# Visual preview of the notification bubble (no UOS counterpart to compare).
add_executable(notification_preview
    ${CMAKE_CURRENT_SOURCE_DIR}/notification_preview.cpp
)
target_link_libraries(notification_preview PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets ddtk)

if (NOT WIN32)
    # Reference rendering with the real DTK, only possible on UOS/Linux.
    find_package(Dtk6 COMPONENTS Widget REQUIRED)
    add_gallery(ui_gallery_dtk)
    target_compile_definitions(ui_gallery_dtk PRIVATE GALLERY_USE_DTK)
    target_link_libraries(ui_gallery_dtk PRIVATE Dtk6::Widget)

    add_test(NAME ui_gallery_compare
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/compare.sh
                $<TARGET_FILE:ui_gallery_dtk>
                $<TARGET_FILE:ui_gallery_ddtk>
                ${CMAKE_CURRENT_BINARY_DIR}/images
    )
endif()
