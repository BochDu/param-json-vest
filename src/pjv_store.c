/**
 * @file pjv_store.c
 * @brief Load binary snapshots and commit parameter changes through storage callbacks.
 */
#include "pjv_store.h"

#include <stdlib.h>

#include "pjv_codec.h"
#include "pjv_mem.h"

void pjv_release_read_default(void* user, char* data, size_t size) {
  (void)user;
  (void)size;
  pjv_mem_free(data);
}

static void release_read(const pjv_storage* storage, char* data, size_t size) {
  if (storage->release_read) {
    storage->release_read(storage->user, data, size);
  } else {
    /* Preserve the legacy allocator contract for backend-owned buffers. */
    free(data);
  }
}

pjv_status pjv_store_load(const pjv_storage* storage, pjv_file_state* file, bool strict) {
  char* data = NULL;
  size_t size = 0;
  pjv_status status = storage->read_all(storage->user, file->config->path, &data, &size);
  if (status != PJV_OK) {
    return status == PJV_NOT_FOUND ? PJV_OK : status;
  }
  status = pjv_binary_decode(file, data, size, strict);
  release_read(storage, data, size);
  if (status == PJV_OK) {
    file->present = true;
  }
  return status;
}

static pjv_status save_snapshot(const pjv_storage* storage, const pjv_file_state* file,
                                const pjv_table* overrides, bool builtin_defaults,
                                const pjv_table* replacements) {
  char* data = NULL;
  size_t size = 0;
  pjv_status status =
      pjv_binary_encode(file, overrides, builtin_defaults, replacements, &data, &size);
  if (status == PJV_OK) {
    status = storage->replace_atomic(storage->user, file->config->path, data, size);
    pjv_binary_free(data);
  }
  return status;
}

/* Consume the staged table on both success and failure. */
static pjv_status commit_overrides(const pjv_storage* storage, pjv_file_state* file,
                                   pjv_table* next) {
  pjv_status status = save_snapshot(storage, file, next, !file->disk_default_id, NULL);
  if (status != PJV_OK) {
    pjv_table_release(next, &file->overrides);
    return status;
  }
  pjv_table_release(&file->overrides, next);
  file->overrides = *next;
  *next = (pjv_table){0};
  file->present = true;
  return PJV_OK;
}

static pjv_record* find_replaced(pjv_table* tail, pjv_key key) {
  if (!tail->count) {
    return NULL;
  }
  pjv_record* row = tail->items;
  if (row->key.group != key.group || row->key.key != key.key) {
    row = pjv_table_find(tail, key);
    if (!row) {
      return NULL;
    }
  }
  tail->count -= (size_t)(row - tail->items) + 1;
  tail->items = row + 1;
  return row;
}

static bool can_replace(const pjv_table* old, const pjv_record* edits, size_t count) {
  if (!count || count > old->count) {
    return false;
  }
  pjv_table tail = *old;
  for (size_t i = 0; i < count; ++i) {
    if (!pjv_record_has_data(&edits[i]) || !find_replaced(&tail, edits[i].key)) {
      return false;
    }
  }
  return true;
}

/* Own changed payloads before saving; the old table stays readable until commit. */
static pjv_status commit_replacements(const pjv_storage* storage, pjv_file_state* file,
                                      pjv_record* edits, size_t count) {
  pjv_table tail = file->overrides;
  size_t prepared = 0;
  pjv_status status = PJV_NO_MEMORY;
  for (; prepared < count; ++prepared) {
    pjv_record* previous = find_replaced(&tail, edits[prepared].key);
    if (!pjv_record_own_edit(&edits[prepared], previous)) {
      break;
    }
  }
  if (prepared == count) {
    const pjv_table replacements = {.items = edits, .count = count};
    status = save_snapshot(storage, file, &file->overrides, !file->disk_default_id, &replacements);
  }

  tail = file->overrides;
  for (size_t i = 0; i < prepared; ++i) {
    pjv_record* previous = find_replaced(&tail, edits[i].key);
    if (status == PJV_OK) {
      pjv_record_release_value(previous, &edits[i]);
      *previous = edits[i];
    } else {
      pjv_record_release_value(&edits[i], previous);
    }
  }
  if (status == PJV_OK) {
    file->present = true;
  }
  return status;
}

pjv_status pjv_store_apply(const pjv_storage* storage, pjv_file_state* file, pjv_record* edits,
                           size_t count) {
  if (can_replace(&file->overrides, edits, count)) {
    return commit_replacements(storage, file, edits, count);
  }
  pjv_table next = {0};
  pjv_status status = pjv_table_stage(&file->overrides, edits, count, &next);
  return status == PJV_OK ? commit_overrides(storage, file, &next) : status;
}

pjv_status pjv_store_revert(const pjv_storage* storage, pjv_file_state* file, pjv_revert_mode mode,
                            const pjv_key* keys, size_t count) {
  pjv_table next = {0};
  bool changed;
  pjv_status status = pjv_table_stage_revert(&file->overrides, mode, keys, count, &next, &changed);
  return status == PJV_OK && changed ? commit_overrides(storage, file, &next) : status;
}

pjv_status pjv_store_sync_defaults(const pjv_storage* storage, pjv_file_state* file) {
  if (file->present && !file->disk_default_id) {
    return PJV_OK;
  }
  pjv_status status = save_snapshot(storage, file, &file->overrides, true, NULL);
  if (status == PJV_OK) {
    pjv_state_clear_disk_defaults(file);
    file->present = true;
  }
  return status;
}
