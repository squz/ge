# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# ge::EmbeddedHost for an Android app that keeps its own activity (docs/embedded-host.md).
#
# Unlike android-arm64.cmake, this builds from ge's sources and brings no SDL:
#
#   ge_embedded    static: the host, ge::Pass and the sokol dispatch shim
#   gesokol-gles   shared: sokol's GLES3 backend behind ge_sokol_bind_gles()
#
#   set(GE_ROOT /path/to/ge)
#   include("${GE_ROOT}/cmake/embedded-android.cmake")
#   target_link_libraries(app PRIVATE ge_embedded)
#
# sg_* resolve to the shim; the backend .so stays hidden behind its one export.

if(NOT DEFINED GE_ROOT)
    get_filename_component(GE_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." REALPATH)
endif()

set(GE_SOKOL_DIR    "${GE_ROOT}/vendor/github.com/floooh/sokol")
set(GE_DISPATCH_DIR "${GE_ROOT}/tools/sokol-dispatch/generated")
set(GE_SPDLOG_DIR   "${GE_ROOT}/vendor/github.com/gabime/spdlog/include")
set(GE_SOKOL_SHDC   "${GE_ROOT}/vendor/github.com/floooh/sokol-tools-bin/bin/osx_arm64/sokol-shdc")
# Every backend a shader header carries, as Module.mk and the Android template do.
set(GE_SOKOL_SHDC_LANGS "metal_macos:metal_ios:metal_sim:glsl300es:spirv_vk")

add_library(gesokol-gles SHARED "${GE_ROOT}/src/render/SokolBackendGLES_android.c")
target_include_directories(gesokol-gles PRIVATE "${GE_SOKOL_DIR}" "${GE_DISPATCH_DIR}")
set_target_properties(gesokol-gles PROPERTIES C_VISIBILITY_PRESET hidden)
target_link_libraries(gesokol-gles PRIVATE GLESv3 EGL)

add_library(ge_embedded STATIC
    "${GE_ROOT}/src/EmbeddedHost_android.cpp"
    "${GE_ROOT}/src/Pass.cpp"
    "${GE_DISPATCH_DIR}/ge_sokol_dispatch.c"
)
target_include_directories(ge_embedded
    PUBLIC  "${GE_ROOT}/include" "${GE_SOKOL_DIR}" "${GE_DISPATCH_DIR}" "${GE_SPDLOG_DIR}")
target_compile_features(ge_embedded PUBLIC cxx_std_20)
target_compile_definitions(ge_embedded PUBLIC SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_INFO)
target_link_libraries(ge_embedded PUBLIC gesokol-gles EGL GLESv3 android log)

# ge_embedded_shaders(<target> <out-dir> <shader.glsl>...): sokol-shdc headers for
# a target, as <out-dir>/<name>.h. sokol-shdc is a macOS binary, as everywhere in ge.
function(ge_embedded_shaders target outdir)
    set(headers)
    foreach(glsl IN LISTS ARGN)
        get_filename_component(name "${glsl}" NAME_WE)
        set(out "${outdir}/${name}.h")
        add_custom_command(
            OUTPUT  "${out}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${outdir}"
            COMMAND "${GE_SOKOL_SHDC}" -i "${glsl}" -o "${out}" -l "${GE_SOKOL_SHDC_LANGS}" -f sokol
            DEPENDS "${glsl}" "${GE_SOKOL_SHDC}"
            COMMENT "sokol-shdc ${name}.glsl"
            VERBATIM)
        list(APPEND headers "${out}")
    endforeach()
    add_custom_target(${target}_shaders DEPENDS ${headers})
    add_dependencies(${target} ${target}_shaders)
    target_include_directories(${target} PRIVATE "${outdir}")
endfunction()
