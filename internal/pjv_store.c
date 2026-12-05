#include "pjv_store.h"
#include "pjv_mem.h"

#if defined(PJV_USE_EXTERNAL_PARSON) && PJV_USE_EXTERNAL_PARSON
#include <parson.h>
#else
#include "pjv_parson.h"
#endif

#include <locale.h>
#include <stdlib.h>
#include <string.h>

enum { FILE_FORMAT = 1 };

static bool json_numeric_locale(void)
{
    return !strcmp(localeconv()->decimal_point, ".");
}

static bool json_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool json_digit(unsigned char c)
{
    return c >= '0' && c <= '9';
}

static size_t json_skip_digits(const char *json, size_t i)
{
    while (json_digit((unsigned char)json[i])) {
        ++i;
    }
    return i;
}

static size_t json_number_end(const char *json, size_t i, size_t *zero_exponent)
{
    i += json[i] == '-';
    if (!json_digit((unsigned char)json[i])) {
        return 0;
    }
    bool bare_zero = json[i] == '0';
    i = bare_zero ? i + 1 : json_skip_digits(json, i + 1);
    if (json[i] == '.') {
        bare_zero = false;
        size_t fraction = i + 1;
        i = json_skip_digits(json, fraction);
        if (i == fraction) {
            return 0;
        }
    }
    if (json[i] == 'e' || json[i] == 'E') {
        size_t exponent = i++;
        i += json[i] == '+' || json[i] == '-';
        size_t digits = i;
        i = json_skip_digits(json, digits);
        if (i == digits) {
            return 0;
        }
        if (bare_zero) {
            *zero_exponent = exponent;
        }
    }
    return json_space((unsigned char)json[i]) || json[i] == ',' || json[i] == '}' ? i : 0;
}

static pjv_status snapshot_frame(const char *json, size_t size, char **normalized)
{
    if (!json || !size || size == SIZE_MAX || json[size]) {
        return PJV_FORMAT_ERROR;
    }
    unsigned depth = 0;
    bool quoted = false, escaped = false, seen = false;
    char previous = '\0';
    for (size_t i = 0; i < size; ++i) {
        unsigned char c = (unsigned char)json[i];
        if (quoted) {
            if (c < 0x20) {
                return PJV_FORMAT_ERROR;
            }
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                quoted = false;
            }
            continue;
        }
        if (json_space(c)) {
            continue;
        }
        if ((!depth && (seen || c != '{')) || c < 0x20 || c == '[' || c == ']') {
            return PJV_FORMAT_ERROR;
        }
        if (c == '{') {
            seen = true;
            if (++depth > 4) {
                return PJV_FORMAT_ERROR;
            }
        } else if (c == '}') {
            if (previous == ',') {
                return PJV_FORMAT_ERROR;
            }
            --depth;
        } else if (c == '"') {
            quoted = true;
        } else if (c == '-' || json_digit(c)) {
            size_t exponent = 0;
            size_t end = json_number_end(json, i, &exponent);
            if (!end) {
                return PJV_FORMAT_ERROR;
            }
            if (exponent) {
                /* Parson rejects an exponent on a bare zero. */
                if (!*normalized) {
                    *normalized = pjv_mem_alloc(size + 1);
                    if (!*normalized) {
                        return PJV_NO_MEMORY;
                    }
                    memcpy(*normalized, json, size + 1);
                }
                memset(*normalized + exponent, ' ', end - exponent);
            }
            i = end - 1;
            c = (unsigned char)json[i];
        }
        previous = (char)c;
    }
    return seen && !depth && !quoted ? PJV_OK : PJV_FORMAT_ERROR;
}

/* Snapshot decoding */

