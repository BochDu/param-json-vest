cmake_minimum_required(VERSION 3.16)
project(param_json_vest VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_EXTENSIONS OFF)

option(PJV_FETCH_PARSON "Use upstream Parson, fetching it if no Parson target exists" OFF)
if(NOT DEFINED PJV_PARSON_TARGET)
    set(PJV_PARSON_TARGET "" CACHE STRING "Existing Parson CMake target to use instead of the private copy")
endif()

set(pjv_parson_target "${PJV_PARSON_TARGET}")
if(PJV_FETCH_PARSON AND pjv_parson_target STREQUAL "")
    if(NOT TARGET parson::parson AND NOT TARGET parson)
        include(FetchContent)
        FetchContent_Declare(parson
            GIT_REPOSITORY https://github.com/kgabis/parson.git
            GIT_TAG ec53fb6528b45811df9db0db22cab96a94a96a11
        )
        FetchContent_MakeAvailable(parson)
    endif()
    if(TARGET parson::parson)
        set(pjv_parson_target parson::parson)
    else()
        set(pjv_parson_target parson)
    endif()
endif()

set(pjv_source_dir "${CMAKE_CURRENT_SOURCE_DIR}")
set(pjv_sources
    "${pjv_source_dir}/pjv.c"
    "${pjv_source_dir}/internal/pjv_state.c"
    "${pjv_source_dir}/internal/pjv_store.c"
)
if(pjv_parson_target STREQUAL "")
    set(pjv_parson_dir "${pjv_source_dir}/third_party/parson_pjv")
    list(APPEND pjv_sources "${pjv_parson_dir}/pjv_parson.c")
elseif(NOT TARGET "${pjv_parson_target}")
    message(FATAL_ERROR "Parson target '${pjv_parson_target}' does not exist. Define it before adding pjv.")
else()
    get_target_property(pjv_parson_source_dir "${pjv_parson_target}" SOURCE_DIR)
endif()

set(PJV_ALLOCATOR_HEADER "${PJV_ALLOCATOR_HEADER}" CACHE FILEPATH "Optional header defining PJV_MALLOC and PJV_FREE")
option(PJV_REQUIRE_RELEASE_READ "Require a release_read callback instead of falling back to free" OFF)
if(NOT DEFINED PJV_MATH_LIBRARY)
    if(MSVC)
        set(PJV_MATH_LIBRARY "")
    else()
        set(PJV_MATH_LIBRARY m)
    endif()
endif()
set(PJV_MATH_LIBRARY "${PJV_MATH_LIBRARY}" CACHE STRING "Math library to link; empty if provided by the C runtime")

function(pjv_link_external_parson target)
    target_link_libraries(${target} PRIVATE "${pjv_parson_target}")
    target_compile_definitions(${target} PRIVATE PJV_USE_EXTERNAL_PARSON=1)
    # Upstream Parson 1.5.4 exports its include directory only on install.
    if(EXISTS "${pjv_parson_source_dir}/parson.h")
        target_include_directories(${target} PRIVATE "${pjv_parson_source_dir}")
    endif()
endfunction()

function(pjv_add_library target)
    add_library(${target} STATIC ${pjv_sources})
    target_compile_features(${target} PUBLIC c_std_11)
    target_include_directories(${target}
        PUBLIC "${pjv_source_dir}"
        PRIVATE "${pjv_source_dir}/internal"
    )
    if(pjv_parson_target STREQUAL "")
        target_include_directories(${target} PRIVATE "${pjv_parson_dir}")
    else()
        pjv_link_external_parson(${target})
    endif()
    if(NOT "${PJV_MATH_LIBRARY}" STREQUAL "")
        target_link_libraries(${target} PUBLIC ${PJV_MATH_LIBRARY})
    endif()
endfunction()

function(pjv_use_allocator target header)
    get_filename_component(header_path "${header}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT EXISTS "${header_path}" OR IS_DIRECTORY "${header_path}")
        message(FATAL_ERROR "PJV allocator header not found: ${header_path}")
    endif()
    target_compile_definitions(${target} PRIVATE "PJV_ALLOCATOR_HEADER=\"${header_path}\"")
endfunction()

pjv_add_library(pjv)
add_library(pjv::pjv ALIAS pjv)
if(PJV_ALLOCATOR_HEADER)
    pjv_use_allocator(pjv "${PJV_ALLOCATOR_HEADER}")
endif()
if(PJV_REQUIRE_RELEASE_READ)
    target_compile_definitions(pjv PRIVATE PJV_REQUIRE_RELEASE_READ=1)
endif()

set(pjv_standalone OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(pjv_standalone ON)
endif()
option(PJV_BUILD_TESTS "Build the parameter library tests" ${pjv_standalone})
option(PJV_BUILD_EXAMPLE "Build the POSIX example with compiled-in defaults" OFF)
option(PJV_BUILD_BENCHMARKS "Build the parameter library benchmarks" OFF)

if(PJV_BUILD_EXAMPLE)
    if(NOT UNIX)
        message(FATAL_ERROR "The example uses POSIX file operations; the core library does not.")
    endif()
    add_executable(pjv_demo
        examples/demo.c
        examples/storage/posix_storage.c
    )
    target_link_libraries(pjv_demo PRIVATE pjv::pjv)
endif()

if(PJV_BUILD_TESTS)
    enable_testing()
endif()
if(PJV_BUILD_TESTS OR PJV_BUILD_BENCHMARKS)
    add_subdirectory(tests)
endif()
