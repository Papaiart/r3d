cmake_minimum_required(VERSION 3.16)

project(R3D
    VERSION 0.2.0
    DESCRIPTION "R3D - a portable C99 software rasterizer with OBJ, Quake .map and IQM loaders"
    LANGUAGES C
)

# R3D builds on its own (libraries, demo, tests) or as a subdirectory of an application,
# e.g. a git submodule: add_subdirectory(r3d), then link r3d::r3d (and r3d::model for the loaders).

option(R3D_BUILD_DEMO "Build r3d_demo, the benchmark scene" ${PROJECT_IS_TOP_LEVEL})
option(R3D_BUILD_TESTS "Build the test programs and register them with CTest" ${PROJECT_IS_TOP_LEVEL})
option(R3D_BUILD_EXAMPLES "Build r3d_showcase, which renders the README pictures" ${PROJECT_IS_TOP_LEVEL})
set(R3D_TEST_IQM "" CACHE FILEPATH
    "Optional real IQM file (mrfixit.iqm from github.com/lsalzman/iqm, demo/) the tests check the IQM conventions against")

function(r3d_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

# The renderer, the particle emitters and the UI: no allocation, no I/O, only libc.
add_library(r3d STATIC r3d.c r3d.h r3d_particles.c r3d_particles.h r3d_ui.c r3d_ui.h r3d_font.h)
add_library(r3d::r3d ALIAS r3d)
target_include_directories(r3d PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(r3d PUBLIC c_std_99)
if(NOT MSVC)
    target_link_libraries(r3d PUBLIC m)
endif()
r3d_warnings(r3d)

# The loaders: OBJ + MTL, Quake .map, IQM with skinning. Allocate through R3D_REALLOC / R3D_FREE.
add_library(r3d_model STATIC
    r3d_model.h
    r3d_model_internal.h
    r3d_model.c
    r3d_obj.c
    r3d_map.c
    r3d_iqm.c
)
add_library(r3d::model ALIAS r3d_model)
target_link_libraries(r3d_model PUBLIC r3d)
r3d_warnings(r3d_model)

if(R3D_BUILD_DEMO)
    add_executable(r3d_demo demo.c)
    target_link_libraries(r3d_demo PRIVATE r3d)
    r3d_warnings(r3d_demo)
endif()

if(R3D_BUILD_EXAMPLES)
    add_executable(r3d_showcase examples/showcase.c)
    target_link_libraries(r3d_showcase PRIVATE r3d_model)
    r3d_warnings(r3d_showcase)
endif()

if(R3D_BUILD_TESTS)
    enable_testing()
    add_executable(r3d_test_models tests/test_models.c)
    target_link_libraries(r3d_test_models PRIVATE r3d_model)
    set(R3D_TEST_OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/test_output)
    file(MAKE_DIRECTORY ${R3D_TEST_OUTPUT})
    add_test(NAME r3d_models
             COMMAND r3d_test_models ${CMAKE_CURRENT_SOURCE_DIR}/tests/assets ${R3D_TEST_OUTPUT} 1000 ${R3D_TEST_IQM})

    add_executable(r3d_test_effects tests/test_effects.c)
    target_link_libraries(r3d_test_effects PRIVATE r3d_model)
    add_test(NAME r3d_effects COMMAND r3d_test_effects ${R3D_TEST_OUTPUT})

    add_executable(r3d_test_lighting tests/test_lighting.c)
    target_link_libraries(r3d_test_lighting PRIVATE r3d_model)
    add_test(NAME r3d_lighting COMMAND r3d_test_lighting ${R3D_TEST_OUTPUT})

    add_executable(r3d_test_mipmaps tests/test_mipmaps.c)
    target_link_libraries(r3d_test_mipmaps PRIVATE r3d)
    add_test(NAME r3d_mipmaps COMMAND r3d_test_mipmaps ${R3D_TEST_OUTPUT})

    add_executable(r3d_test_fog tests/test_fog.c)
    target_link_libraries(r3d_test_fog PRIVATE r3d)
    add_test(NAME r3d_fog COMMAND r3d_test_fog ${R3D_TEST_OUTPUT})

    add_executable(r3d_test_bands tests/test_bands.c)
    target_link_libraries(r3d_test_bands PRIVATE r3d)
    add_test(NAME r3d_bands COMMAND r3d_test_bands ${R3D_TEST_OUTPUT})

    add_executable(r3d_test_lines tests/test_lines.c)
    target_link_libraries(r3d_test_lines PRIVATE r3d)
    add_test(NAME r3d_lines COMMAND r3d_test_lines ${R3D_TEST_OUTPUT})

    add_executable(r3d_test_culling tests/test_culling.c)
    target_link_libraries(r3d_test_culling PRIVATE r3d)
    add_test(NAME r3d_culling COMMAND r3d_test_culling ${R3D_TEST_OUTPUT})

    add_executable(r3d_test_ui tests/test_ui.c)
    target_link_libraries(r3d_test_ui PRIVATE r3d)
    add_test(NAME r3d_ui COMMAND r3d_test_ui ${R3D_TEST_OUTPUT})
endif()
