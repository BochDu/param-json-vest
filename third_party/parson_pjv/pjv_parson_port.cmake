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
        "#include \"pjv_parson.h\"\n#include \"pjv_mem.h\"\n\n#include <inttypes.h>\n#include <limits.h>")
    pjv_parson_replace("static JSON_Malloc_Function parson_malloc = malloc;" "#define parson_malloc pjv_mem_alloc")
    pjv_parson_replace("static JSON_Free_Function parson_free = free;" "#define parson_free pjv_mem_free")
    pjv_parson_replace("static char * read_file(const char *filename);\n" "")
    pjv_parson_replace("    unsigned int cp = 0;" "    uint32_t cp = 0;")
    pjv_parson_replace([=[        cp = ((((lead - 0xD800) & 0x3FF) << 10) | ((trail - 0xDC00) & 0x3FF)) + 0x010000;
        processed_ptr[0] = (((cp >> 18) & 0x07) | 0xF0); /* 11110xxx */
        processed_ptr[1] = (((cp >> 12) & 0x3F) | 0x80); /* 10xxxxxx */
        processed_ptr[2] = (((cp >> 6)  & 0x3F) | 0x80); /* 10xxxxxx */
        processed_ptr[3] = (((cp)       & 0x3F) | 0x80); /* 10xxxxxx */]=]
    [=[        const uint32_t scalar = (((uint32_t)lead - 0xD800u) << 10) + (trail - 0xDC00u) + UINT32_C(0x10000);
        processed_ptr[0] = (((scalar >> 18) & 0x07) | 0xF0); /* 11110xxx */
        processed_ptr[1] = (((scalar >> 12) & 0x3F) | 0x80); /* 10xxxxxx */
        processed_ptr[2] = (((scalar >> 6)  & 0x3F) | 0x80); /* 10xxxxxx */
        processed_ptr[3] = (((scalar)       & 0x3F) | 0x80); /* 10xxxxxx */]=])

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

    # Private additions: pass parse status on the stack, and allow the codec to
    # select exact unsigned numbers by the decoded member name and object depth.
    string(REPLACE "#include <stddef.h>" "#include <stdint.h>\n#include <stddef.h>" header "${header}")
    string(REPLACE "typedef int JSON_Status;" [=[typedef int JSON_Status;

typedef enum {
    PJVParsonInvalidNumber,
    PJVParsonDouble,
    PJVParsonUInt32
} pjv_parson_number_kind;
/* start/end delimit a valid JSON number. depth is 1 for root object members. */
typedef pjv_parson_number_kind (*pjv_parson_number_reader)(size_t depth, const char *key,
                                                          const char *start, const char *end,
                                                          uint32_t *out);
JSON_Value *pjv_parson_parse_string_ex(const char *string, pjv_parson_number_reader read_number,
                                      int *out_of_memory);
int pjv_parson_value_get_uint32(const JSON_Value *value, uint32_t *out);
JSON_Status pjv_parson_object_set_uint32(JSON_Object *object, const char *name, uint32_t number);
]=] header "${header}")
    pjv_parson_replace("    double       number;" "    double       number;\n    uint32_t     uint32_number;")
    pjv_parson_replace("/* Various */\nstatic void   remove_comments" [=[/* Private storage tag and parser-only failure status. */
enum { PJVParsonUInt32Tag = JSONBoolean + 1, PJVParsonAllocationFailure = -2 };

typedef struct {
    pjv_parson_number_reader read_number;
    int out_of_memory;
} JSON_Parse_Context;

static JSON_Value * json_value_init_uint32(uint32_t number);

/* Various */
static void   remove_comments]=])
    # Propagate object growth's allocation failure separately from duplicate names.
    pjv_parson_replace("    parson_free(object->hashes);\n    return JSONFailure;"
                       "    parson_free(object->hashes);\n    return PJVParsonAllocationFailure;")
    pjv_parson_replace("    JSON_Status res = json_object_init(&new_object, new_capacity);\n    if (res != JSONSuccess) {\n        return JSONFailure;"
                       "    JSON_Status res = json_object_init(&new_object, new_capacity);\n    if (res != JSONSuccess) {\n        return res;")
    pjv_parson_replace("        res = json_object_grow_and_rehash(object);\n        if (res != JSONSuccess) {\n            return JSONFailure;"
                       "        res = json_object_grow_and_rehash(object);\n        if (res != JSONSuccess) {\n            return res;")
    pjv_parson_replace("    if (new_items == NULL) {\n        return JSONFailure;"
                       "    if (new_items == NULL) {\n        return PJVParsonAllocationFailure;")
    pjv_parson_replace("        if (json_array_resize(array, new_capacity) != JSONSuccess) {\n            return JSONFailure;"
                       "        JSON_Status res = json_array_resize(array, new_capacity);\n        if (res != JSONSuccess) {\n            return res;")

    foreach(function IN ITEMS parse_object_value parse_array_value)
        pjv_parson_replace("${function}(const char **string, size_t nesting)"
                           "${function}(const char **string, size_t nesting, JSON_Parse_Context *context)")
        pjv_parson_replace("${function}(string, nesting + 1)" "${function}(string, nesting + 1, context)")
    endforeach()
    foreach(function IN ITEMS parse_string_value parse_boolean_value parse_null_value)
        pjv_parson_replace("${function}(const char **string)"
                           "${function}(const char **string, JSON_Parse_Context *context)")
        pjv_parson_replace("${function}(string)" "${function}(string, context)")
    endforeach()
    pjv_parson_replace("parse_value(const char **string, size_t nesting)"
                       "parse_value(const char **string, size_t nesting, const char *key, JSON_Parse_Context *context)")
    pjv_parson_replace("parse_number_value(const char **string)"
                       "parse_number_value(const char **string, size_t nesting, const char *key, JSON_Parse_Context *context)")
    pjv_parson_replace("parse_number_value(string)" "parse_number_value(string, nesting, key, context)")
    pjv_parson_replace("new_value = parse_value(string, nesting);" "new_value = parse_value(string, nesting, new_key, context);")
    pjv_parson_replace("new_array_value = parse_value(string, nesting);" "new_array_value = parse_value(string, nesting, NULL, context);")
    pjv_parson_replace("process_string(const char *input, size_t input_len, size_t *output_len)"
                       "process_string(const char *input, size_t input_len, size_t *output_len, JSON_Parse_Context *context)")
    pjv_parson_replace("get_quoted_string(const char **string, size_t *output_string_len)"
                       "get_quoted_string(const char **string, size_t *output_string_len, JSON_Parse_Context *context)")
    pjv_parson_replace("input_string_len, output_string_len);" "input_string_len, output_string_len, context);")
    pjv_parson_replace("get_quoted_string(string, &key_len)" "get_quoted_string(string, &key_len, context)")
    pjv_parson_replace("get_quoted_string(string, &new_string_len)" "get_quoted_string(string, &new_string_len, context)")
    foreach(buffer IN ITEMS output resized_output)
        pjv_parson_replace("    if (${buffer} == NULL) {\n        goto error;"
                           "    if (${buffer} == NULL) {\n        context->out_of_memory = 1;\n        goto error;")
    endforeach()
    pjv_parson_replace("/* Return processed contents of a string between quotes" [=[/* Use only after a constructor's arguments have been validated. */
static JSON_Value * parse_result(JSON_Value *value, JSON_Parse_Context *context) {
    if (!value) {
        context->out_of_memory = 1;
    }
    return value;
}

/* Return processed contents of a string between quotes]=])
    foreach(type IN ITEMS object array)
        pjv_parson_replace("    output_value = json_value_init_${type}();"
                           "    output_value = parse_result(json_value_init_${type}(), context);")
    endforeach()
    pjv_parson_replace("    value = json_value_init_string_no_copy(new_string, new_string_len);"
                       "    value = parse_result(json_value_init_string_no_copy(new_string, new_string_len), context);")
    foreach(call IN ITEMS "json_value_init_boolean(1)" "json_value_init_boolean(0)")
        pjv_parson_replace("        return ${call};" "        return parse_result(${call}, context);")
    endforeach()
    pjv_parson_replace("        *string += token_size;\n        return json_value_init_null();"
                       "        *string += token_size;\n        return parse_result(json_value_init_null(), context);")
    pjv_parson_replace("        status = json_object_add(output_object, new_key, new_value);\n        if (status != JSONSuccess) {"
                       "        status = json_object_add(output_object, new_key, new_value);\n        if (status != JSONSuccess) {\n            context->out_of_memory = status == PJVParsonAllocationFailure;")
    pjv_parson_replace("        if (json_array_add(output_array, new_array_value) != JSONSuccess) {"
                       "        JSON_Status status = json_array_add(output_array, new_array_value);\n        if (status != JSONSuccess) {\n            context->out_of_memory = status == PJVParsonAllocationFailure;")
    pjv_parson_replace([=[    if (**string != ']' || /* Trim array after parsing is over */
        json_array_resize(output_array, json_array_get_count(output_array)) != JSONSuccess) {
            json_value_free(output_value);
            return NULL;
    }]=] [=[    /* Trim array after parsing is over. */
    JSON_Status status = **string == ']'
        ? json_array_resize(output_array, json_array_get_count(output_array))
        : JSONFailure;
    if (status != JSONSuccess) {
        context->out_of_memory = status == PJVParsonAllocationFailure;
        json_value_free(output_value);
        return NULL;
    }]=])
    pjv_parson_replace("JSON_Value * json_parse_string(const char *string) {" [=[JSON_Value * json_parse_string(const char *string) {
    return pjv_parson_parse_string_ex(string, NULL, NULL);
}

JSON_Value *pjv_parson_parse_string_ex(const char *string, pjv_parson_number_reader read_number,
                                      int *out_of_memory) {
    JSON_Parse_Context context = { read_number, 0 };
    JSON_Value *value;
    if (out_of_memory) {
        *out_of_memory = 0;
    }]=])
    pjv_parson_replace("    return parse_value((const char**)&string, 0);"
                       "    value = parse_value(&string, 0, NULL, &context);\n    if (out_of_memory) {\n        *out_of_memory = context.out_of_memory;\n    }\n    return value;")
    pjv_parson_replace("    char *string_mutable_copy = NULL, *string_mutable_copy_ptr = NULL;"
                       "    char *string_mutable_copy = NULL;\n    const char *string_mutable_copy_ptr;\n    JSON_Parse_Context context = { NULL, 0 };")
    pjv_parson_replace("    result = parse_value((const char**)&string_mutable_copy_ptr, 0);"
                       "    result = parse_value(&string_mutable_copy_ptr, 0, NULL, &context);")

    # Validate the token independently of strtod: metadata uses only decimal
    # digits, while all other numbers still use the upstream double conversion.
    pjv_parson_replace("static parson_bool_t is_decimal(const char *string, size_t length);\n" "")
    pjv_parson_replace([=[static parson_bool_t is_decimal(const char *string, size_t length) {
    if (length > 1 && string[0] == '0' && string[1] != '.') {
        return PARSON_FALSE;
    }
    if (length > 2 && !strncmp(string, "-0", 2) && string[2] != '.') {
        return PARSON_FALSE;
    }
    while (length--) {
        if (strchr("xX", string[length])) {
            return PARSON_FALSE;
        }
    }
    return PARSON_TRUE;
}]=] [=[static parson_bool_t json_digit(char c) {
    return c >= '0' && c <= '9';
}

static const char * json_number_end(const char *p) {
    p += *p == '-';
    if (*p == '0') {
        if (json_digit(*++p)) {
            return NULL;
        }
    } else {
        if (!json_digit(*p)) {
            return NULL;
        }
        do { ++p; } while (json_digit(*p));
    }
    if (*p == '.') {
        if (!json_digit(*++p)) {
            return NULL;
        }
        do { ++p; } while (json_digit(*p));
    }
    if (*p == 'e' || *p == 'E') {
        ++p;
        p += *p == '+' || *p == '-';
        if (!json_digit(*p)) {
            return NULL;
        }
        do { ++p; } while (json_digit(*p));
    }
    return p;
}]=])
    pjv_parson_replace([=[    char *end;
    double number = 0;
    errno = 0;
    number = strtod(*string, &end);
    if (errno == ERANGE && (number <= -HUGE_VAL || number >= HUGE_VAL)) {
        return NULL;
    }
    if ((errno && errno != ERANGE) || !is_decimal(*string, end - *string)) {
        return NULL;
    }
    *string = end;
    return json_value_init_number(number);]=] [=[    const char *start = *string;
    const char *end = json_number_end(start);
    char *double_end;
    double number;
    if (!end) {
        return NULL;
    }
    if (context->read_number) {
        uint32_t exact;
        pjv_parson_number_kind kind = context->read_number(nesting, key, start, end, &exact);
        if (kind == PJVParsonInvalidNumber) {
            return NULL;
        }
        if (kind == PJVParsonUInt32) {
            *string = end;
            return parse_result(json_value_init_uint32(exact), context);
        }
    }
    errno = 0;
    number = strtod(start, &double_end);
    if (errno == ERANGE && (number <= -HUGE_VAL || number >= HUGE_VAL)) {
        return NULL;
    }
    if ((errno && errno != ERANGE) || double_end != end || IS_NUMBER_INVALID(number)) {
        return NULL;
    }
    *string = end;
    return parse_result(json_value_init_number(number), context);]=])

    # Keep one allocation per number by using a private storage tag and the
    # existing node. Exact nodes serialize as numbers, not strings or doubles.
    pjv_parson_replace("    return value ? value->type : JSONError;"
                       "    return value ? (value->type == PJVParsonUInt32Tag ? JSONNumber : value->type) : JSONError;")
    pjv_parson_replace("    return json_value_get_type(value) == JSONNumber ? value->value.number : 0;"
                       "    if (value && value->type == PJVParsonUInt32Tag) {\n        return (double)value->value.uint32_number;\n    }\n    return json_value_get_type(value) == JSONNumber ? value->value.number : 0;")
    pjv_parson_replace("JSON_Value * json_value_init_number(double number) {" [=[static JSON_Value * json_value_init_uint32(uint32_t number) {
    JSON_Value *value = (JSON_Value*)parson_malloc(sizeof(JSON_Value));
    if (value) {
        value->parent = NULL;
        value->type = PJVParsonUInt32Tag;
        value->value.uint32_number = number;
    }
    return value;
}

int pjv_parson_value_get_uint32(const JSON_Value *value, uint32_t *out) {
    if (!value || value->type != PJVParsonUInt32Tag) {
        return 0;
    }
    *out = value->value.uint32_number;
    return 1;
}

JSON_Status pjv_parson_object_set_uint32(JSON_Object *object, const char *name, uint32_t number) {
    JSON_Value *value = json_value_init_uint32(number);
    if (!value) {
        return JSONFailure;
    }
    if (json_object_set_value(object, name, value) != JSONSuccess) {
        json_value_free(value);
        return JSONFailure;
    }
    return JSONSuccess;
}

JSON_Value * json_value_init_number(double number) {]=])
    pjv_parson_replace("            return json_value_init_number(json_value_get_number(value));"
                       "            return value->type == PJVParsonUInt32Tag\n                ? json_value_init_uint32(value->value.uint32_number)\n                : json_value_init_number(json_value_get_number(value));")
    pjv_parson_replace([=[            num = json_value_get_number(value);
            if (buf != NULL) {
                num_buf = buf;
            }
            if (parson_number_serialization_function) {
                written = parson_number_serialization_function(num, num_buf);
            } else {
                const char *float_format = parson_float_format ? parson_float_format : PARSON_DEFAULT_FLOAT_FORMAT;
                written = parson_sprintf(num_buf, float_format, num);
            }]=] [=[            if (buf != NULL) {
                num_buf = buf;
            }
            if (value->type == PJVParsonUInt32Tag) {
                written = parson_sprintf(num_buf, "%" PRIu32, value->value.uint32_number);
            } else {
                num = json_value_get_number(value);
                if (parson_number_serialization_function) {
                    written = parson_number_serialization_function(num, num_buf);
                } else {
                    const char *float_format = parson_float_format ? parson_float_format : PARSON_DEFAULT_FLOAT_FORMAT;
                    written = parson_sprintf(num_buf, float_format, num);
                }
            }]=])

    # The upstream serializer returns int counts. Reject oversized output before adding to them.
    pjv_parson_replace("written_total += written;" "ADD_WRITTEN(written);")
    pjv_parson_replace("written_total += 1;" "ADD_WRITTEN(1);")
    pjv_parson_replace("/*  APPEND_STRING() is only called" [=[#define ADD_WRITTEN(count) do {\
    if ((count) > INT_MAX - written_total) {\
        return -1;\
    }\
    written_total += (count);\
} while (0)

/*  APPEND_STRING() is only called]=])
    pjv_parson_replace("#undef APPEND_STRING" "#undef ADD_WRITTEN\n#undef APPEND_STRING")
    pjv_parson_replace("return res < 0 ? 0 : (size_t)(res) + 1;"
                       "return res < 0 || (uintmax_t)res >= SIZE_MAX ? 0 : (size_t)res + 1;")

    pjv_parson_write("${output}/pjv_parson.c" "${code}")
    pjv_parson_write("${output}/pjv_parson.h"
        "#ifndef PJV_PARSON_H\n#define PJV_PARSON_H\n\n${renames}\n${header}\n#endif\n")
endfunction()

if(CMAKE_SCRIPT_MODE_FILE)
    if(NOT PJV_PARSON_OUTPUT_DIR)
        message(FATAL_ERROR "Set PJV_PARSON_OUTPUT_DIR to the output directory.")
    endif()
    pjv_prepare_parson("${CMAKE_CURRENT_LIST_DIR}/../parson" "${PJV_PARSON_OUTPUT_DIR}")
endif()
