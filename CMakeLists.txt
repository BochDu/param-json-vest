# Build the portable library first, then any requested developer targets.
cmake_minimum_required(VERSION 3.16)

string(COMPARE EQUAL "${CMAKE_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" pjv_standalone)
if(pjv_standalone)
    project(param_json_vest VERSION 0.1.0 LANGUAGES C)
endif()

set(CMAKE_C_EXTENSIONS OFF)
set(pjv_binary_dir "${CMAKE_CURRENT_BINARY_DIR}")

set(pjv_native_standalone OFF)
if(pjv_standalone AND NOT CMAKE_CROSSCOMPILING)
    set(pjv_native_standalone ON)
endif()
option(PJV_BUILD_TESTS "Build the parameter library tests" ${pjv_native_standalone})
option(PJV_BUILD_EXAMPLE "Build the parameter library example" OFF)
option(PJV_BUILD_BENCHMARKS "Build the parameter library benchmarks" OFF)
option(PJV_BUILD_CONVERTER "Build the native pjv_convert command-line tool" ${pjv_native_standalone})
if(PJV_BUILD_CONVERTER AND CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "Build pjv_convert separately with a native host toolchain.")
endif()

get_filename_component(pjv_root "${CMAKE_CURRENT_SOURCE_DIR}" ABSOLUTE)
add_subdirectory(pjv)

# Helpers for this repository's own tests and tools; not part of the vendored pjv/ library.
set(pjv_include_dir "${pjv_root}/pjv")
set(pjv_convert_dir "${pjv_include_dir}/convert")
set(pjv_snapshot_sources "${pjv_include_dir}/pjv_state.c" "${pjv_include_dir}/pjv_codec.c")

function(pjv_add_library target)
    add_library(${target} STATIC
        "${pjv_include_dir}/pjv.c"
        "${pjv_include_dir}/pjv_store.c"
        ${pjv_snapshot_sources}
    )
    target_compile_features(${target} PUBLIC c_std_11)
    target_include_directories(${target} PUBLIC "${pjv_include_dir}")
    target_link_libraries(${target} PRIVATE ${PJV_MATH_LIBRARY})
    target_compile_definitions(${target} PUBLIC "PJV_ENABLE_LOCKING=${pjv_locking}")
endfunction()

function(pjv_add_snapshot_conversion target)
    target_sources(${target} PRIVATE
        "${pjv_convert_dir}/pjv_snapshot_convert.c"
        "${pjv_convert_dir}/pjv_codec_json.c"
        "${pjv_convert_dir}/pjv_yyjson.c"
        "${pjv_root}/yyjson/yyjson.c"
    )
    target_include_directories(${target} PRIVATE "${pjv_root}/yyjson")
endfunction()

function(pjv_configure_device_conversion target)
    target_compile_definitions(${target} PUBLIC "PJV_CONFIGURED_HOST_CONVERTER=${pjv_device_conversion}")
    if(pjv_device_conversion)
        pjv_add_snapshot_conversion(${target})
        target_include_directories(${target} PUBLIC "${pjv_convert_dir}")
    endif()
endfunction()

if(PJV_BUILD_EXAMPLE)
    add_subdirectory(examples)
endif()
if(PJV_BUILD_CONVERTER)
    add_subdirectory(pjv_tool/snapshot)
endif()
if(PJV_BUILD_TESTS)
    enable_testing()
endif()
if(PJV_BUILD_TESTS OR PJV_BUILD_BENCHMARKS)
    add_subdirectory(tests)
endif()
