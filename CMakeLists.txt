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

add_library(book_replay src/replay/book_replay.cpp)
target_include_directories(book_replay PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/lib")
target_compile_features(book_replay PUBLIC cxx_std_20)
target_link_libraries(book_replay PUBLIC clob)

add_library(itch_core src/parser/framer.cpp src/parser/decoder.cpp)
target_include_directories(itch_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/lib")
target_compile_features(itch_core PUBLIC cxx_std_20)

add_library(replay_clock src/replay/replay_clock.cpp)
target_include_directories(replay_clock PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/lib")
target_compile_features(replay_clock PUBLIC cxx_std_20)

find_package(Threads REQUIRED)
add_library(order_flow src/analytics/order_flow.cpp)
target_include_directories(order_flow PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/lib")
target_compile_features(order_flow PUBLIC cxx_std_20)
add_library(replay_worker src/replay/replay_worker.cpp)
target_link_libraries(replay_worker PUBLIC itch_core book_replay replay_clock order_flow Threads::Threads)

add_library(order_book_pressure src/analytics/order_book_pressure.cpp src/analytics/pressure_history.cpp)
target_include_directories(order_book_pressure PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/lib")
target_compile_features(order_book_pressure PUBLIC cxx_std_20)

add_library(terminal_display src/terminal/terminal_display.cpp)
target_link_libraries(terminal_display PUBLIC book_replay replay_clock)

add_executable(itch_parser
    src/parser/parser.cpp
    src/terminal/printer.cpp
)
target_compile_features(itch_parser PRIVATE cxx_std_20)
target_link_libraries(itch_parser PRIVATE itch_core book_replay terminal_display)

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

add_executable(replay_worker_tests tests/replay_worker_tests.cpp)
target_link_libraries(replay_worker_tests PRIVATE replay_worker)
add_test(NAME replay_worker COMMAND replay_worker_tests)

add_executable(order_book_pressure_tests tests/order_book_pressure_tests.cpp)
target_link_libraries(order_book_pressure_tests PRIVATE order_book_pressure book_replay)
add_test(NAME order_book_pressure COMMAND order_book_pressure_tests)

add_executable(pressure_history_tests tests/pressure_history_tests.cpp)
target_link_libraries(pressure_history_tests PRIVATE order_book_pressure)
add_test(NAME pressure_history COMMAND pressure_history_tests)

add_executable(order_flow_tests tests/order_flow_tests.cpp)
target_link_libraries(order_flow_tests PRIVATE order_flow)
add_test(NAME order_flow COMMAND order_flow_tests)

option(BUILD_VIEWER "Build the GLFW/ImGui/ImPlot graphical replay viewer" OFF)
if(BUILD_VIEWER)
    include(cmake/ViewerDependencies.cmake)
    add_executable(itch_viewer src/viewer/viewer.cpp src/viewer/order_book_chart.cpp src/viewer/pressure_display.cpp src/viewer/pressure_history_chart.cpp src/viewer/order_flow_display.cpp)
    target_link_libraries(itch_viewer PRIVATE replay_worker order_book_pressure viewer_implot)
endif()
