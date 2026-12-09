/**
 * @file pjv.c
 * @brief Implement the public API for opening, querying, and updating parameter stores.
 */
#include "pjv.h"

#include <stdlib.h>
#include <string.h>

#include "pjv_mem.h"
#include "pjv_state.h"
#include "pjv_store.h"

struct pjv {
  const pjv_config* config;
  pjv_file_state files[];
};

static inline void lock_config(const pjv_config* config) {
#if PJV_ENABLE_LOCKING
  if (config && config->mutex.lock) {
    config->mutex.lock(config->mutex.user);
  }
#else
  (void)config;
#endif
}

static inline void unlock_config(const pjv_config* config) {
#if PJV_ENABLE_LOCKING
  if (config && config->mutex.unlock) {
    config->mutex.unlock(config->mutex.user);
  }
#else
  (void)config;
#endif
}

static inline void lock_instance(const pjv* ctx) {
#if PJV_ENABLE_LOCKING
  lock_config(ctx ? ctx->config : NULL);
#else
  (void)ctx;
#endif
}

static inline void unlock_instance(const pjv* ctx) {
#if PJV_ENABLE_LOCKING
  unlock_config(ctx ? ctx->config : NULL);
#else
  (void)ctx;
#endif
}

static const char* file_name(const pjv_file_config* file) {
  return file->name ? file->name : file->path;
}

static pjv_status lookup_file_index(const pjv* ctx, const char* name, size_t* out) {
  if (!ctx || !pjv_has_text(name)) {
    return PJV_INVALID_ARGUMENT;
  }
  for (size_t i = 0; i < ctx->config->file_list.count; ++i) {
    const char* configured_name = file_name(ctx->files[i].config);
    if (name == configured_name || !strcmp(name, configured_name)) {
      *out = i;
      return PJV_OK;
    }
  }
  return PJV_NOT_FOUND;
}

static pjv_status lookup_file(pjv* ctx, const char* name, pjv_file_state** out) {
  size_t index;
  pjv_status status = lookup_file_index(ctx, name, &index);
  if (status == PJV_OK) {
    *out = &ctx->files[index];
  }
  return status;
}

/* Handle lifetime */

static bool valid_config(const pjv_config* config) {
  if (!config || !config->file_list.ptr || !config->file_list.count || !config->storage.read_all ||
      !config->storage.replace_atomic || (config->source_list.count && !config->source_list.ptr)) {
    return false;
  }
#if PJV_ENABLE_LOCKING
  if ((config->mutex.lock == NULL) != (config->mutex.unlock == NULL)) {
    return false;
  }
#endif
  for (size_t i = 0; i < config->source_list.count; ++i) {
    const char* name = config->source_list.ptr[i].name;
    if (!pjv_has_text(name)) {
      return false;
    }
    for (size_t j = 0; j < i; ++j) {
      if (!strcmp(name, config->source_list.ptr[j].name)) {
        return false;
      }
    }
  }
  return true;
}

static pjv_status load_files(pjv* ctx, bool strict) {
  const pjv_config* config = ctx->config;
  size_t count = config->file_list.count;
  for (size_t i = 0; i < count; ++i) {
    const pjv_file_config* cfg = &config->file_list.ptr[i];
    pjv_status status = pjv_state_prepare(&ctx->files[i], cfg);
    if (status != PJV_OK) {
      return status;
    }
    for (size_t j = 0; j < i; ++j) {
      const pjv_file_config* other = &config->file_list.ptr[j];
      if (!strcmp(cfg->path, other->path) || !strcmp(file_name(cfg), file_name(other))) {
        return PJV_INVALID_ARGUMENT;
      }
    }
  }
  for (size_t i = 0; i < count; ++i) {
    pjv_status status = pjv_store_load(&config->storage, &ctx->files[i], strict);
    if (status != PJV_OK) {
      return status;
    }
  }
  return PJV_OK;
}

static void release_instance(pjv* ctx) {
  for (size_t i = 0; i < ctx->config->file_list.count; ++i) {
    pjv_state_release(&ctx->files[i]);
  }
  pjv_mem_free(ctx);
}

