#ifndef PJV_SCHEMA_H
#define PJV_SCHEMA_H

#include "pjv.h"

/* Numeric bounds are inclusive. Use PJV_BOUNDS at file scope for static
   storage duration, or pass PJV_NO_BOUNDS to omit the range. */
#define PJV_BOUNDS(min_, max_) (&(const pjv_bounds){ .min = (min_), .max = (max_) })
#define PJV_NO_BOUNDS NULL

/* Parameter initializers for hand-written tables and schema rows.
   Use bare group and key names. Keep any bounds pointer valid until pjv_close.
   PJV_PARAM_INTEGER declares a PJV_NUMBER with an integer-only constraint. */
#define PJV_PARAM_NUMBER(group_, key_, value_, bounds_) \
    PJV_SCHEMA_DETAIL_PARAM_NUMBER(#group_, #key_, value_, bounds_, false)
#define PJV_PARAM_INTEGER(group_, key_, value_, bounds_) \
    PJV_SCHEMA_DETAIL_PARAM_NUMBER(#group_, #key_, value_, bounds_, true)

#define PJV_SCHEMA_DETAIL_PARAM_NUMBER(group_, key_, value_, bounds_, integer_only_) \
    { \
        .key = { group_, key_ }, \
        .type = PJV_NUMBER, \
        .default_value = { .type = PJV_NUMBER, .as = { .number = (value_) } }, \
        .bounds = (bounds_), \
        .integer_only = (integer_only_) \
    }

#define PJV_PARAM_BOOL(group_, key_, value_) \
    { \
        .key = { #group_, #key_ }, \
        .type = PJV_BOOL, \
        .default_value = { .type = PJV_BOOL, .as = { .boolean = (value_) } } \
    }

#define PJV_PARAM_STRING(group_, key_, value_) \
    { \
        .key = { #group_, #key_ }, \
        .type = PJV_STRING, \
        .default_value = { .type = PJV_STRING, .as = { .string = (value_) } } \
    }

/* Use a fixed-size uint8_t array (not a pointer or VLA) that stays valid until pjv_close. */
#define PJV_PARAM_BYTES(group_, key_, length_, array_) \
    { \
        .key = { #group_, #key_ }, \
        .type = PJV_BYTES, \
        .default_value = { .type = PJV_BYTES, .as = { .bytes = { \
            (array_), PJV_SCHEMA_DETAIL_BYTES_ARRAY_LENGTH(array_) } } }, \
        .bytes_length = (length_) \
    }

#define PJV_SCHEMA_DETAIL_BYTES_ARRAY_LENGTH(array_) \
    _Generic(&(array_), \
        const uint8_t (*)[sizeof(array_)]: sizeof(array_), \
        uint8_t (*)[sizeof(array_)]: sizeof(array_))

/* Write source initializer: pass a bare identifier and a write level. */
#define PJV_SOURCE_INIT(id_, level_) { #id_, (level_) }

/* Only for arrays, not pointers. */
#define PJV_ARRAY_COUNT(array_) (sizeof(array_) / sizeof((array_)[0]))

/* C11 parameter lists (.def files), included at file scope:

   #define PJV_SCHEMA_SYMBOL PJV_SCHEMA_FILE(board)
   PJV_SCHEMA(
       (.path = "board." PJV_SNAPSHOT_EXTENSION, .default_id = "board-v1"),
       PJV_ROW_BOOL(io, enabled, true)
       PJV_ROW_NUMBER(io, timeout_ms, 100, PJV_BOUNDS(1, 200))
   )
   #undef PJV_SCHEMA_SYMBOL

   Supply at least one row, sorted by group then key, without commas between
   rows. Omit .params and .param_count; they are filled in. File IDs, custom
   symbols, groups, and keys must start with a letter and contain no double
   underscores. Do not use identifiers already defined as macros.

   Set PJV_SCHEMA_EMIT to PJV_SCHEMA_DECLARE when including lists for
   consumers, and to PJV_SCHEMA_DEFINE in exactly one .c file per list.
   Undefine PJV_SCHEMA_EMIT after the includes. */
#define PJV_SCHEMA_DECLARE(part_) PJV_SCHEMA_DETAIL_DECLARE_##part_
#define PJV_SCHEMA_DEFINE(part_) PJV_SCHEMA_DETAIL_DEFINE_##part_

#define PJV_SCHEMA PJV_SCHEMA_EMIT(FILE)

#define PJV_ROW_NUMBER(group_, key_, value_, bounds_) \
    PJV_SCHEMA_EMIT(ROW)(group_, key_, \
        PJV_PARAM_NUMBER(group_, key_, value_, bounds_))
#define PJV_ROW_INTEGER(group_, key_, value_, bounds_) \
    PJV_SCHEMA_EMIT(ROW)(group_, key_, \
        PJV_PARAM_INTEGER(group_, key_, value_, bounds_))
#define PJV_ROW_BOOL(group_, key_, value_) \
    PJV_SCHEMA_EMIT(ROW)(group_, key_, \
        PJV_PARAM_BOOL(group_, key_, value_))
#define PJV_ROW_STRING(group_, key_, value_) \
    PJV_SCHEMA_EMIT(ROW)(group_, key_, \
        PJV_PARAM_STRING(group_, key_, value_))

#define PJV_ROW_BYTES(group_, key_, length_, array_) \
    PJV_SCHEMA_EMIT(ROW)(group_, key_, \
        PJV_PARAM_BYTES(group_, key_, length_, array_))

/* The short file ID names a C symbol, not the logical name or storage path. */
#define PJV_SCHEMA_FILE(id_) PJV_SCHEMA_DETAIL_FILE_SYMBOL(id_)

/* Return a full reference using the schema's name, or its path if unnamed. */
#define PJV_KEY(id_, group_, key_) PJV_SCHEMA_KEY(PJV_SCHEMA_FILE(id_), group_, key_)

/* Use this form for a custom PJV_SCHEMA_SYMBOL. */
#define PJV_SCHEMA_KEY(symbol_, group_, key_) \
    (pjv_schema_detail_ref(&(symbol_), PJV_SCHEMA_DETAIL_KEY_INDEX(symbol_, group_, key_)))

static inline pjv_ref pjv_schema_detail_ref(const pjv_file_config *file, size_t index)
{
    const pjv_ref ref = { file->name ? file->name : file->path, file->params[index].key };
    return ref;
}

/* Internal expansion: PJV_SCHEMA emits the file, PJV_ROW_* emits each row.
   Declaration assigns enum indices in the same order as the parameter table. */
#define PJV_SCHEMA_DETAIL_DECLARE_FILE(fields_, ...) \
    enum { __VA_ARGS__ }; \
    extern const pjv_file_config PJV_SCHEMA_SYMBOL;
#define PJV_SCHEMA_DETAIL_DECLARE_ROW(group_, key_, initializer_) \
    PJV_SCHEMA_DETAIL_KEY_INDEX(PJV_SCHEMA_SYMBOL, group_, key_),

/* Definition pass: rows initialize one static table in the same order. */
#define PJV_SCHEMA_DETAIL_DEFINE_FILE(fields_, ...) \
    static const pjv_param PJV_SCHEMA_DETAIL_TABLE_NAME(PJV_SCHEMA_SYMBOL)[] = { \
        __VA_ARGS__ \
    }; \
    const pjv_file_config PJV_SCHEMA_SYMBOL = { \
        .params = PJV_SCHEMA_DETAIL_TABLE_NAME(PJV_SCHEMA_SYMBOL), \
        .param_count = PJV_ARRAY_COUNT(PJV_SCHEMA_DETAIL_TABLE_NAME(PJV_SCHEMA_SYMBOL)), \
        PJV_SCHEMA_DETAIL_UNWRAP_FIELDS fields_ \
    };
#define PJV_SCHEMA_DETAIL_DEFINE_ROW(group_, key_, initializer_) initializer_,
#define PJV_SCHEMA_DETAIL_UNWRAP_FIELDS(...) __VA_ARGS__

/* Generated names. Expand macro arguments before pasting them with ##. */
#define PJV_SCHEMA_DETAIL_FILE_SYMBOL(id_) pjv_schema_file_##id_
#define PJV_SCHEMA_DETAIL_TABLE_NAME(symbol_) PJV_SCHEMA_DETAIL_PASTE_TABLE_NAME(symbol_)
#define PJV_SCHEMA_DETAIL_PASTE_TABLE_NAME(symbol_) pjv_schema_params_##symbol_
#define PJV_SCHEMA_DETAIL_KEY_INDEX(symbol_, group_, key_) \
    PJV_SCHEMA_DETAIL_PASTE_KEY_INDEX(symbol_, group_, key_)
#define PJV_SCHEMA_DETAIL_PASTE_KEY_INDEX(symbol_, group_, key_) \
    pjv_schema_index_##symbol_##__##group_##__##key_

#endif
