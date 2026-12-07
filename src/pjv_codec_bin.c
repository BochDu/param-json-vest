#include "pjv_codec.h"
#include "pjv_mem.h"

#include <float.h>
#include <string.h>

_Static_assert(sizeof(double) == sizeof(uint64_t) && FLT_RADIX == 2 &&
               DBL_MANT_DIG == 53 && DBL_MIN_EXP == -1021 && DBL_MAX_EXP == 1024,
               "binary snapshots require binary64 double");

enum {
    BIN_FLAG_DEFAULT = 1u,
    BIN_FLAG_EXPLICIT = 2u,
    BIN_FLAG_THRESHOLD = 4u,
    BIN_FLAG_ALL = BIN_FLAG_DEFAULT | BIN_FLAG_EXPLICIT | BIN_FLAG_THRESHOLD
};

enum {
    BIN_TAG_BOOL = 1,
    BIN_TAG_NUMBER = 2,
    BIN_TAG_STRING = 3,
    BIN_TAG_BYTES = 4
};
static const unsigned char bin_magic[4] = { 'P', 'J', 'V', 'B' };

typedef struct {
    const unsigned char *data;
    size_t size;
    size_t pos;
} bin_reader;

static bool bin_take(bin_reader *reader, void *out, size_t length)
{
    if (reader->pos > reader->size || length > reader->size - reader->pos) {
        return false;
    }
    memcpy(out, reader->data + reader->pos, length);
    reader->pos += length;
    return true;
}

static bool bin_u8(bin_reader *reader, uint8_t *out)
{
    return bin_take(reader, out, 1);
}

static bool bin_u16(bin_reader *reader, uint16_t *out)
{
    uint8_t bytes[2];
    if (!bin_take(reader, bytes, sizeof(bytes))) {
        return false;
    }
    *out = (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8));
    return true;
}

static bool bin_u32(bin_reader *reader, uint32_t *out)
{
    uint8_t bytes[4];
    if (!bin_take(reader, bytes, sizeof(bytes))) {
        return false;
    }
    *out = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
    return true;
}

static bool bin_u64(bin_reader *reader, uint64_t *out)
{
    uint8_t bytes[8];
    if (!bin_take(reader, bytes, sizeof(bytes))) {
        return false;
    }
    *out = 0;
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        *out |= (uint64_t)bytes[i] << (8 * i);
    }
    return true;
}

static int bin_text_compare(const char *a, size_t a_length, const char *b, size_t b_length)
{
    size_t common = a_length < b_length ? a_length : b_length;
    int cmp = memcmp(a, b, common);
    if (cmp) {
        return cmp < 0 ? -1 : 1;
    }
    return a_length == b_length ? 0 : (a_length < b_length ? -1 : 1);
}

static bool bin_text(bin_reader *reader, const char **out, size_t *length, bool allow_empty)
{
    uint16_t size = 0;
    if (!bin_u16(reader, &size) || (!allow_empty && !size) || size > reader->size - reader->pos) {
        return false;
    }
    const char *text = (const char *)(reader->data + reader->pos);
    if (!pjv_utf8_valid_n(text, size)) {
        return false;
    }
    reader->pos += size;
    *out = text;
    *length = size;
    return true;
}

static bool bin_value(bin_reader *reader, pjv_value *out, size_t *string_length)
{
    uint8_t tag = 0;
    if (!bin_u8(reader, &tag)) {
        return false;
    }
    *out = (pjv_value){0};
    *string_length = 0;
    switch (tag) {
    case BIN_TAG_BOOL: {
        uint8_t raw = 0;
        if (!bin_u8(reader, &raw) || raw > 1) {
            return false;
        }
        out->type = PJV_BOOL;
        out->as.boolean = raw != 0;
        return true;
    }
    case BIN_TAG_NUMBER: {
        uint64_t bits = 0;
        double number = 0;
        if (!bin_u64(reader, &bits)) {
            return false;
        }
        memcpy(&number, &bits, sizeof(number));
        out->type = PJV_NUMBER;
        out->as.number = number;
        return pjv_value_valid(out);
    }
    case BIN_TAG_STRING: {
        const char *text = NULL;
        if (!bin_text(reader, &text, string_length, true)) {
            return false;
        }
        out->type = PJV_STRING;
        out->as.string = text;
        return true;
    }
    case BIN_TAG_BYTES: {
        uint16_t length = 0;
        if (!bin_u16(reader, &length) || !length ||
            length > reader->size - reader->pos) {
            return false;
        }
        out->type = PJV_BYTES;
        out->as.bytes = (pjv_bytes){ reader->data + reader->pos, length };
        reader->pos += length;
        return true;
    }
    default: return false;
    }
}