static pjv_status open_instance(const pjv_config* config, pjv** out, bool strict) {
  const size_t file_count = config->file_list.count;
  if (file_count > (SIZE_MAX - sizeof(pjv)) / sizeof(pjv_file_state)) {
    return PJV_NO_MEMORY;
  }
  pjv* ctx = pjv_mem_alloc(sizeof(*ctx) + file_count * sizeof(pjv_file_state));
  if (!ctx) {
    return PJV_NO_MEMORY;
  }
  for (size_t i = 0; i < file_count; ++i) {
    ctx->files[i] = (pjv_file_state){0};
  }
  ctx->config = config;
  pjv_status status = load_files(ctx, strict);
  if (status != PJV_OK) {
    release_instance(ctx);
    return status;
  }
  *out = ctx;
  return PJV_OK;
}

static pjv_status open_with_validation(const pjv_config* config, pjv** out, bool strict) {
  if (!out) {
    return PJV_INVALID_ARGUMENT;
  }
  *out = NULL;
  if (!valid_config(config)) {
    return PJV_INVALID_ARGUMENT;
  }
  lock_config(config);
  pjv_status status = open_instance(config, out, strict);
  unlock_config(config);
  return status;
}

pjv_status pjv_open(const pjv_config* config, pjv** out) {
  return open_with_validation(config, out, false);
}

pjv_status pjv_open_strict(const pjv_config* config, pjv** out) {
  return open_with_validation(config, out, true);
}

void pjv_close(pjv* ctx) {
  if (!ctx) {
    return;
  }
  const pjv_config* config = ctx->config;
  lock_config(config);
  release_instance(ctx);
  unlock_config(config);
}

/* Parameter reads */

typedef pjv_status (*state_value_reader)(const pjv_file_state*, pjv_key, pjv_value*);

static pjv_status lookup_read_index(const pjv* ctx, pjv_ref ref, const void* out, size_t* index) {
  if (!out || !pjv_has_key(ref.key)) {
    return PJV_INVALID_ARGUMENT;
  }
  return lookup_file_index(ctx, ref.file, index);
}

static pjv_status get_unlocked(const pjv* ctx, pjv_ref ref, pjv_value* out,
                               state_value_reader read_value) {
  size_t index;
  pjv_status status = lookup_read_index(ctx, ref, out, &index);
  return status == PJV_OK ? read_value(&ctx->files[index], ref.key, out) : status;
}

static pjv_status get_value(const pjv* ctx, pjv_ref ref, pjv_value* out,
                            state_value_reader read_value) {
  lock_instance(ctx);
  pjv_status status = get_unlocked(ctx, ref, out, read_value);
  unlock_instance(ctx);
  return status;
}

pjv_status pjv_get(const pjv* ctx, pjv_ref ref, pjv_value* out) {
  return get_value(ctx, ref, out, pjv_state_get);
}

pjv_status pjv_get_default(const pjv* ctx, pjv_ref ref, pjv_value* out) {
  return get_value(ctx, ref, out, pjv_state_get_default);
}

pjv_status pjv_get_explicit(const pjv* ctx, pjv_ref ref, pjv_value* out) {
  return get_value(ctx, ref, out, pjv_state_get_explicit);
}

pjv_status pjv_get_write_threshold(const pjv* ctx, pjv_ref ref, uint32_t* out) {
  size_t index;
  lock_instance(ctx);
  pjv_status status = lookup_read_index(ctx, ref, out, &index);
  if (status == PJV_OK) {
    status = pjv_state_get_write_threshold(&ctx->files[index], ref.key, out);
  }
  unlock_instance(ctx);
  return status;
}

static pjv_status get_typed(const pjv* ctx, pjv_ref ref, pjv_type type, pjv_value* value) {
  pjv_status status = get_unlocked(ctx, ref, value, pjv_state_get);
  return status == PJV_OK && value->type != type ? PJV_VALIDATION_FAILED : status;
}

