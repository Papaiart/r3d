cmake_minimum_required(VERSION 3.16)

# The figures of the programmer's manual: a separate project that uses the engine from the outside, like the
# Windows demo. build_manual.py configures, builds and runs it, then builds the PDF.
#
#   cmake -S docs/manual -B docs/manual/build
#   cmake --build docs/manual/build --config Release

project(R3D_Manual LANGUAGES C)

set(R3D_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "Folder of the R3D engine (the one with r3d.h)")
add_subdirectory(${R3D_ROOT} r3d) # as a subproject R3D builds only its libraries

add_executable(manual_figures figures.c)
target_link_libraries(manual_figures PRIVATE r3d::model)
target_include_directories(manual_figures PRIVATE ${R3D_ROOT}/support) # r3d_bmp.h
if(MSVC)
    target_compile_options(manual_figures PRIVATE /W4)
    target_compile_definitions(manual_figures PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(manual_figures PRIVATE -Wall -Wextra)
endif()
