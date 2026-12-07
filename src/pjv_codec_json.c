#include "pjv_codec.h"
#include "pjv_mem.h"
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
            if (++depth > 5) {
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

static int hex_digit(unsigned char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static int hex_byte(const char *hex)
{
    int high = hex_digit((unsigned char)hex[0]);
    int low = hex_digit((unsigned char)hex[1]);
    return high < 0 || low < 0 ? -1 : high * 16 + low;
}

static bool validate_json_bytes(const JSON_Object *object, const pjv_param *param, bool *defaults_match)
{
    const char *hex = json_object_get_string(object, "bytes");
    size_t size = json_object_get_string_len(object, "bytes");
    size_t length = size / 2;
    if (!hex || json_object_get_count(object) != 1 || !length || size % 2 ||
        length > PJV_MAX_BYTES_LENGTH ||
        (param && (param->type != PJV_BYTES || param->bytes_length != length))) {
        return false;
    }
    const pjv_value *builtin = defaults_match && param ? &param->default_value : NULL;
    bool equal = builtin && builtin->type == PJV_BYTES && builtin->as.bytes.length == length;
    for (size_t i = 0; i < length; ++i) {
        int byte = hex_byte(hex + 2 * i);
        if (byte < 0) {
            return false;
        }
        equal = equal && builtin->as.bytes.data[i] == (uint8_t)byte;
    }
    if (defaults_match) {
        *defaults_match = equal;
    }
    return true;
}

static pjv_value decode_scalar(const JSON_Value *json)
{
    switch (json_value_get_type(json)) {
    case JSONBoolean:
        return (pjv_value){ .type = PJV_BOOL, .as.boolean = json_value_get_boolean(json) != 0 };
    case JSONNumber:
        return (pjv_value){ .type = PJV_NUMBER, .as.number = json_value_get_number(json) };
    case JSONString:
        return (pjv_value){ .type = PJV_STRING, .as.string = json_value_get_string(json) };
    default:
        return (pjv_value){0};
    }
}

static bool validate_json_value(const JSON_Value *json, const pjv_param *param, bool *defaults_match)
{
    if (!json) {
        return true;
    }
    if (json_value_get_type(json) == JSONObject) {
        return validate_json_bytes(json_value_get_object(json), param, defaults_match);
    }
    pjv_value value = decode_scalar(json);
    bool valid = value.type == PJV_STRING ?
                 pjv_utf8_valid_n(value.as.string, json_value_get_string_len(json)) : pjv_value_valid(&value);
    if (!valid || !pjv_saved_value_matches(param, &value)) {
        return false;
    }
    if (defaults_match) {
        *defaults_match = param && pjv_value_equal(&param->default_value, &value);
    }
    return true;
}

static bool decode_threshold(const JSON_Value *json, uint32_t *out)
{
    if (!json) {
        *out = 0;
        return true;
    }
    return pjv_parson_value_get_uint32(json, out);
}

/* Only called after the validation pass; allocate bytes directly for the table. */
static bool append_json_record(pjv_table *rows, pjv_key key, const pjv_param *param,
                               const JSON_Value *json, uint32_t write_threshold)
{
    size_t group_size = param ? 0 : strlen(key.group);
    size_t key_size = param ? 0 : strlen(key.key);
    if (json_value_get_type(json) != JSONObject) {
        return pjv_table_append_n(rows, key, param, decode_scalar(json), write_threshold,
                                  group_size, key_size, json_value_get_string_len(json));
    }
    const JSON_Object *object = json_value_get_object(json);
    const char *hex = json_object_get_string(object, "bytes");
    size_t length = json_object_get_string_len(object, "bytes") / 2;
    uint8_t *data = pjv_mem_alloc(length);
    if (!data) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        data[i] = (uint8_t)hex_byte(hex + 2 * i);
    }
    if (!pjv_table_append_owned_bytes_n(rows, key, param, (pjv_bytes){ data, length },
                                       write_threshold, group_size, key_size)) {
        pjv_mem_free(data);
        return false;
    }
    return true;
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
            const pjv_param *param = file->config ? pjv_state_find_param(file, key) : NULL;
            if (counts) {
                bool *match = counts->defaults_match ? &counts->defaults_match : NULL;
                if (!validate_json_value(def, param, match) || !validate_json_value(explicit, param, NULL)) {
                    return PJV_FORMAT_ERROR;
                }
                counts->defaults += def != NULL;
                counts->overrides += has_override;
            } else if ((keep_default && !append_json_record(&file->disk_defaults, key, param, def, 0)) ||
                       (has_override && !append_json_record(&file->overrides, key, param,
                                                           explicit, write_threshold))) {
                return PJV_NO_MEMORY;
            }
        }
    }
    return PJV_OK;
}

