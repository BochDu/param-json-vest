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
    default:
        return false;
    }
}

static uint32_t bin_crc32(const unsigned char *data, size_t size)
{
    /* Reflected CRC-32, using 64 bytes of read-only lookup data. */
    static const uint32_t nibble[] = {
        UINT32_C(0x00000000), UINT32_C(0x1db71064), UINT32_C(0x3b6e20c8), UINT32_C(0x26d930ac),
        UINT32_C(0x76dc4190), UINT32_C(0x6b6b51f4), UINT32_C(0x4db26158), UINT32_C(0x5005713c),
        UINT32_C(0xedb88320), UINT32_C(0xf00f9344), UINT32_C(0xd6d6a3e8), UINT32_C(0xcb61b38c),
        UINT32_C(0x9b64c2b0), UINT32_C(0x86d3d2d4), UINT32_C(0xa00ae278), UINT32_C(0xbdbdf21c)
    };
    uint32_t crc = UINT32_C(0xffffffff);
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        crc = (crc >> 4) ^ nibble[crc & 0x0f];
        crc = (crc >> 4) ^ nibble[crc & 0x0f];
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

static inline bool pjv_saved_value_matches(const pjv_param *param, const pjv_value *value)
{
    return !param ||
           (!param->integer_only && param->type != PJV_BYTES && value->type != PJV_BYTES) ||
           pjv_param_value_matches(param, value);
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

static inline size_t builtin_default_count(const pjv_file_state *file)
{
    size_t count = 0;
    for (size_t i = 0; i < file->config->param_count; ++i) {
        count += pjv_state_param_at(file, i)->default_value.type != PJV_NONE;
    }
    return count;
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
    const pjv_table *overrides;
    const pjv_record *replacement;
    const pjv_record *replacement_end;
    size_t default_index;
    size_t override_index;
    bool builtin;
} bin_rows;

typedef struct {
    const pjv_key *key;
    const pjv_value *defaults;
    const pjv_record *override;
} bin_row;

static bool bin_next_row(bin_rows *rows, bin_row *out)
{
    const pjv_file_state *file = rows->file;
    const pjv_key *default_key = NULL;
    const pjv_value *defaults = NULL;
    if (rows->builtin) {
        while (rows->default_index < file->config->param_count) {
            const pjv_param *param = pjv_state_param_at(file, rows->default_index);
            if (param->default_value.type != PJV_NONE) {
                default_key = &param->key;
                defaults = &param->default_value;
                break;
            }
            ++rows->default_index;
        }
    } else if (rows->default_index < file->disk_defaults.count) {
        const pjv_record *record = &file->disk_defaults.items[rows->default_index];
        default_key = &record->key;
        defaults = &record->value;
    }
    const pjv_record *override = rows->override_index < rows->overrides->count ?
                                 &rows->overrides->items[rows->override_index] : NULL;
    if (!default_key && !override) {
        return false;
    }
    int cmp = !override ? -1 : !default_key ? 1 : pjv_key_compare(*default_key, override->key);
    if (cmp >= 0) {
        ++rows->override_index;
        if (rows->replacement != rows->replacement_end &&
            rows->replacement->key.group == override->key.group &&
            rows->replacement->key.key == override->key.key) {
            override = rows->replacement++;
        }
    }
    rows->default_index += cmp <= 0;
    *out = (bin_row){ cmp <= 0 ? default_key : &override->key,
                      cmp <= 0 ? defaults : NULL, cmp >= 0 ? override : NULL };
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

static bool bin_put_value(bin_writer *writer, const pjv_value *value)
{
    switch (value->type) {
    case PJV_BOOL:
        return bin_put_u8(writer, BIN_TAG_BOOL) && bin_put_u8(writer, value->as.boolean ? 1 : 0);
    case PJV_NUMBER: {
        uint64_t bits = 0;
        memcpy(&bits, &value->as.number, sizeof(bits));
        return bin_put_u8(writer, BIN_TAG_NUMBER) && bin_put_u64(writer, bits);
    }
    case PJV_STRING:
        return bin_put_u8(writer, BIN_TAG_STRING) && bin_put_text(writer, value->as.string);
    case PJV_BYTES:
        return value->as.bytes.data && value->as.bytes.length &&
               value->as.bytes.length <= PJV_MAX_BYTES_LENGTH &&
               bin_put_u8(writer, BIN_TAG_BYTES) &&
               bin_put_u16(writer, (uint16_t)value->as.bytes.length) &&
               bin_put(writer, value->as.bytes.data, value->as.bytes.length);
    default:
        return false;
    }
}

static bool bin_put_snapshot(bin_writer *writer, const char *id, bin_rows *rows)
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

    bin_row row;
    const char *previous_group = NULL;
    size_t params_at = 0;
    uint16_t groups = 0, params = 0;
    while (bin_next_row(rows, &row)) {
        const char *group = row.key->group;
        if (!previous_group || (previous_group != group && strcmp(previous_group, group))) {
            if (groups == UINT16_MAX ||
                (previous_group && !bin_patch_u16(writer, params_at, params)) ||
                !bin_put_text(writer, group)) {
                return false;
            }
            params_at = writer->pos;
            if (!bin_put_u16(writer, 0)) {
                return false;
            }
            ++groups;
            params = 0;
            previous_group = group;
        }
        const pjv_record *over = row.override;
        const bool has_explicit = over && over->value.type != PJV_NONE;
        const uint32_t threshold = over ? over->write_threshold : 0;
        const uint8_t flags = (row.defaults ? BIN_FLAG_DEFAULT : 0) |
                              (has_explicit ? BIN_FLAG_EXPLICIT : 0) |
                              (threshold ? BIN_FLAG_THRESHOLD : 0);
        if (params == UINT16_MAX || !bin_put_text(writer, row.key->key) || !bin_put_u8(writer, flags) ||
            (row.defaults && !bin_put_value(writer, row.defaults)) ||
            (has_explicit && !bin_put_value(writer, &over->value)) ||
            (threshold && !bin_put_u32(writer, threshold))) {
            return false;
        }
        ++params;
    }
    if (rows->replacement != rows->replacement_end || !bin_patch_u16(writer, groups_at, groups) ||
        (previous_group && !bin_patch_u16(writer, params_at, params))) {
        return false;
    }
    return bin_put_u32(writer, writer->data ? bin_crc32(writer->data, writer->pos) : 0);
}

pjv_status pjv_binary_encode(const pjv_file_state *file, const pjv_table *overrides,
                             bool builtin_defaults, const pjv_table *replacements,
                             char **data, size_t *size)
{
    const char *id = builtin_defaults ? file->config->default_id : file->disk_default_id;
    const pjv_record *first = replacements && replacements->count ? replacements->items : NULL;
    bin_rows rows = {
        .file = file, .overrides = overrides, .builtin = builtin_defaults,
        .replacement = first, .replacement_end = first ? first + replacements->count : NULL
    };
    /* A writer without a buffer measures the same layout before allocation. */
    bin_writer measure = { .size = SIZE_MAX };
    if (!bin_put_snapshot(&measure, id, &rows)) {
        return PJV_FORMAT_ERROR;
    }
    char *buffer = pjv_mem_alloc(measure.pos);
    if (!buffer) {
        return PJV_NO_MEMORY;
    }
    bin_writer writer = { (unsigned char *)buffer, measure.pos, 0 };
    rows.default_index = 0;
    rows.override_index = 0;
    rows.replacement = first;
    if (!bin_put_snapshot(&writer, id, &rows) || writer.pos != measure.pos) {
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
