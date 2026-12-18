cmake_minimum_required(VERSION 3.13)

project(dde-cooperation VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# GCC 8 (UOS 20) keeps std::filesystem in a separate archive, GCC >= 9 folds it
# into libstdc++ and the separate archive may no longer exist.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9.0)
    set(CMAKE_CXX_STANDARD_LIBRARIES "${CMAKE_CXX_STANDARD_LIBRARIES} -lstdc++fs")
endif()

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if (NOT WIN32)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g -Wall -fPIE")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wl,--as-need")

    #安全加固
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Werror=return-type")

    #安全加固
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fstack-protector-all")
    if (${CMAKE_SYSTEM_PROCESSOR} MATCHES "mips")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -z noexecstack -z relro")
        add_definitions(-D ARCH_MIPSEL)
    endif()
endif()

if(WIN32)
    # windeployqt 依赖
    include (cmake/qt-helper.cmake)

    # windows 并行编译选项
    cmake_host_system_information(RESULT CPU_NUMBER_OF_LOGICAL_CORES QUERY NUMBER_OF_LOGICAL_CORES)
    add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/MP${CPU_NUMBER_OF_LOGICAL_CORES}>)
endif()

include(GNUInstallDirs)

option(FPIC "build with -fPIC" FALSE)

if(MSVC)
    add_compile_options(/fp:fast /EHsc /wd4324 /wd4244)
    add_link_options(/SAFESEH:NO)
    if(CMAKE_CXX_FLAGS MATCHES "/W[0-4]")
        string(REGEX REPLACE "/W[0-4]" "/W4" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    else()
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /W4")
    endif()
else()
    add_compile_options(-Wall -O2 -g -Wno-sign-compare -Wno-strict-aliasing)
    set(FPIC TRUE)
endif()

if(NOT DEFINED LIB_INSTALL_DIR)
    set(LIB_INSTALL_DIR ${CMAKE_INSTALL_FULL_LIBDIR})
endif()

include (cmake/version.cmake)

message("   >>> LIB_INSTALL_DIR  ${LIB_INSTALL_DIR}")
message("   >>> COMPILE ON SYSTEM: ${CMAKE_SYSTEM}")

include_directories(include)

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} ${PROJECT_SOURCE_DIR}/cmake)

if (WIN32)
    configure_file(cmake/vcpkg.json.in ${CMAKE_SOURCE_DIR}/vcpkg.json @ONLY)

    set(DEPLOY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/output")
    message("   >>> DEPLOY_OUTPUT_DIRECTORY  ${DEPLOY_OUTPUT_DIRECTORY}")

    # windows runtime output defined
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${DEPLOY_OUTPUT_DIRECTORY})
#    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${DEPLOY_OUTPUT_DIRECTORY})
#    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${DEPLOY_OUTPUT_DIRECTORY})

    file(GLOB INNO_SCRIPTS ${CMAKE_CURRENT_SOURCE_DIR}/dist/inno/scripts)
    file(COPY ${INNO_SCRIPTS} DESTINATION ${CMAKE_BINARY_DIR})
endif()

# 如果未设置CMAKE_BUILD_TYPE，则将其设置为Release
if(NOT CMAKE_BUILD_TYPE)
   message("Build type is not defined, default to Debug")
   set(CMAKE_BUILD_TYPE "Debug")
endif()
message("   >>> CMAKE_BUILD_TYPE  ${CMAKE_BUILD_TYPE}")

# 后台进程安装目录
if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
  set(EXECUTABLE_INSTALL_DIR "")
else()
  set(EXECUTABLE_INSTALL_DIR "${CMAKE_INSTALL_PREFIX}/libexec/${PROJECT_NAME}")
endif()

option(ENABLE_SLOTIPC "Enable local SlotIPC for file manager transfer entry" ON)

# Find Qt version
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core)
message("   >>> Found Qt version: ${QT_VERSION_MAJOR}")
# 检查并设置环境变量
if(NOT DEFINED ENV{QT_SELECT})
    set(ENV{QT_SELECT} "qt${QT_VERSION_MAJOR}")
endif()
message("   >>> Build with Qt version: $ENV{QT_SELECT}")

if (QT_VERSION_MAJOR MATCHES 6)
    set(DTK_VERSION_MAJOR 6)
else()
    set(DTK_VERSION_MAJOR "")
endif()
message("   >>> Build with DTK: ${DTK_VERSION_MAJOR}")

# windows7 support: Qt6 起官方只支持 Windows 10 及以上，不能再把 _WIN32_WINNT 降到 0x0601
if (WIN32 AND QT_VERSION_MAJOR EQUAL 5)
    add_definitions(-D_WIN32_WINNT=0x0601)
    add_definitions(-DWINVER=0x0601)
endif()

# windows.h 默认把 min/max 定义成宏，会破坏 std::numeric_limits<T>::max() 之类的写法，
# 这里统一关掉，改用 std::min/std::max。
if (MSVC)
    add_definitions(-DNOMINMAX)
endif()

# 文件管理器本地 SlotIPC（仅本地 IPC，无网络监听）
if(ENABLE_SLOTIPC)
    add_definitions(-DENABLE_SLOTIPC)
    message("   >>> Build with local SlotIPC!")
endif()

# 引入翻译生成
include(translation-generate)

# header-only libraries: picojson (self-implemented)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/src/infrastructure/json)

option(DOTEST "option for test" OFF)
option(BUILD_HTTPWEB_BENCH "build the httpweb transfer benchmark" OFF)

# 单元测试 (参考 deepin-system-monitor 模式)
if(DOTEST)
    # 激活 ENABLE_AUTO_UNIT_TEST: 让 app 跳过单例互斥 + singleapplication 在退出路径 flush gcov,
    # 配合 tools/coverage/gcov_flush_shim.c 实现运行真实程序采集覆盖率。
    # 必须在 add_subdirectory(src) 之前, 让源码中的测试隔离宏也生效。
    add_compile_definitions(ENABLE_AUTO_UNIT_TEST)
    # 产品二进制没有插桩也会引用 __gcov_dump()，显式链接运行时避免未定义符号。
    # 用 link_libraries 保证库排在目标文件之后，静态库符号才会被解析。
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        link_libraries(gcov)
    endif()
endif()

if(MSVC)
    add_compile_options(/utf-8)
endif()
add_subdirectory(src)

if(DOTEST)
    enable_testing()
    add_subdirectory(tests)
endif()

# The benchmark is independent from DOTEST: it needs no GTest.
if(BUILD_HTTPWEB_BENCH)
    add_subdirectory(tests/benchmarks)
endif()

