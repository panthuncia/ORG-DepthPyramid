# ORGDepthPyramid: a hierarchical depth pyramid (Hi-Z) for OpenRenderGraph hosts. It builds as a subdirectory of a host
# (BasicRenderer adds it) or on its own.
#
# Target ORGDepthPyramid::DepthPyramid: depthpyramid::MakePass / MakeExtension (ORGDepthPyramid/DepthPyramid.h) reduce a host's
# linear depth textures in place with AMD's single-pass downsampler. Its C++ includes OpenRenderGraph, ORGModuleServices and its
# own headers; its shaders include each other, the vendored SPD headers and the module ABI (ORGModuleServices/). What it asks of
# the host comes through depthpyramid::Options: a module host (pipelines) and the textures to reduce each frame.
cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ORGDepthPyramid LANGUAGES C CXX)
    enable_testing()
endif()

# OpenRenderGraph and ORGModuleServices: the host's targets, or the source trees ORG_OPENRENDERGRAPH_DIR and ORG_MODULE_SERVICES_DIR
# name (the same two variables for every ORG module).
if(NOT TARGET ORGModuleServices::ORGModuleServices)
    set(ORG_MODULE_SERVICES_DIR "" CACHE PATH "ORGModuleServices source tree")
    if(NOT EXISTS "${ORG_MODULE_SERVICES_DIR}/cmake/OrgModule.cmake")
        message(FATAL_ERROR "ORGDepthPyramid needs ORGModuleServices, and there is no target ORGModuleServices::ORGModuleServices. Either add "
            "OpenRenderGraph and ORGModuleServices to the build before ORGDepthPyramid, or set ORG_MODULE_SERVICES_DIR to its source tree "
            "(https://github.com/panthuncia/ORGModuleServices); it is \"${ORG_MODULE_SERVICES_DIR}\".")
    endif()
    set(ORG_MODULE_SERVICES_CMAKE_DIR "${ORG_MODULE_SERVICES_DIR}/cmake")
endif()
include("${ORG_MODULE_SERVICES_CMAKE_DIR}/OrgModule.cmake")
org_module_dependencies(ORGDepthPyramid)

add_library(ORGDepthPyramid STATIC
    include/ORGDepthPyramid/DepthPyramid.h
    src/DepthPyramid.cpp
    src/DepthPyramidPlan.h)
add_library(ORGDepthPyramid::DepthPyramid ALIAS ORGDepthPyramid)
set_target_properties(ORGDepthPyramid PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
target_include_directories(ORGDepthPyramid PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(ORGDepthPyramid PUBLIC OpenRenderGraph::OpenRenderGraph ORGModuleServices::ORGModuleServices)
if(MSVC)
    target_compile_options(ORGDepthPyramid PRIVATE /Zc:preprocessor /EHsc)
endif()

# The shaders. A host compiles them at run time from the folder depth_pyramid_stage_module_shaders stages them into,
# registered as the "DepthPyramidShaders/" include prefix:
#   <dir>/             DepthPyramid.hlsl (pipelines name it DepthPyramidShaders/DepthPyramid.hlsl)
#   <dir>/FidelityFX/  the vendored AMD SPD headers (ffx_a.h, ffx_spd.h; MIT)
set(DEPTH_PYRAMID_SHADER_FILES "${CMAKE_CURRENT_LIST_DIR}/shaders/DepthPyramid.hlsl")
set(DEPTH_PYRAMID_VENDOR_SHADER_FILES
    "${CMAKE_CURRENT_LIST_DIR}/shaders/FidelityFX/ffx_a.h"
    "${CMAKE_CURRENT_LIST_DIR}/shaders/FidelityFX/ffx_spd.h")
target_sources(ORGDepthPyramid PRIVATE ${DEPTH_PYRAMID_SHADER_FILES} ${DEPTH_PYRAMID_VENDOR_SHADER_FILES})
set_source_files_properties(${DEPTH_PYRAMID_SHADER_FILES} ${DEPTH_PYRAMID_VENDOR_SHADER_FILES} PROPERTIES HEADER_FILE_ONLY ON)
org_module_shader_files(DepthPyramid "" ${DEPTH_PYRAMID_SHADER_FILES})
org_module_shader_files(DepthPyramid "FidelityFX" ${DEPTH_PYRAMID_VENDOR_SHADER_FILES})

# depth_pyramid_stage_module_shaders(<target> <stage dir>): stages the shaders into <stage dir> before <target> builds.
function(depth_pyramid_stage_module_shaders target stage_dir)
    org_module_stage_shaders(DepthPyramid "${target}" "${stage_dir}")
endfunction()

# The boundary: nothing here includes a host's or another module's headers, or names a host resource.
org_module_switch(ORGDEPTHPYRAMID_BUILD_TESTS "Build ORGDepthPyramid's tests")
if(ORGDEPTHPYRAMID_BUILD_TESTS)
    org_module_boundary_audit(DepthPyramidModuleBoundaryAudit INCLUDE_PREFIX ORGDepthPyramid/ SHADER_PREFIXES DepthPyramidShaders/ ORGModuleServices/ EXCLUDE "/shaders/FidelityFX/")
endif()