pjv_status pjv_get_bool(const pjv* ctx, pjv_ref ref, bool* out) {
  if (!out) {
    return PJV_INVALID_ARGUMENT;
  }
  pjv_value value;
  lock_instance(ctx);
  pjv_status status = get_typed(ctx, ref, PJV_BOOL, &value);
  if (status == PJV_OK) {
    *out = value.as.boolean;
  }
  unlock_instance(ctx);
  return status;
}

pjv_status pjv_get_number(const pjv* ctx, pjv_ref ref, double* out) {
  if (!out) {
    return PJV_INVALID_ARGUMENT;
  }
  pjv_value value;
  lock_instance(ctx);
  pjv_status status = get_typed(ctx, ref, PJV_NUMBER, &value);
  if (status == PJV_OK) {
    *out = value.as.number;
  }
  unlock_instance(ctx);
  return status;
}

static pjv_status get_copy(const pjv* ctx, pjv_ref ref, pjv_type type, void* buffer,
                           size_t capacity, size_t* size) {
  if (!size || (!buffer && capacity)) {
    return PJV_INVALID_ARGUMENT;
  }
  pjv_value value;
  lock_instance(ctx);
  pjv_status status = get_typed(ctx, ref, type, &value);
  if (status == PJV_OK) {
    const void* data = type == PJV_STRING ? (const void*)value.as.string : value.as.bytes.data;
    const size_t length = type == PJV_STRING ? strlen(value.as.string) + 1 : value.as.bytes.length;
    *size = length;
    if (capacity < length) {
      status = PJV_BUFFER_TOO_SMALL;
    } else if (length) {
      memcpy(buffer, data, length);
    }
  }
  unlock_instance(ctx);
  return status;
}

pjv_status pjv_get_string(const pjv* ctx, pjv_ref ref, char* buffer, size_t capacity,
                          size_t* size) {
  return get_copy(ctx, ref, PJV_STRING, buffer, capacity, size);
}

pjv_status pjv_get_bytes(const pjv* ctx, pjv_ref ref, uint8_t* buffer, size_t capacity,
                         size_t* size) {
  return get_copy(ctx, ref, PJV_BYTES, buffer, capacity, size);
}

/* Access control and parameter writes */

static const pjv_source* find_source(const pjv_config* config, const char* name) {
  for (size_t i = 0; i < config->source_list.count; ++i) {
    const pjv_source* source = &config->source_list.ptr[i];
    if (name == source->name || !strcmp(name, source->name)) {
      return source;
    }
  }
  return NULL;
}

static pjv_status check_write_entries(const char* name, const pjv_entry* entries, size_t count,
                                      bool* sorted) {
  *sorted = true;
  for (size_t i = 0; i < count; ++i) {
    const pjv_ref ref = entries[i].ref;
    if (!pjv_has_key(ref.key) || (ref.file != name && (!ref.file || strcmp(ref.file, name)))) {
      return PJV_INVALID_ARGUMENT;
    }
    if (i && *sorted) {
      int cmp = pjv_key_compare(entries[i - 1].ref.key, ref.key);
      if (!cmp) {
        return PJV_INVALID_ARGUMENT;
      }
      *sorted = cmp < 0;
    }
  }
  return PJV_OK;
}

static pjv_status authorize_file_write(const pjv_config* config, const pjv_file_config* file,
                                       const pjv_source* writer) {
  if (!file->restricted_write) {
    return PJV_OK;
  }
  if (!config->auth.cb || !config->auth.cb(config->auth.user_ctx, file_name(file), writer->name)) {
    return PJV_DENIED;
  }
  return PJV_OK;
}

static pjv_status validate_write_value(const pjv_param* param, const pjv_value* value,
                                       bool known_valid) {
  if (!known_valid && !pjv_value_valid(value)) {
    return PJV_INVALID_ARGUMENT;
  }
  return pjv_param_value_matches(param, value) ? PJV_OK : PJV_VALIDATION_FAILED;
}

