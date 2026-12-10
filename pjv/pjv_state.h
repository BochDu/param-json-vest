/**
 * @file pjv_state.h
 * @brief Define per-file parameter state and declare helpers for its record tables.
 */
#ifndef PJV_STATE_H
#define PJV_STATE_H

#include <string.h>

#include "pjv.h"

typedef struct {
  pjv_key key;
  pjv_value value;
  uint32_t write_threshold;
  bool owns_key; /* False when borrowing names from the parameter table. */
} pjv_record;

typedef struct {
  pjv_record* items;
  size_t count;
} pjv_table;

typedef struct {
  const pjv_file_config* config;
  const pjv_param** order;
  /* NULL disk_default_id selects the compiled defaults. */
  char* disk_default_id;
  pjv_table disk_defaults;
  pjv_table overrides;
  bool present;
} pjv_file_state;

/* Memory helpers. */
void* pjv_alloc_array(size_t count, size_t width);
char* pjv_copy_string_n(const char* s, size_t length);

void pjv_sort(void* base, size_t count, size_t width, int (*compare)(const void*, const void*));

/* Keys and values. */
static inline bool pjv_has_text(const char* s) { return s && *s; }

static inline bool pjv_has_key(pjv_key key) {
  return pjv_has_text(key.group) && pjv_has_text(key.key);
}

static inline int pjv_key_compare(pjv_key a, pjv_key b) {
  int group = a.group == b.group ? 0 : strcmp(a.group, b.group);
  return group || a.key == b.key ? group : strcmp(a.key, b.key);
}

bool pjv_utf8_valid(const char* s);
bool pjv_utf8_valid_n(const char* s, size_t length);
bool pjv_value_valid(const pjv_value* value);
bool pjv_value_equal(const pjv_value* a, const pjv_value* b);
/* Check type and parameter constraints after validating the value representation. */
bool pjv_param_value_matches(const pjv_param* param, const pjv_value* value);

/* Tables own dynamic keys and payloads and are sorted by key after construction. */
static inline bool pjv_record_has_data(const pjv_record* row) {
  return row->value.type != PJV_NONE || row->write_threshold != 0;
}

int pjv_record_compare(const void* a, const void* b);
/* Reuse a previous row's key and equal value, copying a changed payload. */
bool pjv_record_own_edit(pjv_record* edit, const pjv_record* previous);
void pjv_record_release_value(const pjv_record* drop, const pjv_record* keep);
pjv_record* pjv_table_find(const pjv_table* rows, pjv_key key);
bool pjv_table_alloc(pjv_table* rows, size_t count);
/* Append a copy into preallocated space; borrow the canonical key when known. */
bool pjv_table_append_n(pjv_table* rows, pjv_key key, const pjv_param* param, pjv_value value,
                        uint32_t write_threshold, size_t group_size, size_t key_size,
                        size_t string_size);
/* Like append_n, but take ownership of bytes.data only on success. */
bool pjv_table_append_owned_bytes_n(pjv_table* rows, pjv_key key, const pjv_param* param,
                                    pjv_bytes bytes, uint32_t write_threshold, size_t group_size,
                                    size_t key_size);
/* Preserve allocations still referenced by keep, if provided. */
void pjv_table_release(pjv_table* drop, const pjv_table* keep);
/* Apply unique, sorted edits into an empty table; unchanged records share storage. */
pjv_status pjv_table_stage(const pjv_table* old, const pjv_record* edits, size_t count,
                           pjv_table* next);
/* Stage retained records for a validated selection; unchanged selections need no table. */
pjv_status pjv_table_stage_revert(const pjv_table* old, pjv_revert_mode mode, const pjv_key* keys,
                                  size_t count, pjv_table* next, bool* changed);

/* Configuration index and parameter state. */
pjv_status pjv_state_prepare(pjv_file_state* file, const pjv_file_config* cfg);
void pjv_state_release(pjv_file_state* file);
void pjv_state_clear_disk_defaults(pjv_file_state* file);

#define PJV_UUID_SIZE 37 /* 36 characters plus the terminating NUL. */
pjv_status pjv_state_defaults_uuid(const pjv_file_state* file, bool saved, char out[PJV_UUID_SIZE]);
static inline const pjv_param* pjv_state_param_at(const pjv_file_state* file, size_t i) {
  return file->order ? file->order[i] : &file->config->params[i];
}

const pjv_param* pjv_state_find_param(const pjv_file_state* file, pjv_key key);
bool pjv_state_has_key(const pjv_file_state* file, pjv_key key);
pjv_status pjv_state_get(const pjv_file_state* file, pjv_key key, pjv_value* out);
pjv_status pjv_state_get_default(const pjv_file_state* file, pjv_key key, pjv_value* out);
pjv_status pjv_state_get_explicit(const pjv_file_state* file, pjv_key key, pjv_value* out);
pjv_status pjv_state_get_write_threshold(const pjv_file_state* file, pjv_key key, uint32_t* out);

#endif