static bool decode_value(const JSON_Value *json, pjv_value *out, bool validate)
{
    *out = (pjv_value){0};
    if (!json) {
        return true;
    }
    switch (json_value_get_type(json)) {
    case JSONBoolean:
        out->type = PJV_BOOL;
        out->as.boolean = json_value_get_boolean(json) != 0;
        break;
    case JSONNumber:
        out->type = PJV_NUMBER;
        out->as.number = json_value_get_number(json);
        break;
    case JSONString:
        out->type = PJV_STRING;
        out->as.string = json_value_get_string(json);
        if (validate && strlen(out->as.string) != json_value_get_string_len(json)) {
            return false;
        }
        break;
    default: return false;
    }
    return !validate || pjv_value_valid(out);
}

static bool decode_threshold(const JSON_Value *json, uint32_t *out)
{
    if (!json) {
        *out = 0;
        return true;
    }
    double number = json_value_get_number(json);
    if (json_value_get_type(json) != JSONNumber ||
        !(number >= 0 && number <= UINT32_MAX) || (uint32_t)number != number) {
        return false;
    }
    *out = (uint32_t)number;
    return true;
}

typedef struct {
    size_t defaults;
    size_t overrides;
    bool defaults_match;
} load_counts;

/* A NULL counts means the JSON structure and value encodings were already validated. */
static pjv_status decode_rows(pjv_file_state *file, const JSON_Object *groups, load_counts *counts)
{
    size_t group_count = json_object_get_count(groups);
    for (size_t i = 0; i < group_count; ++i) {
        const char *group = json_object_get_name(groups, i);
        const JSON_Object *params = json_value_get_object(json_object_get_value_at(groups, i));
        if (counts && (!params || !pjv_has_text(group) || !pjv_utf8_valid(group))) {
            return PJV_FORMAT_ERROR;
        }
        size_t param_count = json_object_get_count(params);
        for (size_t j = 0; j < param_count; ++j) {
            pjv_key key = { group, json_object_get_name(params, j) };
            const JSON_Object *entry = json_value_get_object(json_object_get_value_at(params, j));
            if (counts && (!entry || !pjv_has_text(key.key) || !pjv_utf8_valid(key.key))) {
                return PJV_FORMAT_ERROR;
            }
            const JSON_Value *def = json_object_get_value(entry, "default");
            const JSON_Value *explicit = json_object_get_value(entry, "explicit");
            const JSON_Value *saved_threshold = json_object_get_value(entry, "threshold");
            if (counts) {
                size_t fields = (def ? 1u : 0u) + (explicit ? 1u : 0u) +
                                (saved_threshold ? 1u : 0u);
                if (!fields || fields != json_object_get_count(entry)) {
                    return PJV_FORMAT_ERROR;
                }
            }
            uint32_t write_threshold;
            if (!decode_threshold(saved_threshold, &write_threshold)) {
                return PJV_FORMAT_ERROR;
            }
            bool has_override = explicit || write_threshold;
            bool keep_default = file->disk_default_id && def;
            if (!counts && !keep_default && !has_override) {
                continue;
            }
            pjv_value default_value, explicit_value;
            if (!decode_value(def, &default_value, counts != NULL) ||
                !decode_value(explicit, &explicit_value, counts != NULL)) {
                return PJV_FORMAT_ERROR;
            }
            if (counts) {
                if (def && counts->defaults_match) {
                    const pjv_param *param = pjv_state_find_param(file, key);
                    counts->defaults_match = param && pjv_value_equal(&param->default_value, &default_value);
                }
                counts->defaults += def != NULL;
                counts->overrides += has_override;
            } else {
                const pjv_param *param = pjv_state_find_param(file, key);
                if (param && param->integer_only &&
                    ((keep_default && !pjv_param_value_matches(param, &default_value)) ||
                     (explicit && !pjv_param_value_matches(param, &explicit_value)))) {
                    return PJV_FORMAT_ERROR;
                }
                if ((keep_default &&
                     !pjv_table_append(&file->disk_defaults, key, param, default_value, 0)) ||
                    (has_override &&
                     !pjv_table_append(&file->overrides, key, param, explicit_value, write_threshold))) {
                    return PJV_NO_MEMORY;
                }
            }
        }
    }
    return PJV_OK;
}

