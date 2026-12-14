if(NOT TARGET compat)

if (NOT DEFINED DDE_COOPERATION_PLUGIN_ROOT_DIR)
    set(DDE_COOPERATION_PLUGIN_ROOT_DIR ${LIB_INSTALL_DIR}/dde-cooperation/plugins)
endif()

if (NOT DEFINED DEEPIN_DAEMON_PLUGIN_DIR)
    set(DEEPIN_DAEMON_PLUGIN_DIR ${DDE_COOPERATION_PLUGIN_ROOT_DIR}/daemon)
endif()

# build plugins dir
if(NOT DEFINED DDE_COOPERATION_PLUGIN_ROOT_DEBUG_DIR)
    set(DDE_COOPERATION_PLUGIN_ROOT_DEBUG_DIR ${CMAKE_CURRENT_BINARY_DIR}/plugins)
endif()

if (WIN32)
    set(DEPLOY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/output")
    message("   >>> DEPLOY_OUTPUT_DIRECTORY  ${DEPLOY_OUTPUT_DIRECTORY}")

    # windows runtime output defined
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${DEPLOY_OUTPUT_DIRECTORY})
endif()

# 自研的 co 兼容层没有 coost 的 go() 协程调度器，所有平台都走
# QThreadPool/std::thread 实现，Windows 下同样要打开 DISABLE_GO。
add_definitions(-D DISABLE_GO)

# Self-built lightweight protobuf replacement (pb_lite)
add_subdirectory("${PROJECT_SOURCE_DIR}/src/compat/protobuf-lite" protobuf-lite)

# Self-researched co compatibility layer (replaces 3rdparty/coost)
include_directories(${PROJECT_SOURCE_DIR}/src/compat/co/include)
add_subdirectory("${PROJECT_SOURCE_DIR}/src/compat/co" co)


endif()
