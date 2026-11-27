# co compat layer unit tests
find_package(GTest REQUIRED)

set(CO_COMPAT_TESTS
    test_fastring.cpp
    test_json.cpp
    test_chan.cpp
    test_lru_map.cpp
    test_socket.cpp
    test_flag.cpp
    test_log.cpp
)

add_executable(co_compat_tests ${CO_COMPAT_TESTS})
target_link_libraries(co_compat_tests PRIVATE
    GTest::GTest
    GTest::Main
    co
)
target_include_directories(co_compat_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src/compat/co/include
)
# pthread needed for std::thread used in tests
find_package(Threads REQUIRED)
target_link_libraries(co_compat_tests PRIVATE Threads::Threads)

add_test(NAME co_compat_tests COMMAND co_compat_tests)
