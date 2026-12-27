cmake_minimum_required(VERSION 3.16)
project(ProjectOrderflow LANGUAGES CXX)

# Let editors use the same include paths and compiler flags as the build.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CLOB_ENGINE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../clob-engine"
    CACHE PATH "Path to the clob-engine source checkout")
if(NOT EXISTS "${CLOB_ENGINE_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "clob-engine was not found. Set CLOB_ENGINE_SOURCE_DIR to its source directory.")
endif()

# Prevent the dependency from downloading Google Benchmark at configure time.
set(BUILD_BENCHMARKS OFF CACHE BOOL "Build clob-engine benchmarks" FORCE)
add_subdirectory("${CLOB_ENGINE_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/clob-engine" EXCLUDE_FROM_ALL)

add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE clob)

enable_testing()
add_test(NAME clob_integration COMMAND my_app)
