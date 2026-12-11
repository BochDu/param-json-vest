# Portable PJV library. Copy this directory into a project, call
# add_subdirectory(pjv), and link pjv::pjv.

cmake_minimum_required(VERSION 3.16)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(pjv VERSION 0.1.0 LANGUAGES C)
endif()

set(CMAKE_C_EXTENSIONS OFF)

# Options: empty means take the value from pjv_config.h.
foreach(option IN ITEMS PJV_ENABLE_LOCKING PJV_ENABLE_SNAPSHOT_CONVERSION)
    set(${option} "${${option}}" CACHE STRING "${option} (ON, OFF, or empty for pjv_config.h)")
    set_property(CACHE ${option} PROPERTY STRINGS "" ON OFF)
    if(NOT "${${option}}" MATCHES "^(ON|OFF|0|1)?$")
        message(FATAL_ERROR "${option} must be ON, OFF, 0, 1, or empty.")
    endif()
endforeach()

if(NOT DEFINED PJV_MATH_LIBRARY AND NOT MSVC)
    set(PJV_MATH_LIBRARY m)
endif()
set(PJV_MATH_LIBRARY "${PJV_MATH_LIBRARY}" CACHE STRING "Math library to link")

include(CheckCSourceCompiles)
include(CMakePushCheckState)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/pjv_config.h")

function(pjv_resolve_option option macro output)
    if("${${option}}" STREQUAL "")
        cmake_push_check_state(RESET)
        set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
        set(CMAKE_REQUIRED_INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}")
        get_directory_property(definitions COMPILE_DEFINITIONS)
        foreach(definition IN LISTS definitions)
            if(definition MATCHES "^${macro}(=|$)")
                list(APPEND CMAKE_REQUIRED_DEFINITIONS "-D${definition}")
            endif()
        endforeach()
        set(value "")
        foreach(candidate IN ITEMS 0 1)
            unset(match CACHE)
            check_c_source_compiles(
                "#include <pjv_config.h>\ntypedef char check[(${macro} == ${candidate}) ? 1 : -1];"
                match)
            if(match)
                set(value ${candidate})
                break()
            endif()
        endforeach()
        unset(match CACHE)
        cmake_pop_check_state()
        if(value STREQUAL "")
            message(FATAL_ERROR "Cannot compile pjv_config.h with ${macro} set to 0 or 1.")
        endif()
    elseif(${option})
        set(value 1)
    else()
        set(value 0)
    endif()
    set(${output} ${value} PARENT_SCOPE)
endfunction()

pjv_resolve_option(PJV_ENABLE_SNAPSHOT_CONVERSION PJV_HOST_CONVERTER pjv_device_conversion)
pjv_resolve_option(PJV_ENABLE_LOCKING PJV_ENABLE_LOCKING pjv_locking)

# The library target.
add_library(pjv STATIC
    pjv.c
    pjv_codec.c
    pjv_state.c
    pjv_store.c
)
add_library(pjv::pjv ALIAS pjv)

target_compile_features(pjv PUBLIC c_std_11)
target_include_directories(pjv PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(pjv PRIVATE "${PJV_MATH_LIBRARY}")
target_compile_definitions(pjv PUBLIC
    "PJV_ENABLE_LOCKING=${pjv_locking}"
    "PJV_CONFIGURED_HOST_CONVERTER=${pjv_device_conversion}"
)

if(pjv_device_conversion)
    target_sources(pjv PRIVATE
        convert/pjv_snapshot_convert.c
        convert/pjv_codec_json.c
        convert/pjv_yyjson.c
        ../yyjson/yyjson.c
    )
    target_include_directories(pjv
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/convert"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../yyjson"
    )
endif()

# Public helper for a custom allocator header.
function(pjv_use_allocator target header)
    get_filename_component(path "${header}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT EXISTS "${path}" OR IS_DIRECTORY "${path}")
        message(FATAL_ERROR "PJV allocator header not found: ${path}")
    endif()
    target_compile_definitions(${target} PRIVATE "PJV_ALLOCATOR_HEADER=\"${path}\"")
endfunction()

# Resolved options used by the enclosing project's own targets.
if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(pjv_locking ${pjv_locking} PARENT_SCOPE)
    set(pjv_device_conversion ${pjv_device_conversion} PARENT_SCOPE)
endif()