static uint32_t bin_crc32(const unsigned char *data, size_t size)
{
    uint32_t crc = UINT32_C(0xffffffff);
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) ? (crc >> 1) ^ UINT32_C(0xedb88320) : crc >> 1;
        }
    }
    return crc ^ UINT32_C(0xffffffff);
}

static int bin_compare_cstr(const char *text, size_t size, const char *cstr)
{
    int cmp = strncmp(text, cstr, size);
    return cmp ? cmp : (cstr[size] ? -1 : 0);
}

static const pjv_param *bin_find_param(const pjv_file_state *file, pjv_key key,
                                       size_t group_size, size_t key_size)
{
    size_t lo = 0, hi = file->config->param_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const pjv_param *param = pjv_state_param_at(file, mid);
        int cmp = bin_compare_cstr(key.group, group_size, param->key.group);
        if (!cmp) {
            cmp = bin_compare_cstr(key.key, key_size, param->key.key);
        }
        if (!cmp) {
            return param;
        }
        if (cmp < 0) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return NULL;
}

static bool bin_default_equal(const pjv_value *saved, size_t size, const pjv_value *builtin)
{
    if (saved->type == PJV_STRING && builtin->type == PJV_STRING) {
        return !bin_compare_cstr(saved->as.string, size, builtin->as.string);
    }
    return pjv_value_equal(saved, builtin);
}

static pjv_status bin_decode_rows(pjv_file_state *file, bin_reader *reader,
                                  uint16_t group_count, load_counts *counts)
{
    const char *previous_group = NULL;
    size_t previous_group_size = 0;
    for (uint16_t i = 0; i < group_count; ++i) {
        const char *group = NULL;
        size_t group_size = 0;
        uint16_t param_count = 0;
        if (!bin_text(reader, &group, &group_size, false) || !bin_u16(reader, &param_count) ||
            (previous_group &&
             bin_text_compare(previous_group, previous_group_size, group, group_size) >= 0)) {
            return PJV_FORMAT_ERROR;
        }
        previous_group = group;
        previous_group_size = group_size;
        const char *previous_key = NULL;
        size_t previous_key_size = 0;
        for (uint16_t j = 0; j < param_count; ++j) {
            const char *key = NULL;
            size_t key_size = 0;
            uint8_t flags = 0;
            if (!bin_text(reader, &key, &key_size, false) || !bin_u8(reader, &flags) ||
                (previous_key &&
                 bin_text_compare(previous_key, previous_key_size, key, key_size) >= 0) ||
                !flags || (flags & (uint8_t)~BIN_FLAG_ALL)) {
                return PJV_FORMAT_ERROR;
            }
            previous_key = key;
            previous_key_size = key_size;
            bool has_default = (flags & BIN_FLAG_DEFAULT) != 0;
            bool has_explicit = (flags & BIN_FLAG_EXPLICIT) != 0;
            bool has_threshold = (flags & BIN_FLAG_THRESHOLD) != 0;
            pjv_value default_value = {0}, explicit_value = {0};
            size_t default_size = 0, explicit_size = 0;
            uint32_t threshold = 0;
            if ((has_default && !bin_value(reader, &default_value, &default_size)) ||
                (has_explicit && !bin_value(reader, &explicit_value, &explicit_size)) ||
                (has_threshold && !bin_u32(reader, &threshold))) {
                return PJV_FORMAT_ERROR;
            }
            bool has_override = has_explicit || threshold != 0;
            bool keep_default = file->disk_default_id && has_default;
            if (!counts && !keep_default && !has_override) {
                continue;
            }
            pjv_key disk_key = { group, key };
            const pjv_param *param = file->config ?
                bin_find_param(file, disk_key, group_size, key_size) : NULL;
            if (counts) {
                if ((has_default && !pjv_saved_value_matches(param, &default_value)) ||
                    (has_explicit && !pjv_saved_value_matches(param, &explicit_value))) {
                    return PJV_FORMAT_ERROR;
                }
                if (has_default && counts->defaults_match) {
                    counts->defaults_match = param &&
                        bin_default_equal(&default_value, default_size, &param->default_value);
                }
                counts->defaults += has_default;
                counts->overrides += has_override;
            } else if ((keep_default &&
                        !pjv_table_append_n(&file->disk_defaults, disk_key, param, default_value,
                                            0, group_size, key_size, default_size)) ||
                       (has_override &&
                        !pjv_table_append_n(&file->overrides, disk_key, param, explicit_value,
                                            threshold, group_size, key_size, explicit_size))) {
                return PJV_NO_MEMORY;
            }
        }
    }
    return PJV_OK;
}

