cmake_minimum_required(VERSION 3.1)
project(protobuf-lite)

add_library(${PROJECT_NAME} STATIC
    protodata.cpp
)

set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(${PROJECT_NAME}
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