static pjv_status decode_snapshot(pjv_file_state *file, const JSON_Value *root)
{
    const JSON_Object *obj = json_value_get_object(root);
    const JSON_Object *groups = json_object_get_object(obj, "groups");
    const char *id = json_object_get_string(obj, "default_id");
    const size_t id_size = json_object_get_string_len(obj, "default_id");
    uint32_t format;
    if (!groups || json_object_get_count(obj) != 3 ||
        !pjv_parson_value_get_uint32(json_object_get_value(obj, "format"), &format) ||
        format != PJV_FORMAT_V1 || !id_size || !pjv_utf8_valid_n(id, id_size)) {
        return PJV_FORMAT_ERROR;
    }
    load_counts counts = { .defaults_match = file->config &&
                                            !strcmp(id, file->config->default_id) };
    pjv_status status = decode_rows(file, groups, &counts);
    if (status != PJV_OK) {
        return status;
    }
    if (!counts.defaults_match || counts.defaults != builtin_default_count(file)) {
        file->disk_default_id = pjv_copy_string_n(id, id_size);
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

static JSON_Object *create_object(JSON_Object *parent, const char *name)
{
    JSON_Value *value = json_value_init_object();
    if (!value || json_object_set_value(parent, name, value) != JSONSuccess) {
        json_value_free(value);
        return NULL;
    }
    return json_value_get_object(value);
}

static pjv_status encode_bytes(JSON_Object *entry, const char *layer, pjv_bytes bytes)
{
    static const char digits[] = "0123456789abcdef";
    if (!bytes.data || !bytes.length || bytes.length > PJV_MAX_BYTES_LENGTH ||
        bytes.length > (SIZE_MAX - 1) / 2) {
        return PJV_FORMAT_ERROR;
    }
    JSON_Object *object = create_object(entry, layer);
    if (!object) {
        return PJV_NO_MEMORY;
    }
    size_t size = 2 * bytes.length;
    char *hex = pjv_mem_alloc(size + 1);
    if (!hex) {
        return PJV_NO_MEMORY;
    }
    for (size_t i = 0; i < bytes.length; ++i) {
        hex[2 * i] = digits[bytes.data[i] >> 4];
        hex[2 * i + 1] = digits[bytes.data[i] & 0x0f];
    }
    hex[size] = '\0';
    JSON_Status status = json_object_set_string_with_len(object, "bytes", hex, size);
    pjv_mem_free(hex);
    return status == JSONSuccess ? PJV_OK : PJV_NO_MEMORY;
}

static pjv_status encode_value(JSON_Object *entry, const char *layer, pjv_value value)
{
    JSON_Status status;
    switch (value.type) {
    case PJV_NONE: return PJV_OK;
    case PJV_BOOL: status = json_object_set_boolean(entry, layer, value.as.boolean); break;
    case PJV_NUMBER: status = json_object_set_number(entry, layer, value.as.number); break;
    case PJV_STRING: status = json_object_set_string(entry, layer, value.as.string); break;
    case PJV_BYTES: return encode_bytes(entry, layer, value.as.bytes);
    default: return PJV_NO_MEMORY;
    }
    return status == JSONSuccess ? PJV_OK : PJV_NO_MEMORY;
}

typedef struct {
    const char *name;
    JSON_Object *object;
} group_cursor;

static pjv_status encode_row(JSON_Object *groups, group_cursor *group, pjv_key key,
                             pjv_value value, uint32_t write_threshold, bool is_default)
{
    if (group->name != key.group && (!group->name || strcmp(group->name, key.group))) {
        JSON_Object *object = is_default ? NULL : json_object_get_object(groups, key.group);
        group->object = object ? object : create_object(groups, key.group);
        if (!group->object) {
            return PJV_NO_MEMORY;
        }
        group->name = key.group;
    }
    JSON_Object *entry = is_default ? NULL : json_object_get_object(group->object, key.key);
    if (!entry) {
        entry = create_object(group->object, key.key);
        if (!entry) {
            return PJV_NO_MEMORY;
        }
    }
    pjv_status status = encode_value(entry, is_default ? "default" : "explicit", value);
    if (status == PJV_OK && write_threshold &&
        pjv_parson_object_set_uint32(entry, "threshold", write_threshold) != JSONSuccess) {
        return PJV_NO_MEMORY;
    }
    return status;
}

static pjv_status encode_rows(JSON_Object *groups, const pjv_file_state *file,
                              const pjv_table *overrides, bool builtin_defaults)
{
    group_cursor group = {0};
    if (builtin_defaults) {
        for (size_t i = 0; i < file->config->param_count; ++i) {
            const pjv_param *param = pjv_state_param_at(file, i);
            if (param->default_value.type != PJV_NONE) {
                pjv_status status = encode_row(groups, &group, param->key,
                                               param->default_value, 0, true);
                if (status != PJV_OK) {
                    return status;
                }
            }
        }
    } else {
        for (size_t i = 0; i < file->disk_defaults.count; ++i) {
            const pjv_record *row = &file->disk_defaults.items[i];
            pjv_status status = encode_row(groups, &group, row->key, row->value, 0, true);
            if (status != PJV_OK) {
                return status;
            }
        }
    }
    for (size_t i = 0; i < overrides->count; ++i) {
        const pjv_record *row = &overrides->items[i];
        pjv_status status = encode_row(groups, &group, row->key, row->value,
                                       row->write_threshold, false);
        if (status != PJV_OK) {
            return status;
        }
    }
    return PJV_OK;
}

static pjv_status serialize_snapshot(const JSON_Value *root, char **json, size_t *size)
{
    size_t capacity = json_serialization_size(root);
    if (!capacity) {
        return PJV_FORMAT_ERROR;
    }
    char *text = pjv_mem_alloc(capacity);
    if (!text) {
        return PJV_NO_MEMORY;
    }
    if (json_serialize_to_buffer(root, text, capacity) != JSONSuccess) {
        pjv_mem_free(text);
        return PJV_FORMAT_ERROR;
    }
    *json = text;
    *size = capacity - 1;
    return PJV_OK;
}

/* On success, release *json with pjv_json_free. The size excludes the NUL. */
pjv_status pjv_json_encode(const pjv_file_state *file, const pjv_table *overrides,
                           bool builtin_defaults, char **json, size_t *size)
{
    if (!json_numeric_locale()) {
        return PJV_FORMAT_ERROR;
    }
    const char *id = builtin_defaults ? file->config->default_id : file->disk_default_id;
    JSON_Value *root = json_value_init_object();
    JSON_Object *obj = json_value_get_object(root);
    pjv_status status = PJV_NO_MEMORY;
    if (obj && pjv_parson_object_set_uint32(obj, "format", PJV_FORMAT_V1) == JSONSuccess &&
        json_object_set_string(obj, "default_id", id) == JSONSuccess) {
        JSON_Object *groups = create_object(obj, "groups");
        if (groups) {
            status = encode_rows(groups, file, overrides, builtin_defaults);
            if (status == PJV_OK) {
                status = serialize_snapshot(root, json, size);
            }
        }
    }
    json_value_free(root);
    return status;
}

void pjv_json_free(char *data)
{
    json_free_serialized_string(data);
}