pjv_status pjv_binary_decode(pjv_file_state *file, const char *data, size_t size)
{
    const size_t minimum = sizeof(bin_magic) + 1 + 1 + 2 + 4 + 2 + 1 + 2 + 4;
    if (!data || size < minimum) {
        return PJV_FORMAT_ERROR;
    }
    bin_reader reader = { (const unsigned char *)data, size - 4, 0 };
    uint8_t version = 0, flags = 0;
    uint16_t reserved = 0, group_count = 0;
    uint32_t format = 0, checksum = 0;
    const char *id = NULL;
    size_t id_size = 0;
    if (memcmp(reader.data, bin_magic, sizeof(bin_magic))) {
        return PJV_FORMAT_ERROR;
    }
    reader.pos += sizeof(bin_magic);
    if (!bin_u8(&reader, &version) || version != PJV_FORMAT_V1 ||
        !bin_u8(&reader, &flags) || flags != 0 || !bin_u16(&reader, &reserved) || reserved != 0 ||
        !bin_u32(&reader, &format) || format != PJV_FORMAT_V1 ||
        !bin_text(&reader, &id, &id_size, false) || !bin_u16(&reader, &group_count)) {
        return PJV_FORMAT_ERROR;
    }
    bin_reader tail = { reader.data, size, reader.size };
    if (!bin_u32(&tail, &checksum) || bin_crc32(reader.data, reader.size) != checksum) {
        return PJV_FORMAT_ERROR;
    }

    load_counts counts = { .defaults_match = file->config &&
                                            !bin_compare_cstr(id, id_size, file->config->default_id) };
    bin_reader pass = reader;
    pjv_status status = bin_decode_rows(file, &pass, group_count, &counts);
    if (status != PJV_OK || pass.pos != pass.size) {
        return status != PJV_OK ? status : PJV_FORMAT_ERROR;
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
        bin_reader rows = reader;
        status = bin_decode_rows(file, &rows, group_count, NULL);
        if (status != PJV_OK || rows.pos != rows.size) {
            return status != PJV_OK ? status : PJV_FORMAT_ERROR;
        }
    }
    return PJV_OK;
}

typedef struct {
    const pjv_file_state *file;
    const pjv_table *defaults;
    const pjv_table *overrides;
    bool builtin;
    size_t default_index;
    size_t override_index;
    bool has_default;
    bool has_override;
    pjv_key default_key;
    pjv_key override_key;
    pjv_value default_value;
    pjv_value override_value;
    uint32_t override_threshold;
} bin_rows;

static void bin_advance_default(bin_rows *rows)
{
    rows->has_default = false;
    size_t count = rows->builtin ? rows->file->config->param_count : rows->defaults->count;
    while (rows->default_index < count) {
        if (rows->builtin) {
            const pjv_param *param = pjv_state_param_at(rows->file, rows->default_index++);
            if (param->default_value.type == PJV_NONE) {
                continue;
            }
            rows->default_key = param->key;
            rows->default_value = param->default_value;
        } else {
            const pjv_record *row = &rows->defaults->items[rows->default_index++];
            if (!pjv_record_has_data(row)) {
                continue;
            }
            rows->default_key = row->key;
            rows->default_value = row->value;
        }
        rows->has_default = true;
        return;
    }
}

