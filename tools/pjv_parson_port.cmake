if(CMAKE_SCRIPT_MODE_FILE)
    cmake_minimum_required(VERSION 3.16)
endif()

function(pjv_parson_replace before after)
    string(FIND "${code}" "${before}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "Parson port: expected '${before}' in the vendored source; review the port.")
    endif()
    string(REPLACE "${before}" "${after}" code "${code}")
    set(code "${code}" PARENT_SCOPE)
endfunction()

function(pjv_parson_read output path expected)
    file(READ "${path}" text)
    string(REPLACE "\r\n" "\n" text "${text}")
    string(SHA256 digest "${text}")
    if(NOT digest STREQUAL expected)
        message(FATAL_ERROR "Parson port: '${path}' differs from the pinned upstream; review the port.")
    endif()
    set(${output} "${text}" PARENT_SCOPE)
endfunction()

function(pjv_parson_write output text)
    string(REGEX REPLACE "[ \t]+\n" "\n" text "${text}")
    if(EXISTS "${output}")
        file(READ "${output}" previous)
        if(previous STREQUAL text)
            return()
        endif()
    endif()
    file(WRITE "${output}" "${text}")
endfunction()

function(pjv_prepare_parson upstream output)
    pjv_parson_read(code "${upstream}/parson.c" a61370722e98609342278591c755a1632bf52281b0a054f2ef8a550ef456e799)
    pjv_parson_read(header "${upstream}/parson.h" 1909de7cdfa3b4383f2779ea6677b48a8a916ef975ca20c303ec5943459bb0f8)

    # The pinned header declares the public functions one per line.
    string(REGEX MATCHALL "\n[A-Za-z_][A-Za-z0-9_ \t*]*[ \t*]json_[a-z0-9_]+[ \t]*\\(" declarations "${header}")
    list(LENGTH declarations function_count)
    if(NOT function_count EQUAL 103)
        message(FATAL_ERROR "Parson port: expected 103 API declarations, found ${function_count}.")
    endif()
    set(renames "")
    foreach(declaration IN LISTS declarations)
        string(REGEX MATCH "json_([a-z0-9_]+)[ \t]*\\(" name "${declaration}")
        string(APPEND renames "#define json_${CMAKE_MATCH_1} pjv_parson_${CMAKE_MATCH_1}\n")
    endforeach()

    pjv_parson_replace([=[#include "parson.h"]=]
        "#include \"pjv_parson.h\"\n#include \"pjv_mem.h\"\n\n#include <stdint.h>")
    pjv_parson_replace("static JSON_Malloc_Function parson_malloc = malloc;" "#define parson_malloc pjv_mem_alloc")
    pjv_parson_replace("static JSON_Free_Function parson_free = free;" "#define parson_free pjv_mem_free")
    pjv_parson_replace("static char * read_file(const char *filename);\n" "")
    pjv_parson_replace("    unsigned int cp = 0;" "    uint32_t cp = 0;")

    foreach(signature IN ITEMS
            "static char \\* read_file"
            "JSON_Value \\* json_parse_file"
            "JSON_Value \\* json_parse_file_with_comments"
            "JSON_Status json_serialize_to_file"
            "JSON_Status json_serialize_to_file_pretty"
            "void json_set_allocation_functions")
        string(REGEX MATCH "\n${signature}\\([^\n]*\\) \\{\n([ \t][^\n]*\n|\n)*\\}\n" definition "${code}")
        if(definition STREQUAL "")
            message(FATAL_ERROR "Parson port: expected a definition for '${signature}'; review the port.")
        endif()
        string(REPLACE "${definition}" "\n" code "${code}")
    endforeach()

    pjv_parson_write("${output}/pjv_parson.c" "${code}")
    pjv_parson_write("${output}/pjv_parson.h"
        "#ifndef PJV_PARSON_H\n#define PJV_PARSON_H\n\n${renames}\n${header}\n#endif\n")
endfunction()

if(CMAKE_SCRIPT_MODE_FILE)
    if(NOT PJV_PARSON_OUTPUT_DIR)
        message(FATAL_ERROR "Set PJV_PARSON_OUTPUT_DIR to the output directory.")
    endif()
    pjv_prepare_parson("${CMAKE_CURRENT_LIST_DIR}/../third_party/parson" "${PJV_PARSON_OUTPUT_DIR}")
endif()