static pjv_status prepare_write(const pjv_file_state* file, uint32_t write_level, pjv_record* edit,
                                bool* changed) {
  const pjv_param* param = pjv_state_find_param(file, edit->key);
  if (!param) {
    return PJV_NOT_FOUND;
  }
  const pjv_record* previous = pjv_table_find(&file->overrides, param->key);
  if (previous && write_level < previous->write_threshold) {
    return PJV_DENIED;
  }
  /* A byte-for-byte match with a stored string is already valid UTF-8. */
  bool is_string = edit->value.type == PJV_STRING;
  bool same_string = is_string && edit->value.as.string && previous &&
                     pjv_value_equal(&edit->value, &previous->value);
  pjv_status status = validate_write_value(param, &edit->value, same_string);
  if (status != PJV_OK) {
    return status;
  }
  edit->key = param->key;
  edit->write_threshold = write_level;
  *changed = !previous || write_level != previous->write_threshold ||
             (is_string ? !same_string : !pjv_value_equal(&edit->value, &previous->value));
  return PJV_OK;
}

static pjv_status write_sorted(const pjv_storage* storage, pjv_file_state* file, uint32_t level,
                               const pjv_entry* entries, size_t count) {
  pjv_record single;
  size_t changed_count = 0;
  for (size_t i = 0; i < count; ++i) {
    bool changed;
    pjv_record edit = {.key = entries[i].ref.key, .value = entries[i].value};
    pjv_status status = prepare_write(file, level, &edit, &changed);
    if (status != PJV_OK) {
      return status;
    }
    if (changed && ++changed_count == 1) {
      single = edit;
    }
  }
  if (!changed_count) {
    return PJV_OK;
  }
  if (changed_count == 1) {
    return pjv_store_apply(storage, file, &single, 1);
  }

  /* Inputs are stable for the entire call; only materialize changed rows. */
  pjv_record* edits = pjv_alloc_array(changed_count, sizeof(*edits));
  if (!edits) {
    return PJV_NO_MEMORY;
  }
  size_t next = 0;
  for (size_t i = 0; i < count; ++i) {
    const pjv_entry* entry = &entries[i];
    if (changed_count != count) {
      const pjv_record* previous = pjv_table_find(&file->overrides, entry->ref.key);
      if (previous && previous->write_threshold == level &&
          pjv_value_equal(&entry->value, &previous->value)) {
        continue;
      }
    }
    /* Validated unique keys covering the whole file match the parameter order. */
    const pjv_param* param = count == file->config->param_count
                                 ? pjv_state_param_at(file, i)
                                 : pjv_state_find_param(file, entry->ref.key);
    edits[next++] =
        (pjv_record){.key = param->key, .value = entry->value, .write_threshold = level};
  }
  pjv_status status = pjv_store_apply(storage, file, edits, next);
  pjv_mem_free(edits);
  return status;
}

static pjv_status write_batch_unlocked(pjv* ctx, const char* source, const pjv_entry* entries,
                                       size_t count) {
  if (!ctx || !pjv_has_text(source) || (count && !entries)) {
    return PJV_INVALID_ARGUMENT;
  }
  const pjv_source* writer = find_source(ctx->config, source);
  if (!writer) {
    return PJV_DENIED;
  }
  if (!count) {
    return PJV_OK;
  }
  const char* name = entries[0].ref.file;
  pjv_file_state* file;
  pjv_status status = lookup_file(ctx, name, &file);
  if (status != PJV_OK) {
    return status;
  }
  if (count > SIZE_MAX / sizeof(pjv_record)) {
    return PJV_NO_MEMORY;
  }
  bool sorted;
  status = check_write_entries(name, entries, count, &sorted);
  if (status != PJV_OK) {
    return status;
  }
  const pjv_config* config = ctx->config;
  if (sorted) {
    status = authorize_file_write(config, file->config, writer);
    return status == PJV_OK ? write_sorted(&config->storage, file, writer->level, entries, count)
                            : status;
  }

  pjv_record* edits = pjv_alloc_array(count, sizeof(*edits));
  if (!edits) {
    return PJV_NO_MEMORY;
  }
  for (size_t i = 0; i < count; ++i) {
    edits[i] = (pjv_record){.key = entries[i].ref.key, .value = entries[i].value};
  }
  pjv_sort(edits, count, sizeof(*edits), pjv_record_compare);
  for (size_t i = 1; i < count; ++i) {
    if (!pjv_key_compare(edits[i - 1].key, edits[i].key)) {
      pjv_mem_free(edits);
      return PJV_INVALID_ARGUMENT;
    }
  }
  status = authorize_file_write(config, file->config, writer);
  size_t next = 0;
  for (size_t i = 0; status == PJV_OK && i < count; ++i) {
    bool changed;
    status = prepare_write(file, writer->level, &edits[i], &changed);
    if (status == PJV_OK && changed) {
      edits[next++] = edits[i];
    }
  }
  if (status == PJV_OK && next) {
    status = pjv_store_apply(&config->storage, file, edits, next);
  }
  pjv_mem_free(edits);
  return status;
}