static void sort_rows_if_needed(pjv_table *table)
{
    for (size_t i = 1; i < table->count; ++i) {
        if (pjv_key_compare(table->items[i - 1].key, table->items[i].key) > 0) {
            qsort(table->items, table->count, sizeof(*table->items), pjv_record_compare);
            return;
        }
    }
}

static pjv_status decode_snapshot(pjv_file_state *file, const JSON_Value *root)
{
    const JSON_Object *obj = json_value_get_object(root);
    const JSON_Object *groups = json_object_get_object(obj, "groups");
    pjv_value id;
    if (!groups || json_object_get_count(obj) != 3 ||
        json_object_get_number(obj, "format") != FILE_FORMAT ||
        !decode_value(json_object_get_value(obj, "default_id"), &id, true) ||
        id.type != PJV_STRING || !pjv_has_text(id.as.string)) {
        return PJV_FORMAT_ERROR;
    }
    load_counts counts = { .defaults_match = !strcmp(id.as.string, file->config->default_id) };
    pjv_status status = decode_rows(file, groups, &counts);
    if (status != PJV_OK) {
        return status;
    }
    size_t builtins = 0;
    for (size_t i = 0; counts.defaults_match && i < file->config->param_count; ++i) {
        builtins += file->config->params[i].default_value.type != PJV_NONE;
    }
    if (!counts.defaults_match || counts.defaults != builtins) {
        file->disk_default_id = pjv_copy_string(id.as.string);
        if (!file->disk_default_id || !pjv_table_alloc(&file->disk_defaults, counts.defaults)) {
            return PJV_NO_MEMORY;
        }
    }
    if (!pjv_table_alloc(&file->overrides, counts.overrides)) {
        return PJV_NO_MEMORY;
    }
    if ((file->disk_default_id && counts.defaults) || counts.overrides) {
        status = decode_rows(file, groups, NULL);
        if (status != PJV_OK) {
            return status;
        }
        sort_rows_if_needed(&file->disk_defaults);
        sort_rows_if_needed(&file->overrides);
    }
    return PJV_OK;
}

/* Decode into a prepared file with empty tables. The caller owns json and
   releases partial file state on error. */
static pjv_status pjv_json_decode(pjv_file_state *file, const char *json, size_t size)
{
    if (!json_numeric_locale()) {
        return PJV_FORMAT_ERROR;
    }
    char *normalized = NULL;
    pjv_status status = snapshot_frame(json, size, &normalized);
    if (status == PJV_OK) {
        JSON_Value *root = json_parse_string(normalized ? normalized : json);
        status = root ? decode_snapshot(file, root) : PJV_FORMAT_ERROR;
        json_value_free(root);
    }
    pjv_mem_free(normalized);
    return status;
}

/* Snapshot encoding */

static JSON_Status encode_value(JSON_Object *entry, const char *layer, pjv_value value)
{
    switch (value.type) {
    case PJV_NONE: return JSONSuccess;
    case PJV_BOOL: return json_object_set_boolean(entry, layer, value.as.boolean);
    case PJV_NUMBER: return json_object_set_number(entry, layer, value.as.number);
    case PJV_STRING: return json_object_set_string(entry, layer, value.as.string);
    default: return JSONFailure;
    }
}

static JSON_Object *create_object(JSON_Object *parent, const char *name)
{
    JSON_Value *value = json_value_init_object();
    if (!value || json_object_set_value(parent, name, value) != JSONSuccess) {
        json_value_free(value);
        return NULL;
    }
    return json_value_get_object(value);
}

typedef struct {
    const char *name;
    JSON_Object *object;
} group_cursor;

