# Define the portable C library and its optional in-memory conversion.
set(pjv_src_dir "${CMAKE_CURRENT_LIST_DIR}")
get_filename_component(pjv_root "${pjv_src_dir}/.." ABSOLUTE)
set(pjv_include_dir "${pjv_root}/include")
set(pjv_convert_dir "${pjv_src_dir}/convert")
include("${pjv_src_dir}/pjv-config.cmake")

set(pjv_snapshot_sources
    "${pjv_src_dir}/pjv_state.c"
    "${pjv_src_dir}/pjv_codec.c"
)

function(pjv_add_library target)
    add_library(${target} STATIC
        "${pjv_src_dir}/pjv.c"
        "${pjv_src_dir}/pjv_store.c"
        ${pjv_snapshot_sources}
    )
    target_compile_features(${target} PUBLIC c_std_11)
    target_include_directories(${target} PUBLIC "${pjv_include_dir}" PRIVATE "${pjv_src_dir}")
    target_link_libraries(${target} PRIVATE ${PJV_MATH_LIBRARY})
    target_compile_definitions(${target} PUBLIC "PJV_ENABLE_LOCKING=${pjv_locking}")
endfunction()

function(pjv_add_snapshot_conversion target)
    target_sources(${target} PRIVATE
        "${pjv_convert_dir}/pjv_snapshot_convert.c"
        "${pjv_convert_dir}/pjv_codec_json.c"
        "${pjv_root}/third_party/parson_pjv/pjv_parson.c"
    )
    target_include_directories(${target} PRIVATE "${pjv_root}/third_party/parson_pjv")
endfunction()

function(pjv_configure_device_conversion target)
    target_compile_definitions(${target} PUBLIC "PJV_CONFIGURED_HOST_CONVERTER=${pjv_device_conversion}")
    if(pjv_device_conversion)
        pjv_add_snapshot_conversion(${target})
        target_include_directories(${target} PUBLIC "${pjv_include_dir}/convert")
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
pjv_configure_device_conversion(pjv)