static void bin_advance_override(bin_rows *rows)
{
    rows->has_override = false;
    while (rows->override_index < rows->overrides->count) {
        const pjv_record *row = &rows->overrides->items[rows->override_index++];
        if (!pjv_record_has_data(row)) {
            continue;
        }
        rows->override_key = row->key;
        rows->override_value = row->value;
        rows->override_threshold = row->write_threshold;
        rows->has_override = true;
        return;
    }
}

static bool bin_next_row(bin_rows *rows, pjv_key *key, pjv_value *default_value,
                         bool *has_default, pjv_value *explicit_value, bool *has_explicit,
                         uint32_t *threshold)
{
    if (!rows->has_default) {
        bin_advance_default(rows);
    }
    if (!rows->has_override) {
        bin_advance_override(rows);
    }
    if (!rows->has_default && !rows->has_override) {
        return false;
    }
    int cmp = !rows->has_override ? -1 : !rows->has_default ? 1 :
              pjv_key_compare(rows->default_key, rows->override_key);
    if (cmp <= 0) {
        *key = rows->default_key;
        *default_value = rows->default_value;
        *has_default = true;
        *explicit_value = cmp == 0 ? rows->override_value : (pjv_value){0};
        *has_explicit = cmp == 0 && rows->override_value.type != PJV_NONE;
        *threshold = cmp == 0 ? rows->override_threshold : 0;
        rows->has_default = false;
        if (cmp == 0) {
            rows->has_override = false;
        }
        return true;
    }
    *key = rows->override_key;
    *default_value = (pjv_value){0};
    *has_default = false;
    *explicit_value = rows->override_value;
    *has_explicit = rows->override_value.type != PJV_NONE;
    *threshold = rows->override_threshold;
    rows->has_override = false;
    return true;
}

typedef struct {
    unsigned char *data;
    size_t size;
    size_t pos;
} bin_writer;

static bool bin_put(bin_writer *writer, const void *bytes, size_t length)
{
    if (writer->pos > writer->size || length > writer->size - writer->pos) {
        return false;
    }
    if (writer->data) {
        memcpy(writer->data + writer->pos, bytes, length);
    }
    writer->pos += length;
    return true;
}

static bool bin_put_u8(bin_writer *writer, uint8_t value)
{
    return bin_put(writer, &value, 1);
}

static bool bin_put_u16(bin_writer *writer, uint16_t value)
{
    uint8_t bytes[2] = { (uint8_t)value, (uint8_t)(value >> 8) };
    return bin_put(writer, bytes, sizeof(bytes));
}

static bool bin_patch_u16(bin_writer *writer, size_t position, uint16_t value)
{
    bin_writer field = { writer->data, writer->pos, position };
    return bin_put_u16(&field, value);
}

static bool bin_put_u32(bin_writer *writer, uint32_t value)
{
    uint8_t bytes[4] = {
        (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24)
    };
    return bin_put(writer, bytes, sizeof(bytes));
}

static bool bin_put_u64(bin_writer *writer, uint64_t value)
{
    uint8_t bytes[8];
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        bytes[i] = (uint8_t)(value >> (8 * i));
    }
    return bin_put(writer, bytes, sizeof(bytes));
}

static bool bin_put_text(bin_writer *writer, const char *text)
{
    size_t length = strlen(text);
    if (length > UINT16_MAX) {
        return false;
    }
    return bin_put_u16(writer, (uint16_t)length) && bin_put(writer, text, length);
}

