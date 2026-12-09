/**
 * @file pjv_schema.h
 * @brief C11 helpers for parameter declarations and file-scope schema lists.
 */
#ifndef PJV_INCLUDE_PJV_SCHEMA_H_
#define PJV_INCLUDE_PJV_SCHEMA_H_

#include "pjv.h"

/**
 * @brief Build inclusive numeric bounds.
 * @param min_ Minimum value.
 * @param max_ Maximum value.
 * @return Pointer to the bounds object.
 * @note Use at file scope for static storage duration; keep the object valid until close.
 */
#define PJV_BOUNDS(min_, max_) (&(const pjv_bounds){.min = (min_), .max = (max_)})

/** @brief Omit the optional numeric range constraint. */
#define PJV_NO_BOUNDS NULL

/**
 * @brief Build a pjv_param initializer for a number.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param value_ Built-in numeric default.
 * @param bounds_ Bounds pointer or PJV_NO_BOUNDS; keep any object valid until close.
 */
#define PJV_PARAM_NUMBER(group_, key_, value_, bounds_) \
  PJV_SCHEMA_DETAIL_PARAM_NUMBER(#group_, #key_, value_, bounds_, false)

/**
 * @brief Build a pjv_param initializer for an integer-constrained number.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param value_ Built-in integral default.
 * @param bounds_ Bounds pointer or PJV_NO_BOUNDS; keep any object valid until close.
 */
#define PJV_PARAM_INTEGER(group_, key_, value_, bounds_) \
  PJV_SCHEMA_DETAIL_PARAM_NUMBER(#group_, #key_, value_, bounds_, true)

#define PJV_SCHEMA_DETAIL_PARAM_NUMBER(group_, key_, value_, bounds_, integer_only_) \
  {.key = {group_, key_},                                                            \
   .type = PJV_NUMBER,                                                               \
   .default_value = {.type = PJV_NUMBER, .as = {.number = (value_)}},                \
   .bounds = (bounds_),                                                              \
   .integer_only = (integer_only_)}

/**
 * @brief Build a pjv_param initializer for a Boolean.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param value_ Built-in Boolean default.
 */
#define PJV_PARAM_BOOL(group_, key_, value_)                      \
  {                                                               \
    .key = {#group_, #key_}, .type = PJV_BOOL, .default_value = { \
      .type = PJV_BOOL,                                           \
      .as = {.boolean = (value_)}                                 \
    }                                                             \
  }

/**
 * @brief Build a pjv_param initializer for a string.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param value_ Borrowed NUL-terminated UTF-8 default; keep it valid until close.
 */
#define PJV_PARAM_STRING(group_, key_, value_)                      \
  {                                                                 \
    .key = {#group_, #key_}, .type = PJV_STRING, .default_value = { \
      .type = PJV_STRING,                                           \
      .as = {.string = (value_)}                                    \
    }                                                               \
  }

/**
 * @brief Build a pjv_param initializer for a fixed-length byte value.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param length_ Required byte length.
 * @param array_ Fixed-size uint8_t array, not a pointer or VLA; keep it valid until close.
 */
#define PJV_PARAM_BYTES(group_, key_, length_, array_)                                           \
  {.key = {#group_, #key_},                                                                      \
   .type = PJV_BYTES,                                                                            \
   .default_value = {.type = PJV_BYTES,                                                          \
                     .as = {.bytes = {(array_), PJV_SCHEMA_DETAIL_BYTES_ARRAY_LENGTH(array_)}}}, \
   .bytes_length = (length_)}

/**
 * @brief Build a pjv_param initializer for fixed-length bytes with no built-in default.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param length_ Required byte length.
 */
#define PJV_PARAM_BYTES_NO_DEFAULT(group_, key_, length_) \
  {.key = {#group_, #key_}, .type = PJV_BYTES, .bytes_length = (length_)}

#define PJV_SCHEMA_DETAIL_BYTES_ARRAY_LENGTH(array_)    \
  _Generic(&(array_),                                   \
      const uint8_t(*)[sizeof(array_)]: sizeof(array_), \
      uint8_t(*)[sizeof(array_)]: sizeof(array_))

/**
 * @brief Build a pjv_source initializer.
 * @param id_ Bare source identifier.
 * @param level_ Application-defined write level.
 */
#define PJV_SOURCE_INIT(id_, level_) {#id_, (level_)}

/**
 * @brief Count elements in an array.
 * @param array_ Array expression, not a pointer.
 * @return Number of elements.
 */
#define PJV_ARRAY_COUNT(array_) (sizeof(array_) / sizeof((array_)[0]))

/**
 * @brief Select declaration mode for a consumer of a file-scope schema list.
 * @param part_ Expansion selector supplied by the schema macros (FILE or ROW).
 * @note Set PJV_SCHEMA_EMIT to this macro before including the list and undefine it afterward.
 */
#define PJV_SCHEMA_DECLARE(part_) PJV_SCHEMA_DETAIL_DECLARE_##part_

/**
 * @brief Select definition mode in exactly one C source file per schema list.
 * @param part_ Expansion selector supplied by the schema macros (FILE or ROW).
 * @note Set PJV_SCHEMA_EMIT to this macro before including the list and undefine it afterward.
 */
#define PJV_SCHEMA_DEFINE(part_) PJV_SCHEMA_DETAIL_DEFINE_##part_

/**
 * @brief Emit a file declaration or definition from file fields and sorted rows.
 * @details Use at file scope in a .def list as shown below. Omit .params and .param_count;
 *          they are generated. Supply at least one row, ordered by group then key, without commas
 *          between rows. File IDs, custom symbols, groups, and keys must start with a letter,
 *          contain no double underscores, and not already be defined as macros.
 * @code{.c}
 * #define PJV_SCHEMA_SYMBOL PJV_SCHEMA_FILE(board)
 * PJV_SCHEMA(
 *     (.path = "board." PJV_SNAPSHOT_EXTENSION, .default_id = "board-v1"),
 *     PJV_ROW_BOOL(io, enabled, true)
 *     PJV_ROW_NUMBER(io, timeout_ms, 100, PJV_BOUNDS(1, 200))
 * )
 * #undef PJV_SCHEMA_SYMBOL
 * @endcode
 * @see PJV_SCHEMA_DECLARE, PJV_SCHEMA_DEFINE
 */
#define PJV_SCHEMA PJV_SCHEMA_EMIT(FILE)

/**
 * @brief Add a numeric row to a schema list.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param value_ Built-in numeric default.
 * @param bounds_ Bounds pointer or PJV_NO_BOUNDS.
 */
#define PJV_ROW_NUMBER(group_, key_, value_, bounds_) \
  PJV_SCHEMA_EMIT(ROW)(group_, key_, PJV_PARAM_NUMBER(group_, key_, value_, bounds_))
/**
 * @brief Add an integer-constrained row to a schema list.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param value_ Built-in integral default.
 * @param bounds_ Bounds pointer or PJV_NO_BOUNDS.
 */
#define PJV_ROW_INTEGER(group_, key_, value_, bounds_) \
  PJV_SCHEMA_EMIT(ROW)(group_, key_, PJV_PARAM_INTEGER(group_, key_, value_, bounds_))

/**
 * @brief Add a Boolean row to a schema list.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param value_ Built-in Boolean default.
 */
#define PJV_ROW_BOOL(group_, key_, value_) \
  PJV_SCHEMA_EMIT(ROW)(group_, key_, PJV_PARAM_BOOL(group_, key_, value_))

/**
 * @brief Add a string row to a schema list.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param value_ Borrowed NUL-terminated UTF-8 default; keep it valid until close.
 */
#define PJV_ROW_STRING(group_, key_, value_) \
  PJV_SCHEMA_EMIT(ROW)(group_, key_, PJV_PARAM_STRING(group_, key_, value_))

/**
 * @brief Add a fixed-length byte row to a schema list.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param length_ Required byte length.
 * @param array_ Fixed-size uint8_t array; keep it valid until close.
 */
#define PJV_ROW_BYTES(group_, key_, length_, array_) \
  PJV_SCHEMA_EMIT(ROW)(group_, key_, PJV_PARAM_BYTES(group_, key_, length_, array_))

/**
 * @brief Add a fixed-length byte row without a built-in default to a schema list.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @param length_ Required byte length.
 */
#define PJV_ROW_BYTES_NO_DEFAULT(group_, key_, length_) \
  PJV_SCHEMA_EMIT(ROW)(group_, key_, PJV_PARAM_BYTES_NO_DEFAULT(group_, key_, length_))

/**
 * @brief Expand a short file ID to the C symbol for a schema file.
 * @param id_ Bare file ID, not the logical name or storage path.
 */
#define PJV_SCHEMA_FILE(id_) PJV_SCHEMA_DETAIL_FILE_SYMBOL(id_)

/**
 * @brief Refer to a declared key using a short file ID.
 * @param id_ Bare file ID.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @return Parameter reference using the logical file name or its path if unnamed.
 */
#define PJV_KEY(id_, group_, key_) PJV_SCHEMA_KEY(PJV_SCHEMA_FILE(id_), group_, key_)

/**
 * @brief Refer to a declared key using a custom schema symbol.
 * @param symbol_ Configured PJV_SCHEMA_SYMBOL.
 * @param group_ Bare group identifier.
 * @param key_ Bare key identifier.
 * @return Parameter reference using the logical file name or its path if unnamed.
 */
#define PJV_SCHEMA_KEY(symbol_, group_, key_) \
  (pjv_schema_detail_ref(&(symbol_), PJV_SCHEMA_DETAIL_KEY_INDEX(symbol_, group_, key_)))

static inline pjv_ref pjv_schema_detail_ref(const pjv_file_config* file, size_t index) {
  const pjv_ref ref = {file->name ? file->name : file->path, file->params[index].key};
  return ref;
}

/* Internal expansion: PJV_SCHEMA emits the file, PJV_ROW_* emits each row.
   Declaration assigns enum indices in the same order as the parameter table. */
#define PJV_SCHEMA_DETAIL_DECLARE_FILE(fields_, ...) \
  enum { __VA_ARGS__ };                              \
  extern const pjv_file_config PJV_SCHEMA_SYMBOL;
#define PJV_SCHEMA_DETAIL_DECLARE_ROW(group_, key_, initializer_) \
  PJV_SCHEMA_DETAIL_KEY_INDEX(PJV_SCHEMA_SYMBOL, group_, key_),

/* Definition pass: rows initialize one static table in the same order. */
#define PJV_SCHEMA_DETAIL_DEFINE_FILE(fields_, ...)                                         \
  static const pjv_param PJV_SCHEMA_DETAIL_TABLE_NAME(PJV_SCHEMA_SYMBOL)[] = {__VA_ARGS__}; \
  const pjv_file_config PJV_SCHEMA_SYMBOL = {                                               \
      .params = PJV_SCHEMA_DETAIL_TABLE_NAME(PJV_SCHEMA_SYMBOL),                            \
      .param_count = PJV_ARRAY_COUNT(PJV_SCHEMA_DETAIL_TABLE_NAME(PJV_SCHEMA_SYMBOL)),      \
      PJV_SCHEMA_DETAIL_UNWRAP_FIELDS fields_};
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
