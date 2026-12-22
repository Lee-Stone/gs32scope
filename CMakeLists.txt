cmake_minimum_required(VERSION 3.16)
set(GS32SCOPE_RELEASE_VERSION "" CACHE STRING "Version for a named release build (V1.0.0)")
set(GS32SCOPE_PROJECT_VERSION "1.0.0")
if(NOT GS32SCOPE_RELEASE_VERSION STREQUAL "")
    if(NOT GS32SCOPE_RELEASE_VERSION MATCHES "^V(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)$")
        message(FATAL_ERROR "GS32SCOPE_RELEASE_VERSION must use the V1.0.0 format")
    endif()
    string(SUBSTRING "${GS32SCOPE_RELEASE_VERSION}" 1 -1 GS32SCOPE_PROJECT_VERSION)
endif()
project(GS32Scope VERSION "${GS32SCOPE_PROJECT_VERSION}" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-finput-charset=UTF-8 -fexec-charset=UTF-8)
endif()
if(WIN32)
    add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX)
endif()
if(WIN32)
    add_compile_options(-Wa,-mbig-obj)
endif()

set(GS32_SOURCES
    src/main.cpp
    src/commons.cpp
    src/CSVStreamer/CSVStreamer.cpp
    src/ConfigHandler/ConfigHandler.cpp
    src/DataHandler/ViewerDataHandler.cpp
    src/FileHandler/NFDFileHandler.cpp
    src/GdbParser/GdbParser.cpp
    src/Gui/Gui.cpp
    src/Gui/GuiAcqusition.cpp
    src/Gui/GuiPlots.cpp
    src/Gui/GuiFeatures.cpp
    src/Gui/GuiHelper.cpp
    src/ImguiPlugins/ImguiPlugins.cpp
    src/MemoryReader/Gs32JtagProbe.cpp
    src/MemoryReader/SerialDebugProbe.cpp
    src/MovingAverage/MovingAverage.cpp
    src/McpServer/McpServer.cpp
    src/Plot/Plot.cpp
    src/PlotHandler/PlotHandler.cpp
    src/Variable/Variable.cpp
    src/VariableHandler/VariableHandler.cpp)

set(IMGUI_SOURCES
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui_demo.cpp
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/backends/imgui_impl_glfw.cpp
    third_party/imgui/backends/imgui_impl_opengl3.cpp
    third_party/imgui/backends/imgui_impl_opengl2.cpp)

set(IMPLOT_SOURCES
    third_party/implot/implot.cpp
    third_party/implot/implot_demo.cpp
    third_party/implot/implot_items.cpp)

set_source_files_properties(${IMPLOT_SOURCES} PROPERTIES COMPILE_FLAGS "-w")

add_subdirectory(third_party/nfd)

# GS32 JTAG transport DLL (FTDI MPSSE + JTAG + RISC-V SBA)
add_library(gs32link_gslink SHARED
    gs32link/drivers/gslink/gslink_driver.cpp
    gs32link/drivers/gslink/riscv_debug.cpp
    gs32link/drivers/gslink/ftdi_jtag.cpp)
target_include_directories(gs32link_gslink PRIVATE gs32link/include gs32link/common)
set_target_properties(gs32link_gslink PROPERTIES
    PREFIX ""
    OUTPUT_NAME "gs32link_gslink"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/drivers"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/drivers")

add_executable(GS32Scope ${GS32_SOURCES} ${IMGUI_SOURCES} ${IMPLOT_SOURCES})
if(NOT GS32SCOPE_RELEASE_VERSION STREQUAL "")
    set_target_properties(GS32Scope PROPERTIES OUTPUT_NAME "GS32Scope ${GS32SCOPE_RELEASE_VERSION}")
endif()
add_dependencies(GS32Scope gs32link_gslink)
if(WIN32)
    set_target_properties(GS32Scope PROPERTIES WIN32_EXECUTABLE TRUE)
endif()
target_compile_definitions(GS32Scope PRIVATE
    GS32SCOPE_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    GS32SCOPE_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    GS32SCOPE_VERSION_REVISION=${PROJECT_VERSION_PATCH})

