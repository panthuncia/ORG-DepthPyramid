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
    # Standalone, OpenRenderGraph and ORGModuleServices come from source trees.
    set(ORGDEPTHPYRAMID_OPENRENDERGRAPH_DIR "${CMAKE_CURRENT_LIST_DIR}/external/OpenRenderGraph" CACHE PATH "OpenRenderGraph source tree")
    set(ORGDEPTHPYRAMID_MODULE_SERVICES_DIR "${CMAKE_CURRENT_LIST_DIR}/external/ORGModuleServices" CACHE PATH "ORGModuleServices source tree")
    if(NOT TARGET OpenRenderGraph::OpenRenderGraph)
        add_subdirectory("${ORGDEPTHPYRAMID_OPENRENDERGRAPH_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/OpenRenderGraph")
    endif()
    if(NOT TARGET ORGModuleServices::ORGModuleServices)
        add_subdirectory("${ORGDEPTHPYRAMID_MODULE_SERVICES_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/ORGModuleServices")
    endif()
endif()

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
# Global properties, because hosts call depth_pyramid_stage_module_shaders from their own directories.
set_property(GLOBAL PROPERTY DEPTH_PYRAMID_SHADER_FILES ${DEPTH_PYRAMID_SHADER_FILES})
set_property(GLOBAL PROPERTY DEPTH_PYRAMID_VENDOR_SHADER_FILES ${DEPTH_PYRAMID_VENDOR_SHADER_FILES})

# depth_pyramid_stage_module_shaders(<target> <stage dir>): stages the shaders into <stage dir> before <target> builds.
function(depth_pyramid_stage_module_shaders target stage_dir)
    get_property(DEPTH_PYRAMID_SHADER_FILES GLOBAL PROPERTY DEPTH_PYRAMID_SHADER_FILES)
    get_property(DEPTH_PYRAMID_VENDOR_SHADER_FILES GLOBAL PROPERTY DEPTH_PYRAMID_VENDOR_SHADER_FILES)
    string(MAKE_C_IDENTIFIER "${target}" _id)
    set(_stamp "${CMAKE_CURRENT_BINARY_DIR}/${_id}_DepthPyramidShaders.stamp")
    add_custom_command(
        OUTPUT "${_stamp}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${stage_dir}/FidelityFX"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${DEPTH_PYRAMID_SHADER_FILES} "${stage_dir}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${DEPTH_PYRAMID_VENDOR_SHADER_FILES} "${stage_dir}/FidelityFX"
        COMMAND "${CMAKE_COMMAND}" -E touch "${_stamp}"
        DEPENDS ${DEPTH_PYRAMID_SHADER_FILES} ${DEPTH_PYRAMID_VENDOR_SHADER_FILES}
        COMMENT "Staging the depth pyramid module's shaders for ${target}"
        VERBATIM)
    add_custom_target(${_id}_DepthPyramidShaders DEPENDS "${_stamp}")
    add_dependencies(${target} ${_id}_DepthPyramidShaders)
endfunction()

# The boundary: nothing here includes a host's headers or names a host resource.
add_test(NAME DepthPyramidModuleBoundaryAudit
    COMMAND "${CMAKE_COMMAND}" "-DDEPTH_PYRAMID_MODULE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}" -P "${CMAKE_CURRENT_LIST_DIR}/cmake/DepthPyramidModuleBoundaryAudit.cmake")
