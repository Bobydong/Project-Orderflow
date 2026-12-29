cmake_minimum_required(VERSION 3.16)
project(ProjectOrderflow LANGUAGES CXX)

# Let editors use the same compiler settings as the build.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CLOB_ENGINE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../clob-engine"
    CACHE PATH "Path to the clob-engine checkout")
if(NOT EXISTS "${CLOB_ENGINE_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Set CLOB_ENGINE_SOURCE_DIR to the clob-engine checkout.")
endif()
set(BUILD_BENCHMARKS OFF CACHE BOOL "Build clob-engine benchmarks" FORCE)
add_subdirectory("${CLOB_ENGINE_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/clob-engine" EXCLUDE_FROM_ALL)

add_library(book_replay src/book_replay.cpp)
target_include_directories(book_replay PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/lib")
target_compile_features(book_replay PUBLIC cxx_std_20)
target_link_libraries(book_replay PUBLIC clob)

add_library(terminal_display src/terminal_display.cpp)
target_link_libraries(terminal_display PUBLIC book_replay)

add_executable(itch_parser
    src/parser.cpp
    src/framer.cpp
    src/decoder.cpp
    src/printer.cpp
)
target_compile_features(itch_parser PRIVATE cxx_std_20)
target_link_libraries(itch_parser PRIVATE book_replay terminal_display)

enable_testing()
add_executable(book_replay_tests tests/book_replay_tests.cpp)
target_link_libraries(book_replay_tests PRIVATE book_replay)
add_test(NAME nvda_insertions COMMAND book_replay_tests)

add_executable(book_replay_updates_tests tests/book_replay_updates_tests.cpp)
target_link_libraries(book_replay_updates_tests PRIVATE book_replay)
add_test(NAME nvda_order_updates COMMAND book_replay_updates_tests)

add_executable(terminal_display_tests tests/terminal_display_tests.cpp)
target_link_libraries(terminal_display_tests PRIVATE terminal_display)
add_test(NAME terminal_display COMMAND terminal_display_tests)
