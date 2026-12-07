cmake_minimum_required(VERSION 3.16)
project(param_json_vest VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_EXTENSIONS OFF)

string(COMPARE EQUAL "${CMAKE_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" pjv_standalone)
option(PJV_BUILD_TESTS "Build the parameter library tests" ${pjv_standalone})
option(PJV_BUILD_EXAMPLE "Build the POSIX example with compiled-in defaults" OFF)
option(PJV_BUILD_BENCHMARKS "Build the parameter library benchmarks" OFF)

set(pjv_default_math_library "${PJV_MATH_LIBRARY}")
if(NOT DEFINED PJV_MATH_LIBRARY AND NOT MSVC)
    set(pjv_default_math_library m)
endif()
set(PJV_MATH_LIBRARY "${pjv_default_math_library}" CACHE STRING "Math library to link; empty if provided by the C runtime")

set(pjv_snapshot_sources
    "${PROJECT_SOURCE_DIR}/src/pjv_state.c"
    "${PROJECT_SOURCE_DIR}/src/pjv_codec.c"
)

function(pjv_add_library target)
    add_library(${target} STATIC
        "${PROJECT_SOURCE_DIR}/src/pjv.c"
        "${PROJECT_SOURCE_DIR}/src/pjv_store.c"
        ${pjv_snapshot_sources}
    )
    target_compile_features(${target} PUBLIC c_std_11)
    target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/include")
    target_link_libraries(${target} PUBLIC ${PJV_MATH_LIBRARY})
    if(CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$" AND NOT MSVC)
        target_compile_options(${target} PRIVATE -Os -ffunction-sections -fdata-sections)
    endif()
endfunction()

function(pjv_use_allocator target header)
    get_filename_component(header_path "${header}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT EXISTS "${header_path}" OR IS_DIRECTORY "${header_path}")
        message(FATAL_ERROR "PJV allocator header not found: ${header_path}")
    endif()
    target_compile_definitions(${target} PRIVATE "PJV_ALLOCATOR_HEADER=\"${header_path}\"")
endfunction()

set(pjv_config_header "${PROJECT_SOURCE_DIR}/include/pjv_config.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${pjv_config_header}")
include(CheckCSourceCompiles)
include(CMakePushCheckState)

function(pjv_check_device_conversion)
    cmake_push_check_state(RESET)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    set(CMAKE_REQUIRED_INCLUDES "${PROJECT_SOURCE_DIR}/include")
    set(CMAKE_REQUIRED_QUIET TRUE)
    foreach(value 0 1)
        unset(pjv_converter_matches CACHE)
        check_c_source_compiles("#include <pjv_config.h>
            typedef char pjv_check[(PJV_HOST_CONVERTER == ${value}) ? 1 : -1];"
            pjv_converter_matches)
        if(pjv_converter_matches)
            set(pjv_device_conversion ${value} PARENT_SCOPE)
            unset(pjv_converter_matches CACHE)
            cmake_pop_check_state()
            return()
        endif()
    endforeach()
    unset(pjv_converter_matches CACHE)
    cmake_pop_check_state()
    message(FATAL_ERROR "Cannot compile pjv_config.h with PJV_HOST_CONVERTER set to 0 or 1.")
endfunction()

pjv_check_device_conversion()

function(pjv_add_snapshot_conversion target)
    target_sources(${target} PRIVATE
        "${PROJECT_SOURCE_DIR}/src/convert/pjv_snapshot_convert.c"
        "${PROJECT_SOURCE_DIR}/src/convert/pjv_codec_json.c"
        "${PROJECT_SOURCE_DIR}/third_party/parson_pjv/pjv_parson.c"
    )
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/third_party/parson_pjv")
endfunction()

function(pjv_configure_device_conversion target)
    target_compile_definitions(${target} PUBLIC "PJV_CONFIGURED_HOST_CONVERTER=${pjv_device_conversion}")
    if(pjv_device_conversion)
        pjv_add_snapshot_conversion(${target})
        target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/src/convert")
    endif()
endfunction()

pjv_add_library(pjv)
add_library(pjv::pjv ALIAS pjv)
pjv_configure_device_conversion(pjv)

if(NOT CMAKE_CROSSCOMPILING)
    add_executable(pjv_convert tools/pjv_convert.c ${pjv_snapshot_sources})
    if(NOT PJV_BUILD_TESTS)
        set_property(TARGET pjv_convert PROPERTY EXCLUDE_FROM_ALL TRUE)
    endif()
    pjv_add_snapshot_conversion(pjv_convert)
    target_compile_features(pjv_convert PRIVATE c_std_11)
    target_compile_definitions(pjv_convert PRIVATE PJV_BUILD_HOST_TOOL=1)
    target_include_directories(pjv_convert PRIVATE include src/convert)
    target_link_libraries(pjv_convert PRIVATE ${PJV_MATH_LIBRARY})
    if(MINGW)
        target_link_options(pjv_convert PRIVATE -municode)
    endif()
endif()

if(UNIX AND (PJV_BUILD_EXAMPLE OR PJV_BUILD_TESTS))
    add_library(pjv_posix_storage STATIC examples/storage/posix_storage.c)
    target_include_directories(pjv_posix_storage PUBLIC examples/storage)
    target_link_libraries(pjv_posix_storage PUBLIC pjv::pjv)
    if(PJV_BUILD_EXAMPLE)
        add_executable(pjv_demo examples/demo.c)
        target_link_libraries(pjv_demo PRIVATE pjv_posix_storage)
    endif()
elseif(PJV_BUILD_EXAMPLE)
    message(FATAL_ERROR "The example uses POSIX file operations; the core library does not.")
endif()

if(PJV_BUILD_TESTS)
    enable_testing()
endif()
if(PJV_BUILD_TESTS OR PJV_BUILD_BENCHMARKS)
    add_subdirectory(tests)
endif()
