cmake_minimum_required(VERSION 3.13)

project(uniapi)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core)

if(WIN32)
    # undef min for WIN32 build, but not effect
    # FIXME：定义之后，minGW 编译报找不到_WIN32_WINNT文件，注释掉
#    remove_definitions(-D min)
endif()

# protobuf-lite 自研实现替代第三方 protobuf 源码
# uniapi 作为接口库，传递 protobuf-lite 和 zrpc 依赖
add_library(${PROJECT_NAME} INTERFACE)
target_link_libraries(${PROJECT_NAME} INTERFACE protobuf-lite zrpc)
