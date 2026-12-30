# GUI dependencies are fetched only when BUILD_VIEWER=ON. Revisions and archive
# hashes are pinned so normal terminal builds remain offline and reproducible.
include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(gui_glfw
    URL https://codeload.github.com/glfw/glfw/tar.gz/a74efa0d5628b74adc0426af4c5710e287fa7c2c
    DOWNLOAD_NAME a74efa0d5628b74adc0426af4c5710e287fa7c2c.tar.gz
    DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/_downloads"
    URL_HASH SHA256=7E85E39ADE1EFDDA00734D323A0230B5C938074E9FB2DDBE453BDBB281064D2C)
FetchContent_Declare(gui_imgui
    URL https://codeload.github.com/ocornut/imgui/tar.gz/cb16be3a3fc1f9cd146ae24d52b615f8a05fa93d
    DOWNLOAD_NAME cb16be3a3fc1f9cd146ae24d52b615f8a05fa93d.tar.gz
    DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/_downloads"
    URL_HASH SHA256=E866D1AE59A4C0941E08C5A14F2EC3957777FB61B768C75B003160926D268CF0)
FetchContent_Declare(gui_implot
    URL https://codeload.github.com/epezent/implot/tar.gz/18c72431f8265e2b0b5378a3a73d8a883b2175ff
    DOWNLOAD_NAME 18c72431f8265e2b0b5378a3a73d8a883b2175ff.tar.gz
    DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/_downloads"
    URL_HASH SHA256=4787C77E6050F3BDC19F39EECF87D5B321BD3096321142B63F8169E1AA8F9B34)
FetchContent_MakeAvailable(gui_glfw gui_imgui gui_implot)
find_package(OpenGL REQUIRED)

add_library(viewer_imgui STATIC
    "${gui_imgui_SOURCE_DIR}/imgui.cpp"
    "${gui_imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${gui_imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${gui_imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${gui_imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp"
    "${gui_imgui_SOURCE_DIR}/backends/imgui_impl_opengl2.cpp")
target_include_directories(viewer_imgui PUBLIC "${gui_imgui_SOURCE_DIR}" "${gui_imgui_SOURCE_DIR}/backends")
target_link_libraries(viewer_imgui PUBLIC glfw OpenGL::GL)

add_library(viewer_implot STATIC "${gui_implot_SOURCE_DIR}/implot.cpp" "${gui_implot_SOURCE_DIR}/implot_items.cpp")
target_include_directories(viewer_implot PUBLIC "${gui_implot_SOURCE_DIR}")
target_link_libraries(viewer_implot PUBLIC viewer_imgui)