target_include_directories(GS32Scope PRIVATE
    src
    src/Gui
    src/MemoryReader
    src/Plot
    src/ScrollingBuffer
    src/MovingAverage
    src/Variable
    src/ConfigHandler
    src/ImguiPlugins
    src/FileHandler
    src/PlotHandler
    src/RingBuffer
    src/Statistics
    src/GdbParser
    src/PlotGroupHandler
    src/CSVStreamer
    src/VariableHandler
    src/DataHandler
    src/Trigger
    src/McpServer
    gs32link/include
    third_party/imgui
    third_party/imgui/backends
    third_party/implot
    third_party/GLFW/inc
    third_party/GLFW/inc/GLFW
    third_party/spdlog/inc
    third_party/mINI/src/mini
    third_party/nfd/src/include
    third_party/CLI11/inc
    third_party
    third_party/nlohmann
    third_party/stb)
set_property(TARGET GS32Scope APPEND PROPERTY LINK_DEPENDS
    ${CMAKE_SOURCE_DIR}/gs32link/drivers/GS32Scope/GS32Scope.c
    ${CMAKE_SOURCE_DIR}/gs32link/drivers/GS32Scope/GS32Scope.h
    ${CMAKE_SOURCE_DIR}/gs32link/drivers/GS32Scope/GS32ScopeRecorder.c
    ${CMAKE_SOURCE_DIR}/gs32link/drivers/GS32Scope/GS32ScopeRecorder.h)

if(WIN32)
    target_link_libraries(GS32Scope PRIVATE
        ${CMAKE_SOURCE_DIR}/third_party/GLFW/lib/windows/glfw3.dll
        ${CMAKE_SOURCE_DIR}/third_party/spdlog/lib/windows/libspdlog.dll
        opengl32 ws2_32 winmm nfd -static-libstdc++ -static-libgcc)
    file(WRITE "${CMAKE_BINARY_DIR}/copy_imgui_ini.cmake"
        "if(NOT EXISTS \"\${DST}\")\n  file(COPY_FILE \"\${SRC}\" \"\${DST}\")\nendif()\n")
    add_custom_command(TARGET GS32Scope POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_SOURCE_DIR}/third_party/GLFW/lib/windows/glfw3.dll
            $<TARGET_FILE_DIR:GS32Scope>/glfw3.dll
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_SOURCE_DIR}/third_party/spdlog/lib/windows/libspdlog.dll
            $<TARGET_FILE_DIR:GS32Scope>/libspdlog.dll
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_SOURCE_DIR}/third_party/GDB/windows/gdb.exe
            $<TARGET_FILE_DIR:GS32Scope>/gdb.exe
        COMMAND ${CMAKE_COMMAND}
            -DSRC=${CMAKE_SOURCE_DIR}/imgui.ini
            -DDST=$<TARGET_FILE_DIR:GS32Scope>/imgui.ini
            -P ${CMAKE_BINARY_DIR}/copy_imgui_ini.cmake
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_SOURCE_DIR}/third_party/fonts
            $<TARGET_FILE_DIR:GS32Scope>/fonts
        COMMAND ${CMAKE_COMMAND} -E make_directory
            $<TARGET_FILE_DIR:GS32Scope>/drivers
        COMMAND ${CMAKE_COMMAND} -E remove_directory
            $<TARGET_FILE_DIR:GS32Scope>/drivers/GS32Scope
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_SOURCE_DIR}/gs32link/drivers/GS32Scope
            $<TARGET_FILE_DIR:GS32Scope>/drivers/GS32Scope
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:gs32link_gslink>
            $<TARGET_FILE_DIR:GS32Scope>/drivers/gs32link_gslink.dll)
    # copy MinGW runtime DLLs so the build directory is directly runnable
    get_filename_component(GS32_MINGW_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
    foreach(runtime_dll libwinpthread-1.dll libgcc_s_seh-1.dll libstdc++-6.dll)
        if(EXISTS "${GS32_MINGW_BIN}/${runtime_dll}")
            add_custom_command(TARGET GS32Scope POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${GS32_MINGW_BIN}/${runtime_dll}"
                    $<TARGET_FILE_DIR:GS32Scope>/${runtime_dll}
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${GS32_MINGW_BIN}/${runtime_dll}"
                    $<TARGET_FILE_DIR:GS32Scope>/drivers/${runtime_dll})
        endif()
    endforeach()
endif()