pjv_status pjv_write_batch(pjv* ctx, const char* source, const pjv_entry* entries, size_t count) {
  lock_instance(ctx);
  pjv_status status = write_batch_unlocked(ctx, source, entries, count);
  unlock_instance(ctx);
  return status;
}

pjv_value pjv_value_bool(bool value) { return (pjv_value){.type = PJV_BOOL, .as.boolean = value}; }

pjv_value pjv_value_number(double value) {
  return (pjv_value){.type = PJV_NUMBER, .as.number = value};
}

pjv_value pjv_value_string(const char* value) {
  return (pjv_value){.type = PJV_STRING, .as.string = value};
}

pjv_value pjv_value_bytes(pjv_bytes value) {
  return (pjv_value){.type = PJV_BYTES, .as.bytes = value};
}

pjv_status pjv_write(pjv* ctx, pjv_ref ref, const char* source, pjv_value value) {
  const pjv_entry entry = {ref, value};
  return pjv_write_batch(ctx, source, &entry, 1);
}

pjv_status pjv_write_bool(pjv* ctx, pjv_ref ref, const char* source, bool value) {
  return pjv_write(ctx, ref, source, pjv_value_bool(value));
}

pjv_status pjv_write_number(pjv* ctx, pjv_ref ref, const char* source, double value) {
  return pjv_write(ctx, ref, source, pjv_value_number(value));
}

pjv_status pjv_write_string(pjv* ctx, pjv_ref ref, const char* source, const char* value) {
  return pjv_write(ctx, ref, source, pjv_value_string(value));
}

pjv_status pjv_write_bytes(pjv* ctx, pjv_ref ref, const char* source, pjv_bytes value) {
  return pjv_write(ctx, ref, source, pjv_value_bytes(value));
}

/* File maintenance */

static pjv_status lookup_snapshot(const pjv* ctx, const char* name, const pjv_file_state** file) {
  size_t index;
  pjv_status status = lookup_file_index(ctx, name, &index);
  if (status != PJV_OK) {
    return status;
  }
  *file = &ctx->files[index];
  return (*file)->present ? PJV_OK : PJV_NO_VALUE;
}

pjv_status pjv_default_id_changed(const pjv* ctx, const char* name, bool* changed) {
  if (!changed) {
    return PJV_INVALID_ARGUMENT;
  }
  const pjv_file_state* file;
  lock_instance(ctx);
  pjv_status status = lookup_snapshot(ctx, name, &file);
  if (status == PJV_OK) {
    *changed = file->disk_default_id && strcmp(file->disk_default_id, file->config->default_id);
  }
  unlock_instance(ctx);
  return status;
}

static bool saved_defaults_match(const pjv_file_state* file) {
  const pjv_table* saved = &file->disk_defaults;
  size_t index = 0;
  for (size_t i = 0; i < file->config->param_count; ++i) {
    const pjv_param* param = pjv_state_param_at(file, i);
    if (param->default_value.type == PJV_NONE) {
      continue;
    }
    if (index == saved->count || pjv_key_compare(param->key, saved->items[index].key) ||
        !pjv_value_equal(&param->default_value, &saved->items[index].value)) {
      return false;
    }
    ++index;
  }
  return index == saved->count;
}

