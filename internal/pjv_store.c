#include "pjv_store.h"
#include "pjv_codec.h"

#include <stdlib.h>

#if PJV_BINARY_SNAPSHOT
#define snapshot_decode pjv_binary_decode
#define snapshot_encode pjv_binary_encode
#define snapshot_free pjv_binary_free
#else
#define snapshot_decode pjv_json_decode
#define snapshot_encode pjv_json_encode
#define snapshot_free pjv_json_free
#endif

static void release_read(const pjv_storage *storage, char *data, size_t size)
{
#if !defined(PJV_REQUIRE_RELEASE_READ) || !PJV_REQUIRE_RELEASE_READ
    if (!storage->release_read) {
        free(data);
        return;
    }
#endif
    storage->release_read(storage->user, data, size);
}

pjv_status pjv_store_load(const pjv_storage *storage, pjv_file_state *file)
{
    char *data = NULL;
    size_t size = 0;
    pjv_status status = storage->read_all(storage->user, file->config->path, &data, &size);
    if (status != PJV_OK) {
        return status == PJV_NOT_FOUND ? PJV_OK : status;
    }
    status = snapshot_decode(file, data, size);
    release_read(storage, data, size);
    if (status == PJV_OK) {
        file->present = true;
    }
    return status;
}

static pjv_status save_snapshot(const pjv_storage *storage, const pjv_file_state *file,
                                const pjv_table *overrides, bool builtin_defaults)
{
    char *data = NULL;
    size_t size = 0;
    pjv_status status = snapshot_encode(file, overrides, builtin_defaults, &data, &size);
    if (status == PJV_OK) {
        status = storage->replace_atomic(storage->user, file->config->path, data, size);
        snapshot_free(data);
    }
    return status;
}

/* Consume the staged table on both success and failure. */
static pjv_status commit_overrides(const pjv_storage *storage, pjv_file_state *file, pjv_table *next)
{
    pjv_status status = save_snapshot(storage, file, next, !file->disk_default_id);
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

pjv_status pjv_store_apply(const pjv_storage *storage, pjv_file_state *file,
                          const pjv_record *edits, size_t count, size_t length)
{
    pjv_table next = {0};
    pjv_status status = pjv_table_stage(&file->overrides, edits, count, length, &next);
    return status == PJV_OK ? commit_overrides(storage, file, &next) : status;
}

pjv_status pjv_store_revert(const pjv_storage *storage, pjv_file_state *file,
                            pjv_revert_mode mode, const pjv_key *keys, size_t count)
{
    pjv_table next = {0};
    bool changed;
    pjv_status status = pjv_table_stage_revert(&file->overrides, mode, keys, count, &next, &changed);
    return status == PJV_OK && changed ? commit_overrides(storage, file, &next) : status;
}

pjv_status pjv_store_sync_defaults(const pjv_storage *storage, pjv_file_state *file)
{
    if (file->present && !file->disk_default_id) {
        return PJV_OK;
    }
    pjv_status status = save_snapshot(storage, file, &file->overrides, true);
    if (status == PJV_OK) {
        pjv_state_clear_disk_defaults(file);
        file->present = true;
    }
    return status;
}
