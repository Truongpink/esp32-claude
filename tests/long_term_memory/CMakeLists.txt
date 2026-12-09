cmake_minimum_required(VERSION 3.16)
project(long_term_memory_store_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(CJSON REQUIRED IMPORTED_TARGET libcjson)

add_executable(long_term_memory_store_test
    ../../firmware/board/chatai-tpios/long_term_memory_store.cc
    long_term_memory_store_test.cc
)

target_include_directories(long_term_memory_store_test PRIVATE
    ../../firmware/board/chatai-tpios
    include
)
target_link_libraries(long_term_memory_store_test PRIVATE PkgConfig::CJSON)

enable_testing()
add_test(NAME long_term_memory_store COMMAND long_term_memory_store_test)
