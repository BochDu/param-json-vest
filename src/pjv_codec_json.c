#include "pjv_codec.h"
#include "pjv_parson.h"

#include <locale.h>
#include <stdlib.h>
#include <string.h>

static void sort_rows_if_needed(pjv_table *table)
{
    for (size_t i = 1; i < table->count; ++i) {
        if (pjv_key_compare(table->items[i - 1].key, table->items[i].key) > 0) {
            qsort(table->items, table->count, sizeof(*table->items), pjv_record_compare);
            return;
        }
    }
}

static bool json_numeric_locale(void)
{
    return !strcmp(localeconv()->decimal_point, ".");
}

static bool json_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* The parser has already validated the JSON number grammar. Removing the
   coefficient's trailing zeros reduces the integer test to its decimal scale. */
static bool decode_uint32(const char *first, const char *end, uint32_t *out)
{
    bool negative = *first == '-';
    const char *p = first + negative;
    const char *first_nonzero = NULL, *last_nonzero = NULL;
    size_t fraction = 0, trailing = 0;
    bool fractional = false;
    for (; p != end && *p != 'e' && *p != 'E'; ++p) {
        if (*p == '.') {
            fractional = true;
        } else {
            fraction += fractional;
            if (*p == '0') {
                ++trailing;
            } else {
                if (!first_nonzero) {
                    first_nonzero = p;
                }
                last_nonzero = p;
                trailing = 0;
            }
        }
    }
    if (!first_nonzero) {
        *out = 0;
        return true;
    }
    if (negative) {
        return false;
    }
    size_t exponent = 0;
    bool negative_exponent = false;
    if (p != end) {
        ++p;
        negative_exponent = *p == '-';
        p += negative_exponent || *p == '+';
        for (; p != end; ++p) {
            unsigned digit = (unsigned)(*p - '0');
            if (exponent > (SIZE_MAX - digit) / 10) {
                return false;
            }
            exponent = exponent * 10 + digit;
        }
    }
    size_t zeros;
    if (fraction > trailing) {
        size_t deficit = fraction - trailing;
        if (negative_exponent || exponent < deficit) {
            return false;
        }
        zeros = exponent - deficit;
    } else {
        size_t extra = trailing - fraction;
        if (negative_exponent) {
            if (exponent > extra) {
                return false;
            }
            zeros = extra - exponent;
        } else {
            if (extra > 9 || exponent > 9 - extra) {
                return false;
            }
            zeros = extra + exponent;
        }
    }
    if (zeros > 9) {
        return false;
    }
    uint32_t value = 0;
    for (p = first_nonzero; p <= last_nonzero; ++p) {
        if (*p != '.') {
            unsigned digit = (unsigned)(*p - '0');
            if (value > (UINT32_MAX - digit) / 10) {
                return false;
            }
            value = value * 10 + digit;
        }
    }
    for (; zeros; --zeros) {
        if (value > UINT32_MAX / 10) {
            return false;
        }
        value *= 10;
    }
    *out = value;
    return true;
}

static pjv_parson_number_kind json_read_uint32(size_t depth, const char *key,
                                              const char *first, const char *end, uint32_t *out)
{
    if (key && ((depth == 1 && !strcmp(key, "format")) ||
                (depth == 4 && !strcmp(key, "threshold")))) {
        return decode_uint32(first, end, out) ? PJVParsonUInt32 : PJVParsonInvalidNumber;
    }
    return PJVParsonDouble;
}

static pjv_status snapshot_frame(const char *json, size_t size)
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
        if ((!depth && (seen || c != '{')) || c < 0x20 || c >= 0x80 || c == '[' || c == ']') {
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
    return pjv_parson_value_get_uint32(json, out);
}

static bool append_json_record(pjv_table *rows, pjv_key key, const pjv_param *param,
                               pjv_value value, uint32_t write_threshold)
{
    return pjv_table_append_n(rows, key, param, value, write_threshold,
                              param ? 0 : strlen(key.group), param ? 0 : strlen(key.key),
                              value.type == PJV_STRING ? strlen(value.as.string) : 0);
}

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
                const pjv_param *param = file->config ? pjv_state_find_param(file, key) : NULL;
                if (param && param->integer_only &&
                    ((keep_default && !pjv_param_value_matches(param, &default_value)) ||
                     (explicit && !pjv_param_value_matches(param, &explicit_value)))) {
                    return PJV_FORMAT_ERROR;
                }
                if ((keep_default &&
                     !append_json_record(&file->disk_defaults, key, param, default_value, 0)) ||
                    (has_override &&
                     !append_json_record(&file->overrides, key, param, explicit_value, write_threshold))) {
                    return PJV_NO_MEMORY;
                }
            }
        }
    }
    return PJV_OK;
}

static pjv_status decode_snapshot(pjv_file_state *file, const JSON_Value *root)
{
    const JSON_Object *obj = json_value_get_object(root);
    const JSON_Object *groups = json_object_get_object(obj, "groups");
    pjv_value id;
    uint32_t format;
    if (!groups || json_object_get_count(obj) != 3 ||
        !pjv_parson_value_get_uint32(json_object_get_value(obj, "format"), &format) ||
        format != FILE_FORMAT ||
        !decode_value(json_object_get_value(obj, "default_id"), &id, true) ||
        id.type != PJV_STRING || !pjv_has_text(id.as.string)) {
        return PJV_FORMAT_ERROR;
    }
    load_counts counts = { .defaults_match = file->config &&
                                            !strcmp(id.as.string, file->config->default_id) };
    pjv_status status = decode_rows(file, groups, &counts);
    if (status != PJV_OK) {
        return status;
    }
    if (!counts.defaults_match || counts.defaults != builtin_default_count(file)) {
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
pjv_status pjv_json_decode(pjv_file_state *file, const char *json, size_t size)
{
    if (!json_numeric_locale()) {
        return PJV_FORMAT_ERROR;
    }
    pjv_status status = snapshot_frame(json, size);
    if (status != PJV_OK) {
        return status;
    }
    int out_of_memory;
    JSON_Value *root = pjv_parson_parse_string_ex(json, json_read_uint32, &out_of_memory);
    if (!root) {
        return out_of_memory ? PJV_NO_MEMORY : PJV_FORMAT_ERROR;
    }
    status = decode_snapshot(file, root);
    json_value_free(root);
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
            pjv_parson_object_set_uint32(entry, "threshold", write_threshold) == JSONSuccess);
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
pjv_status pjv_json_encode(const pjv_file_state *file, const pjv_table *overrides,
                                  bool builtin_defaults, char **json, size_t *size)
{
    if (!json_numeric_locale()) {
        return PJV_FORMAT_ERROR;
    }
    const char *id = builtin_defaults ? file->config->default_id : file->disk_default_id;
    JSON_Value *root = json_value_init_object();
    JSON_Object *obj = json_value_get_object(root);
    char *text = NULL;
    if (obj && pjv_parson_object_set_uint32(obj, "format", FILE_FORMAT) == JSONSuccess &&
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

void pjv_json_free(char *data)
{
    json_free_serialized_string(data);
}
