#include "pjv.h"
#include "pjv_mem.h"
#include "pjv_state.h"
#include "pjv_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct pjv {
    const pjv_config *config;
    pjv_file_state *files;
};

static const char *file_name(const pjv_file_config *file)
{
    return file->name ? file->name : file->path;
}

static pjv_status lookup_file(const pjv *ctx, const char *name, pjv_file_state **out)
{
    if (!ctx || !pjv_has_text(name)) {
        return PJV_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < ctx->config->file_list.count; ++i) {
        pjv_file_state *file = &ctx->files[i];
        const char *configured_name = file_name(file->config);
        if (name == configured_name || !strcmp(name, configured_name)) {
            *out = file;
            return PJV_OK;
        }
    }
    return PJV_NOT_FOUND;
}

/* Handle lifetime */

static bool valid_config(const pjv_config *config)
{
    if (!config || !config->file_list.ptr || !config->file_list.count ||
        !config->storage.read_all || !config->storage.replace_atomic ||
        (config->source_list.count && !config->source_list.ptr)) {
        return false;
    }
#if defined(PJV_REQUIRE_RELEASE_READ) && PJV_REQUIRE_RELEASE_READ
    if (!config->storage.release_read) {
        return false;
    }
#endif
    for (size_t i = 0; i < config->source_list.count; ++i) {
        const char *name = config->source_list.ptr[i].name;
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

static pjv_status load_files(pjv *ctx)
{
    const pjv_config *config = ctx->config;
    size_t count = config->file_list.count;
    for (size_t i = 0; i < count; ++i) {
        const pjv_file_config *cfg = &config->file_list.ptr[i];
        pjv_status status = pjv_state_prepare(&ctx->files[i], cfg);
        if (status != PJV_OK) {
            return status;
        }
        for (size_t j = 0; j < i; ++j) {
            const pjv_file_config *other = &config->file_list.ptr[j];
            if (!strcmp(cfg->path, other->path) || !strcmp(file_name(cfg), file_name(other))) {
                return PJV_INVALID_ARGUMENT;
            }
        }
    }
    for (size_t i = 0; i < count; ++i) {
        pjv_status status = pjv_store_load(&config->storage, &ctx->files[i]);
        if (status != PJV_OK) {
            return status;
        }
    }
    return PJV_OK;
}

pjv_status pjv_open(const pjv_config *config, pjv **out)
{
    if (!out) {
        return PJV_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (!valid_config(config)) {
        return PJV_INVALID_ARGUMENT;
    }
    pjv *ctx = pjv_mem_alloc(sizeof(*ctx));
    if (!ctx) {
        return PJV_NO_MEMORY;
    }
    const size_t file_count = config->file_list.count;
    ctx->files = pjv_alloc_array(file_count, sizeof(*ctx->files));
    if (!ctx->files) {
        pjv_mem_free(ctx);
        return PJV_NO_MEMORY;
    }
    for (size_t i = 0; i < file_count; ++i) {
        ctx->files[i] = (pjv_file_state){0};
    }
    ctx->config = config;
    pjv_status status = load_files(ctx);
    if (status != PJV_OK) {
        pjv_close(ctx);
        return status;
    }
    *out = ctx;
    return PJV_OK;
}

void pjv_close(pjv *ctx)
{
    if (!ctx) {
        return;
    }
    for (size_t i = 0; i < ctx->config->file_list.count; ++i) {
        pjv_state_release(&ctx->files[i]);
    }
    pjv_mem_free(ctx->files);
    pjv_mem_free(ctx);
}

/* Parameter reads */

pjv_status pjv_get(const pjv *ctx, pjv_ref ref, pjv_value *out)
{
    if (!out || !pjv_has_key(ref.key)) {
        return PJV_INVALID_ARGUMENT;
    }
    pjv_file_state *file;
    pjv_status status = lookup_file(ctx, ref.file, &file);
    return status == PJV_OK ? pjv_state_get(file, ref.key, out) : status;
}

static pjv_status get_typed(const pjv *ctx, pjv_ref ref, pjv_type type, pjv_value *value)
{
    pjv_status status = pjv_get(ctx, ref, value);
    return status == PJV_OK && value->type != type ? PJV_VALIDATION_FAILED : status;
}

pjv_status pjv_get_bool(const pjv *ctx, pjv_ref ref, bool *out)
{
    if (!out) {
        return PJV_INVALID_ARGUMENT;
    }
    pjv_value value;
    pjv_status status = get_typed(ctx, ref, PJV_BOOL, &value);
    if (status == PJV_OK) {
        *out = value.as.boolean;
    }
    return status;
}

pjv_status pjv_get_number(const pjv *ctx, pjv_ref ref, double *out)
{
    if (!out) {
        return PJV_INVALID_ARGUMENT;
    }
    pjv_value value;
    pjv_status status = get_typed(ctx, ref, PJV_NUMBER, &value);
    if (status == PJV_OK) {
        *out = value.as.number;
    }
    return status;
}

pjv_status pjv_get_string(const pjv *ctx, pjv_ref ref, const char **out)
{
    if (!out) {
        return PJV_INVALID_ARGUMENT;
    }
    pjv_value value;
    pjv_status status = get_typed(ctx, ref, PJV_STRING, &value);
    if (status == PJV_OK) {
        *out = value.as.string;
    }
    return status;
}

pjv_status pjv_get_bytes(const pjv *ctx, pjv_ref ref, pjv_bytes *out)
{
    if (!out) {
        return PJV_INVALID_ARGUMENT;
    }
    pjv_value value;
    pjv_status status = get_typed(ctx, ref, PJV_BYTES, &value);
    if (status == PJV_OK) {
        *out = value.as.bytes;
    }
    return status;
}

/* Access control and parameter writes */

static const pjv_source *find_source(const pjv_config *config, const char *name)
{
    for (size_t i = 0; i < config->source_list.count; ++i) {
        const pjv_source *source = &config->source_list.ptr[i];
        if (name == source->name || !strcmp(name, source->name)) {
            return source;
        }
    }
    return NULL;
}

static pjv_status collect_write_entries(const char *name, const pjv_entry *entries,
                                        size_t count, pjv_record *edits)
{
    bool sorted = true;
    for (size_t i = 0; i < count; ++i) {
        const pjv_ref ref = entries[i].ref;
        pjv_key key = ref.key;
        if (!pjv_has_key(key) || (ref.file != name && (!ref.file || strcmp(ref.file, name)))) {
            return PJV_INVALID_ARGUMENT;
        }
        if (i && sorted) {
            int cmp = pjv_key_compare(edits[i - 1].key, key);
            if (!cmp) {
                return PJV_INVALID_ARGUMENT;
            }
            sorted = cmp < 0;
        }
        edits[i] = (pjv_record){ .key = key, .value = entries[i].value };
    }
    if (!sorted) {
        qsort(edits, count, sizeof(*edits), pjv_record_compare);
        for (size_t i = 1; i < count; ++i) {
            if (!pjv_key_compare(edits[i - 1].key, edits[i].key)) {
                return PJV_INVALID_ARGUMENT;
            }
        }
    }
    return PJV_OK;
}

static pjv_status authorize_file_write(const pjv_config *config, const pjv_file_config *file,
                                       const pjv_source *writer)
{
    if (!file->restricted_write) {
        return PJV_OK;
    }
    if (!config->auth.cb || !config->auth.cb(config->auth.user_ctx, file_name(file), writer->name)) {
        return PJV_DENIED;
    }
    return PJV_OK;
}

static pjv_status validate_write_value(const pjv_param *param, const pjv_value *value, bool known_valid)
{
    if (!known_valid && !pjv_value_valid(value)) {
        return PJV_INVALID_ARGUMENT;
    }
    return pjv_param_value_matches(param, value) ? PJV_OK : PJV_VALIDATION_FAILED;
}

static const pjv_param *advance_param(const pjv_file_state *file, pjv_key key, size_t *pos)
{
    while (*pos < file->config->param_count) {
        const pjv_param *param = pjv_state_param_at(file, *pos);
        int cmp = pjv_key_compare(param->key, key);
        if (cmp > 0) {
            break;
        }
        ++*pos;
        if (!cmp) {
            return param;
        }
    }
    return NULL;
}

static const pjv_record *advance_override(const pjv_table *table, pjv_key key, size_t *pos)
{
    while (*pos < table->count) {
        const pjv_record *row = &table->items[*pos];
        int cmp = pjv_key_compare(row->key, key);
        if (cmp > 0) {
            break;
        }
        ++*pos;
        if (!cmp) {
            return row;
        }
    }
    return NULL;
}

static pjv_status prepare_writes(const pjv_file_state *file, uint32_t write_level,
                                 pjv_record *edits, size_t count, bool *changed)
{
    /* Scan dense batches in sorted order; keep binary search for sparse writes. */
    bool scan_params = count > 1 && count > file->config->param_count / 4;
    bool scan_overrides = count > 1 && count > file->overrides.count / 4;
    size_t param_pos = 0, override_pos = 0;
    for (size_t i = 0; i < count; ++i) {
        pjv_record *edit = &edits[i];
        const pjv_param *param = scan_params ? advance_param(file, edit->key, &param_pos) :
                                 pjv_state_find_param(file, edit->key);
        if (!param) {
            return PJV_NOT_FOUND;
        }
        const pjv_record *previous = scan_overrides ?
            advance_override(&file->overrides, param->key, &override_pos) :
            pjv_table_find(&file->overrides, param->key);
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
        *changed = *changed || !previous || write_level != previous->write_threshold ||
                   (is_string ? !same_string : !pjv_value_equal(&edit->value, &previous->value));
    }
    return PJV_OK;
}

pjv_status pjv_write_batch(pjv *ctx, const char *source, const pjv_entry *entries, size_t count)
{
    if (!ctx || !pjv_has_text(source) || (count && !entries)) {
        return PJV_INVALID_ARGUMENT;
    }
    const pjv_source *writer = find_source(ctx->config, source);
    if (!writer) {
        return PJV_DENIED;
    }
    if (!count) {
        return PJV_OK;
    }
    const char *name = entries[0].ref.file;
    pjv_file_state *file;
    pjv_status status = lookup_file(ctx, name, &file);
    if (status != PJV_OK) {
        return status;
    }
    pjv_record single;
    pjv_record *edits = count == 1 ? &single : pjv_alloc_array(count, sizeof(*edits));
    if (!edits) {
        return PJV_NO_MEMORY;
    }
    status = collect_write_entries(name, entries, count, edits);
    if (status == PJV_OK) {
        status = authorize_file_write(ctx->config, file->config, writer);
    }
    bool changed = false;
    if (status == PJV_OK) {
        status = prepare_writes(file, writer->level, edits, count, &changed);
    }
    if (status == PJV_OK && changed) {
        status = pjv_store_apply(&ctx->config->storage, file, edits, count);
    }
    if (edits != &single) {
        pjv_mem_free(edits);
    }
    return status;
}

pjv_value pjv_value_bool(bool value)
{
    return (pjv_value){ .type = PJV_BOOL, .as.boolean = value };
}

pjv_value pjv_value_number(double value)
{
    return (pjv_value){ .type = PJV_NUMBER, .as.number = value };
}

pjv_value pjv_value_string(const char *value)
{
    return (pjv_value){ .type = PJV_STRING, .as.string = value };
}

pjv_value pjv_value_bytes(pjv_bytes value)
{
    return (pjv_value){ .type = PJV_BYTES, .as.bytes = value };
}

pjv_status pjv_write(pjv *ctx, pjv_ref ref, const char *source, pjv_value value)
{
    const pjv_entry entry = { ref, value };
    return pjv_write_batch(ctx, source, &entry, 1);
}

pjv_status pjv_write_bool(pjv *ctx, pjv_ref ref, const char *source, bool value)
{
    return pjv_write(ctx, ref, source, pjv_value_bool(value));
}

pjv_status pjv_write_number(pjv *ctx, pjv_ref ref, const char *source, double value)
{
    return pjv_write(ctx, ref, source, pjv_value_number(value));
}

pjv_status pjv_write_string(pjv *ctx, pjv_ref ref, const char *source, const char *value)
{
    return pjv_write(ctx, ref, source, pjv_value_string(value));
}

pjv_status pjv_write_bytes(pjv *ctx, pjv_ref ref, const char *source, pjv_bytes value)
{
    return pjv_write(ctx, ref, source, pjv_value_bytes(value));
}

/* File maintenance */

static pjv_status lookup_snapshot(const pjv *ctx, const char *name, pjv_file_state **file)
{
    pjv_status status = lookup_file(ctx, name, file);
    return status == PJV_OK && !(*file)->present ? PJV_NO_VALUE : status;
}

pjv_status pjv_default_id_changed(const pjv *ctx, const char *name, bool *changed)
{
    if (!changed) {
        return PJV_INVALID_ARGUMENT;
    }
    pjv_file_state *file;
    pjv_status status = lookup_snapshot(ctx, name, &file);
    if (status == PJV_OK) {
        *changed = file->disk_default_id && strcmp(file->disk_default_id, file->config->default_id);
    }
    return status;
}

static bool saved_defaults_match(const pjv_file_state *file)
{
    const pjv_table *saved = &file->disk_defaults;
    size_t index = 0;
    for (size_t i = 0; i < file->config->param_count; ++i) {
        const pjv_param *param = pjv_state_param_at(file, i);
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

pjv_status pjv_default_uuid_changed(const pjv *ctx, const char *name, bool *changed)
{
    if (!changed) {
        return PJV_INVALID_ARGUMENT;
    }
    pjv_file_state *file;
    pjv_status status = lookup_snapshot(ctx, name, &file);
    if (status != PJV_OK) {
        return status;
    }

    char firmware_uuid[PJV_UUID_SIZE], saved_uuid[PJV_UUID_SIZE];
    status = pjv_state_defaults_uuid(file, false, firmware_uuid);
    if (status != PJV_OK) {
        return status;
    }
    const char *snapshot_uuid = firmware_uuid;
    bool differs = false;
    if (file->disk_default_id) {
        status = pjv_state_defaults_uuid(file, true, saved_uuid);
        if (status != PJV_OK) {
            return status;
        }
        snapshot_uuid = saved_uuid;
        /* A UUID match must not hide an actual value change. */
        differs = strcmp(snapshot_uuid, firmware_uuid) || !saved_defaults_match(file);
    }
    *changed = differs;
    printf("[pjv] %s defaults: saved_uuid=%s, firmware_uuid=%s, changed=%s\n",
           file_name(file->config), snapshot_uuid, firmware_uuid, *changed ? "yes" : "no");
    return PJV_OK;
}

pjv_status pjv_sync_defaults(pjv *ctx, const char *name)
{
    pjv_file_state *file;
    pjv_status status = lookup_file(ctx, name, &file);
    if (status != PJV_OK) {
        return status;
    }
    return pjv_store_sync_defaults(&ctx->config->storage, file);
}

pjv_status pjv_revert(pjv *ctx, const char *name, pjv_revert_mode mode,
                      const pjv_key *keys, size_t count)
{
    if ((mode != PJV_REVERT_LIST && mode != PJV_REVERT_EXCEPT_LIST && mode != PJV_REVERT_ALL) ||
        (count && !keys) || (mode == PJV_REVERT_ALL && (keys || count))) {
        return PJV_INVALID_ARGUMENT;
    }
    pjv_file_state *file;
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

pjv_status pjv_reset_threshold(pjv *ctx, const char *name, pjv_key key)
{
    if (!pjv_has_key(key)) {
        return PJV_INVALID_ARGUMENT;
    }
    pjv_file_state *file;
    pjv_status status = lookup_file(ctx, name, &file);
    if (status != PJV_OK) {
        return status;
    }
    const pjv_record *row = pjv_table_find(&file->overrides, key);
    if (!row) {
        return pjv_state_has_key(file, key) ? PJV_OK : PJV_NOT_FOUND;
    }
    if (!row->write_threshold) {
        return PJV_OK;
    }
    pjv_record edit = { .key = row->key, .value = row->value };
    return pjv_store_apply(&ctx->config->storage, file, &edit, 1);
}