static pjv_status compare_default_uuid(const pjv_file_state* file, bool* changed) {
  char firmware_uuid[PJV_UUID_SIZE];
  pjv_status status = pjv_state_defaults_uuid(file, false, firmware_uuid);
  if (status != PJV_OK) {
    return status;
  }
  if (!file->disk_default_id) {
    *changed = false;
    return PJV_OK;
  }

  char saved_uuid[PJV_UUID_SIZE];
  status = pjv_state_defaults_uuid(file, true, saved_uuid);
  if (status != PJV_OK) {
    return status;
  }
  /* A UUID match must not hide an actual value change. */
  *changed = strcmp(saved_uuid, firmware_uuid) || !saved_defaults_match(file);
  return PJV_OK;
}

pjv_status pjv_default_uuid_changed(const pjv* ctx, const char* name, bool* changed) {
  if (!changed) {
    return PJV_INVALID_ARGUMENT;
  }
  const pjv_file_state* file;
  lock_instance(ctx);
  pjv_status status = lookup_snapshot(ctx, name, &file);
  if (status == PJV_OK) {
    status = compare_default_uuid(file, changed);
  }
  unlock_instance(ctx);
  return status;
}

pjv_status pjv_sync_defaults(pjv* ctx, const char* name) {
  pjv_file_state* file;
  lock_instance(ctx);
  pjv_status status = lookup_file(ctx, name, &file);
  if (status == PJV_OK) {
    status = pjv_store_sync_defaults(&ctx->config->storage, file);
  }
  unlock_instance(ctx);
  return status;
}

static pjv_status revert_unlocked(pjv* ctx, const char* name, pjv_revert_mode mode,
                                  const pjv_key* keys, size_t count) {
  if ((mode != PJV_REVERT_LIST && mode != PJV_REVERT_EXCEPT_LIST && mode != PJV_REVERT_ALL) ||
      (count && !keys) || (mode == PJV_REVERT_ALL && (keys || count))) {
    return PJV_INVALID_ARGUMENT;
  }
  pjv_file_state* file;
  pjv_status status = lookup_file(ctx, name, &file);
  if (status != PJV_OK) {
    return status;
  }
  if (count > SIZE_MAX / sizeof(*keys)) {
    return PJV_NO_MEMORY;
  }
  for (size_t i = 0; i < count; ++i) {
    if (!pjv_has_key(keys[i])) {
      return PJV_INVALID_ARGUMENT;
    }
    if (!pjv_state_has_key(file, keys[i])) {
      return PJV_NOT_FOUND;
    }
  }
  return pjv_store_revert(&ctx->config->storage, file, mode, keys, count);
}

pjv_status pjv_revert(pjv* ctx, const char* name, pjv_revert_mode mode, const pjv_key* keys,
                      size_t count) {
  lock_instance(ctx);
  pjv_status status = revert_unlocked(ctx, name, mode, keys, count);
  unlock_instance(ctx);
  return status;
}

static pjv_status reset_threshold_unlocked(pjv* ctx, const char* name, pjv_key key) {
  if (!pjv_has_key(key)) {
    return PJV_INVALID_ARGUMENT;
  }
  pjv_file_state* file;
  pjv_status status = lookup_file(ctx, name, &file);
  if (status != PJV_OK) {
    return status;
  }
  const pjv_record* row = pjv_table_find(&file->overrides, key);
  if (!row) {
    return pjv_state_has_key(file, key) ? PJV_OK : PJV_NOT_FOUND;
  }
  if (!row->write_threshold) {
    return PJV_OK;
  }
  pjv_record edit = {.key = row->key, .value = row->value};
  return pjv_store_apply(&ctx->config->storage, file, &edit, 1);
}

pjv_status pjv_reset_threshold(pjv* ctx, const char* name, pjv_key key) {
  lock_instance(ctx);
  pjv_status status = reset_threshold_unlocked(ctx, name, key);
  unlock_instance(ctx);
  return status;
}
