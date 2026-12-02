cmake_minimum_required(VERSION 3.16)

# R3D Windows demo: a separate project that uses the engine from the outside, the way an application would.
#
#   cmake -S win32_demo -B win32_demo/build
#   cmake --build win32_demo/build --config Release
#   win32_demo/build/Release/r3d_win32_demo.exe
#
# R3D_ROOT points at the engine; by default the folder above this one.

project(R3D_Win32Demo LANGUAGES C)

if(NOT WIN32)
    message(FATAL_ERROR "The R3D Windows demo needs Windows (Win32 + GDI).")
endif()

set(R3D_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "Folder of the R3D engine (the one with r3d.h)")
add_subdirectory(${R3D_ROOT} r3d) # as a subproject R3D builds only its libraries

add_executable(r3d_win32_demo WIN32 main.c)
target_link_libraries(r3d_win32_demo PRIVATE r3d::model user32 gdi32 dwmapi)
target_include_directories(r3d_win32_demo PRIVATE ${R3D_ROOT}/support) # r3d_bmp.h for screenshots
if(MSVC)
    target_compile_options(r3d_win32_demo PRIVATE /W4)
    target_compile_definitions(r3d_win32_demo PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(r3d_win32_demo PRIVATE -Wall -Wextra)
endif()

# The level and the model come from the engine's own example assets, copied next to the exe.
add_custom_command(TARGET r3d_win32_demo POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:r3d_win32_demo>/assets
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${R3D_ROOT}/examples/assets/showcase.map
            ${R3D_ROOT}/tests/assets/suzanne.obj
            $<TARGET_FILE_DIR:r3d_win32_demo>/assets
)