static bool bin_put_value(bin_writer *writer, pjv_value value)
{
    switch (value.type) {
    case PJV_BOOL:
        return bin_put_u8(writer, BIN_TAG_BOOL) && bin_put_u8(writer, value.as.boolean ? 1 : 0);
    case PJV_NUMBER: {
        uint64_t bits = 0;
        memcpy(&bits, &value.as.number, sizeof(bits));
        return bin_put_u8(writer, BIN_TAG_NUMBER) && bin_put_u64(writer, bits);
    }
    case PJV_STRING:
        return bin_put_u8(writer, BIN_TAG_STRING) && bin_put_text(writer, value.as.string);
    case PJV_BYTES:
        return value.as.bytes.data && value.as.bytes.length &&
               value.as.bytes.length <= PJV_MAX_BYTES_LENGTH &&
               bin_put_u8(writer, BIN_TAG_BYTES) &&
               bin_put_u16(writer, (uint16_t)value.as.bytes.length) &&
               bin_put(writer, value.as.bytes.data, value.as.bytes.length);
    default: return false;
    }
}

static bool bin_put_snapshot(bin_writer *writer, const char *id, bin_rows rows)
{
    if (!pjv_has_text(id) || !bin_put(writer, bin_magic, sizeof(bin_magic)) ||
        !bin_put_u8(writer, PJV_FORMAT_V1) || !bin_put_u8(writer, 0) || !bin_put_u16(writer, 0) ||
        !bin_put_u32(writer, PJV_FORMAT_V1) || !bin_put_text(writer, id)) {
        return false;
    }
    const size_t groups_at = writer->pos;
    if (!bin_put_u16(writer, 0)) {
        return false;
    }

    pjv_key key;
    pjv_value default_value, explicit_value;
    bool has_default, has_explicit;
    uint32_t threshold;
    const char *previous_group = NULL;
    size_t params_at = 0;
    uint16_t groups = 0, params = 0;
    while (bin_next_row(&rows, &key, &default_value, &has_default,
                        &explicit_value, &has_explicit, &threshold)) {
        if (!previous_group || strcmp(previous_group, key.group)) {
            if (groups == UINT16_MAX ||
                (previous_group && !bin_patch_u16(writer, params_at, params)) ||
                !bin_put_text(writer, key.group)) {
                return false;
            }
            params_at = writer->pos;
            if (!bin_put_u16(writer, 0)) {
                return false;
            }
            ++groups;
            params = 0;
            previous_group = key.group;
        }
        const uint8_t flags = (has_default ? BIN_FLAG_DEFAULT : 0) |
                              (has_explicit ? BIN_FLAG_EXPLICIT : 0) |
                              (threshold ? BIN_FLAG_THRESHOLD : 0);
        if (params == UINT16_MAX || !bin_put_text(writer, key.key) || !bin_put_u8(writer, flags) ||
            (has_default && !bin_put_value(writer, default_value)) ||
            (has_explicit && !bin_put_value(writer, explicit_value)) ||
            (threshold && !bin_put_u32(writer, threshold))) {
            return false;
        }
        ++params;
    }
    if (!bin_patch_u16(writer, groups_at, groups) ||
        (previous_group && !bin_patch_u16(writer, params_at, params))) {
        return false;
    }
    return bin_put_u32(writer, writer->data ? bin_crc32(writer->data, writer->pos) : 0);
}

pjv_status pjv_binary_encode(const pjv_file_state *file, const pjv_table *overrides,
                             bool builtin_defaults, char **data, size_t *size)
{
    const char *id = builtin_defaults ? file->config->default_id : file->disk_default_id;
    const bin_rows rows = { .file = file, .defaults = &file->disk_defaults,
                            .overrides = overrides, .builtin = builtin_defaults };
    /* A writer without a buffer measures the same layout before allocation. */
    bin_writer measure = { .size = SIZE_MAX };
    if (!bin_put_snapshot(&measure, id, rows)) {
        return PJV_FORMAT_ERROR;
    }
    char *buffer = pjv_mem_alloc(measure.pos);
    if (!buffer) {
        return PJV_NO_MEMORY;
    }
    bin_writer writer = { (unsigned char *)buffer, measure.pos, 0 };
    if (!bin_put_snapshot(&writer, id, rows) || writer.pos != measure.pos) {
        pjv_mem_free(buffer);
        return PJV_FORMAT_ERROR;
    }
    *data = buffer;
    *size = writer.pos;
    return PJV_OK;
}

void pjv_binary_free(char *data)
{
    pjv_mem_free(data);
}
