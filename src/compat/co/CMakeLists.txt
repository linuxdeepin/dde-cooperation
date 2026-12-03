# Self-researched co compatibility layer (replaces 3rdparty/coost)

file(GLOB CO_SRC_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)

add_library(co STATIC ${CO_SRC_FILES})

target_include_directories(co PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_include_directories(co PRIVATE
    ${PROJECT_SOURCE_DIR}/src/infrastructure/json
)

target_compile_definitions(co PRIVATE PICOJSON_USE_INT64)

if(WIN32)
    target_link_libraries(co PUBLIC ws2_32)
else()
    target_link_libraries(co PUBLIC pthread)
    set_target_properties(co PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
