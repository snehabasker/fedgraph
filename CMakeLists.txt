cmake_minimum_required(VERSION 3.24)
project(fedgraph LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(FEDGRAPH_BUILD_TESTS "Build the GoogleTest suite" ON)
option(FEDGRAPH_ENABLE_ASAN "AddressSanitizer + UBSan" OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
endif()
if(FEDGRAPH_ENABLE_ASAN)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

include(FetchContent)

# DuckDB: prebuilt shared library + C API header from the official release
# (the SQL source of the federation). Pinned by version and SHA-256.
set(FEDGRAPH_DUCKDB_VERSION 2.0.1)
set(_duckdb_base https://github.com/duckdb/duckdb/releases/download/v${FEDGRAPH_DUCKDB_VERSION})
if(WIN32)
  FetchContent_Declare(duckdb_bin
    URL ${_duckdb_base}/duckdb-shared-libs-windows-amd64.tar.gz
    URL_HASH SHA256=d51f23831423b82418ee1d5bae324484f9fbe4a2c2424fa5b6be3392453c62ce
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
else()
  FetchContent_Declare(duckdb_bin
    URL ${_duckdb_base}/duckdb-shared-libs-linux-amd64.tar.gz
    URL_HASH SHA256=e25502612fed533a243b61f23a2a574daad030e7e88906222a5f0ab30d06769e
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
endif()
FetchContent_MakeAvailable(duckdb_bin)

add_library(duckdb SHARED IMPORTED GLOBAL)
target_include_directories(duckdb INTERFACE ${duckdb_bin_SOURCE_DIR})
if(WIN32)
  set_target_properties(duckdb PROPERTIES
    IMPORTED_LOCATION ${duckdb_bin_SOURCE_DIR}/duckdb.dll
    IMPORTED_IMPLIB ${duckdb_bin_SOURCE_DIR}/duckdb.lib)
else()
  set_target_properties(duckdb PROPERTIES IMPORTED_LOCATION ${duckdb_bin_SOURCE_DIR}/libduckdb.so)
endif()

add_library(fedgraph_core
  src/dictionary.cpp
  src/query.cpp
  src/graph_store.cpp
  src/duck.cpp
  src/table_source.cpp
  src/planner.cpp
  src/executor.cpp
  src/oracle.cpp)
target_include_directories(fedgraph_core PUBLIC include)
target_link_libraries(fedgraph_core PUBLIC duckdb)

add_executable(fedgraph src/main.cpp)
target_link_libraries(fedgraph PRIVATE fedgraph_core)

# Put the DuckDB runtime next to every executable (Windows has no rpath).
function(fedgraph_copy_runtime target)
  if(WIN32)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${duckdb_bin_SOURCE_DIR}/duckdb.dll $<TARGET_FILE_DIR:${target}>)
  endif()
endfunction()
fedgraph_copy_runtime(fedgraph)

if(FEDGRAPH_BUILD_TESTS)
  FetchContent_Declare(googletest
    URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
    URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)

  enable_testing()
  add_executable(fedgraph_tests
    tests/dictionary_test.cpp
    tests/query_test.cpp
    tests/graph_store_test.cpp
    tests/table_source_test.cpp
    tests/planner_test.cpp
    tests/executor_test.cpp
    tests/random_query_test.cpp)
  target_link_libraries(fedgraph_tests PRIVATE fedgraph_core GTest::gtest_main)
  fedgraph_copy_runtime(fedgraph_tests)
  include(GoogleTest)
  gtest_discover_tests(fedgraph_tests DISCOVERY_MODE PRE_TEST)
endif()