static bool encode_row(JSON_Object *groups, group_cursor *group, pjv_key key,
                       pjv_value value, uint32_t write_threshold, bool is_default)
{
    if (group->name != key.group && (!group->name || strcmp(group->name, key.group))) {
        JSON_Object *object = is_default ? NULL : json_object_get_object(groups, key.group);
        group->object = object ? object : create_object(groups, key.group);
        if (!group->object) {
            return false;
        }
        group->name = key.group;
    }
    JSON_Object *entry = is_default ? NULL : json_object_get_object(group->object, key.key);
    if (!entry) {
        entry = create_object(group->object, key.key);
    }
    return entry && encode_value(entry, is_default ? "default" : "explicit", value) == JSONSuccess &&
           (!write_threshold ||
            json_object_set_number(entry, "threshold", write_threshold) == JSONSuccess);
}

static bool encode_rows(JSON_Object *groups, const pjv_file_state *file, const pjv_table *overrides,
                        bool builtin_defaults)
{
    group_cursor group = {0};
    if (builtin_defaults) {
        for (size_t i = 0; i < file->config->param_count; ++i) {
            const pjv_param *param = pjv_state_param_at(file, i);
            if (param->default_value.type != PJV_NONE &&
                !encode_row(groups, &group, param->key, param->default_value, 0, true)) {
                return false;
            }
        }
    } else {
        for (size_t i = 0; i < file->disk_defaults.count; ++i) {
            const pjv_record *row = &file->disk_defaults.items[i];
            if (!encode_row(groups, &group, row->key, row->value, 0, true)) {
                return false;
            }
        }
    }
    for (size_t i = 0; i < overrides->count; ++i) {
        const pjv_record *row = &overrides->items[i];
        if (!encode_row(groups, &group, row->key, row->value, row->write_threshold, false)) {
            return false;
        }
    }
    return true;
}

/* On success, release *json with json_free_serialized_string. The size excludes the NUL. */
static pjv_status pjv_json_encode(const pjv_file_state *file, const pjv_table *overrides,
                                  bool builtin_defaults, char **json, size_t *size)
{
    if (!json_numeric_locale()) {
        return PJV_FORMAT_ERROR;
    }
    const char *id = builtin_defaults ? file->config->default_id : file->disk_default_id;
    JSON_Value *root = json_value_init_object();
    JSON_Object *obj = json_value_get_object(root);
    char *text = NULL;
    if (obj && json_object_set_number(obj, "format", FILE_FORMAT) == JSONSuccess &&
        json_object_set_string(obj, "default_id", id) == JSONSuccess) {
        JSON_Object *groups = create_object(obj, "groups");
        if (groups && encode_rows(groups, file, overrides, builtin_defaults)) {
            text = json_serialize_to_string(root);
        }
    }
    json_value_free(root);
    if (!text) {
        return PJV_NO_MEMORY;
    }
    *json = text;
    *size = strlen(text);
    return PJV_OK;
}

/* Storage operations and state publication */

static void release_read(const pjv_storage *storage, char *json, size_t size)
{
#if !defined(PJV_REQUIRE_RELEASE_READ) || !PJV_REQUIRE_RELEASE_READ
    if (!storage->release_read) {
        free(json);
        return;
    }
#endif
    storage->release_read(storage->user, json, size);
}

pjv_status pjv_store_load(const pjv_storage *storage, pjv_file_state *file)
{
    char *json = NULL;
    size_t size = 0;
    pjv_status status = storage->read_all(storage->user, file->config->path, &json, &size);
    if (status != PJV_OK) {
        return status == PJV_NOT_FOUND ? PJV_OK : status;
    }
    status = pjv_json_decode(file, json, size);
    release_read(storage, json, size);
    if (status == PJV_OK) {
        file->present = true;
    }
    return status;
}

static pjv_status save_snapshot(const pjv_storage *storage, const pjv_file_state *file,
                                const pjv_table *overrides, bool builtin_defaults)
{
    char *json;
    size_t size;
    pjv_status status = pjv_json_encode(file, overrides, builtin_defaults, &json, &size);
    if (status == PJV_OK) {
        status = storage->replace_atomic(storage->user, file->config->path, json, size);
        json_free_serialized_string(json);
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
