cmake_minimum_required(VERSION 3.16)

set(vendored_dir "${CMAKE_CURRENT_LIST_DIR}/../../third_party/parson_pjv")
string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef suffix)
set(output_dir "${CMAKE_CURRENT_BINARY_DIR}/parson-port-${suffix}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" "-DPJV_PARSON_OUTPUT_DIR=${output_dir}" -P "${vendored_dir}/pjv_parson_port.cmake"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr
)
if(NOT "${result}" STREQUAL "0")
    file(REMOVE_RECURSE "${output_dir}")
    message(FATAL_ERROR "Parson port failed (${result}):\n${stdout}${stderr}")
endif()

set(mismatches "")
foreach(name IN ITEMS pjv_parson.c pjv_parson.h)
    if(NOT EXISTS "${output_dir}/${name}")
        list(APPEND mismatches "${name} (not generated)")
        continue()
    endif()
    file(READ "${output_dir}/${name}" generated)
    file(READ "${vendored_dir}/${name}" vendored)
    string(REPLACE "\r\n" "\n" generated "${generated}")
    string(REPLACE "\r\n" "\n" vendored "${vendored}")
    if(NOT generated STREQUAL vendored)
        list(APPEND mismatches "${name}")
    endif()
endforeach()
file(REMOVE_RECURSE "${output_dir}")
if(mismatches)
    message(FATAL_ERROR "Regenerated Parson differs from the vendored copy: ${mismatches}")
endif()
