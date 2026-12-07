#include "pjv_state.h"
#include "pjv_mem.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <string.h>

static void swap_elements(unsigned char *left, unsigned char *right, size_t width)
{
    for (size_t i = 0; i < width; ++i) {
        unsigned char byte = left[i];
        left[i] = right[i];
        right[i] = byte;
    }
}

static void sift_down(unsigned char *base, size_t root, size_t count, size_t width,
                      int (*compare)(const void *, const void *))
{
    while (root < count / 2) {
        size_t child = 2 * root + 1;
        if (child + 1 < count && compare(base + child * width, base + (child + 1) * width) < 0) {
            ++child;
        }
        unsigned char *parent = base + root * width;
        unsigned char *candidate = base + child * width;
        if (compare(parent, candidate) >= 0) {
            return;
        }
        swap_elements(parent, candidate, width);
        root = child;
    }
}

/* Iterative heapsort bounds reverse-order work without scratch allocation. */
void pjv_sort(void *base, size_t count, size_t width, int (*compare)(const void *, const void *))
{
    unsigned char *bytes = base;
    for (size_t i = count / 2; i; --i) {
        sift_down(bytes, i - 1, count, width, compare);
    }
    while (count > 1) {
        --count;
        swap_elements(bytes, bytes + count * width, width);
        sift_down(bytes, 0, count, width, compare);
    }
}

/* Memory helpers */

void *pjv_alloc_array(size_t count, size_t width)
{
    return count && width && count <= SIZE_MAX / width ? pjv_mem_alloc(count * width) : NULL;
}

char *pjv_copy_string_n(const char *s, size_t length)
{
    if (length == SIZE_MAX) {
        return NULL;
    }
    char *copy = pjv_mem_alloc(length + 1);
    if (copy) {
        memcpy(copy, s, length);
        copy[length] = '\0';
    }
    return copy;
}

char *pjv_copy_string(const char *s)
{
    return pjv_copy_string_n(s, strlen(s));
}

/* Keys and values */

bool pjv_utf8_valid_n(const char *text, size_t length)
{
    if (!text || memchr(text, '\0', length)) {
        return false;
    }
    const unsigned char *p = (const unsigned char *)text;
    size_t left = length;
    while (left) {
#if CHAR_BIT == 8
        if (left >= sizeof(uint32_t)) {
            uint32_t word;
            memcpy(&word, p, sizeof(word));
            if (!(word & UINT32_C(0x80808080))) {
                p += sizeof(word);
                left -= sizeof(word);
                continue;
            }
        }
#endif
        unsigned lead = *p++;
        --left;
        if (lead < 0x80) {
            continue;
        }
        if (lead < 0xc2 || lead > 0xf4) {
            return false;
        }
        unsigned count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        unsigned low = lead == 0xe0 ? 0xa0 : lead == 0xf0 ? 0x90 : 0x80;
        unsigned high = lead == 0xed ? 0x9f : lead == 0xf4 ? 0x8f : 0xbf;
        if (left < count || *p < low || *p > high) {
            return false;
        }
        ++p;
        for (unsigned i = 1; i < count; ++i, ++p) {
            if (*p < 0x80 || *p > 0xbf) {
                return false;
            }
        }
        left -= count;
    }
    return true;
}

bool pjv_utf8_valid(const char *text)
{
    return text && pjv_utf8_valid_n(text, strlen(text));
}

bool pjv_value_valid(const pjv_value *value)
{
    switch (value->type) {
    case PJV_BOOL:
        return true;
    case PJV_NUMBER:
        return isfinite(value->as.number);
    case PJV_STRING:
        return pjv_utf8_valid(value->as.string);
    case PJV_BYTES:
        return value->as.bytes.data != NULL;
    default:
        return false;
    }
}

static bool valid_integer(double number)
{
    uint64_t bits;
    memcpy(&bits, &number, sizeof(bits));
    bits &= UINT64_MAX >> 1;
    if (!bits) {
        return true;
    }
    const unsigned exponent = (unsigned)(bits >> 52);
    if (exponent < 1023 || bits > UINT64_C(0x4340000000000000)) { /* 2^53 */
        return false;
    }
    return exponent >= 1023 + 52 ||
           !(bits & (UINT64_C(0x000fffffffffffff) >> (exponent - 1023)));
}

bool pjv_param_value_matches(const pjv_param *param, const pjv_value *value)
{
    if (value->type != param->type) {
        return false;
    }
    if (value->type == PJV_BYTES) {
        return value->as.bytes.length == param->bytes_length;
    }
    if (value->type != PJV_NUMBER) {
        return true;
    }
    const double number = value->as.number;
    const pjv_bounds *bounds = param->bounds;
    return (!bounds || (number >= bounds->min && number <= bounds->max)) &&
           (!param->integer_only || valid_integer(number));
}

bool pjv_value_equal(const pjv_value *a, const pjv_value *b)
{
    if (a->type != b->type) {
        return false;
    }
    switch (a->type) {
    case PJV_BOOL:
        return a->as.boolean == b->as.boolean;
    case PJV_NUMBER:
        return a->as.number == b->as.number &&
               (a->as.number != 0.0 || !!signbit(a->as.number) == !!signbit(b->as.number));
    case PJV_STRING:
        return !strcmp(a->as.string, b->as.string);
    case PJV_BYTES:
        return a->as.bytes.length == b->as.bytes.length &&
               !memcmp(a->as.bytes.data, b->as.bytes.data, a->as.bytes.length);
    default:
        return true;
    }
}

static bool own_value(pjv_value *value, size_t string_size)
{
    if (value->type == PJV_STRING) {
        value->as.string = pjv_copy_string_n(value->as.string, string_size);
        return value->as.string != NULL;
    }
    if (value->type == PJV_BYTES) {
        uint8_t *data = pjv_mem_alloc(value->as.bytes.length);
        if (!data) {
            return false;
        }
        memcpy(data, value->as.bytes.data, value->as.bytes.length);
        value->as.bytes.data = data;
    }
    return true;
}

static const void *owned_data(const pjv_value *value)
{
    switch (value->type) {
    case PJV_STRING:
        return value->as.string;
    case PJV_BYTES:
        return value->as.bytes.data;
    default:
        return NULL;
    }
}

/* Sorted record tables */

bool pjv_record_own_edit(pjv_record *edit, const pjv_record *previous)
{
    if (previous) {
        edit->key = previous->key;
        edit->owns_key = previous->owns_key;
        if (pjv_value_equal(&edit->value, &previous->value)) {
            edit->value = previous->value;
            return true;
        }
    }
    size_t length = edit->value.type == PJV_STRING ? strlen(edit->value.as.string) : 0;
    return own_value(&edit->value, length);
}

void pjv_record_release_value(const pjv_record *drop, const pjv_record *keep)
{
    const void *data = owned_data(&drop->value);
    if (data && (keep->value.type != drop->value.type || data != owned_data(&keep->value))) {
        pjv_mem_free((void *)data);
    }
}

int pjv_record_compare(const void *a, const void *b)
{
    return pjv_key_compare(((const pjv_record *)a)->key, ((const pjv_record *)b)->key);
}

static int compare_lookup_key(pjv_key key, pjv_key candidate, const char **matched_group)
{
    if (candidate.group != *matched_group) {
        int cmp = strcmp(key.group, candidate.group);
        if (cmp) {
            return cmp;
        }
        *matched_group = candidate.group;
    }
    return strcmp(key.key, candidate.key);
}

pjv_record *pjv_table_find(const pjv_table *rows, pjv_key key)
{
    const char *matched_group = key.group;
    size_t lo = 0, hi = rows->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        pjv_record *row = &rows->items[mid];
        int cmp = compare_lookup_key(key, row->key, &matched_group);
        if (!cmp) {
            return row;
        }
        if (cmp < 0) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return NULL;
}

bool pjv_table_alloc(pjv_table *rows, size_t count)
{
    rows->items = pjv_alloc_array(count, sizeof(*rows->items));
    return !count || rows->items;
}

static bool table_append_n(pjv_table *rows, pjv_key key, const pjv_param *param,
                           pjv_value value, uint32_t write_threshold,
                           size_t group_size, size_t key_size, size_t string_size, bool copy_value)
{
    pjv_record row = { .key = key, .value = value, .write_threshold = write_threshold };
    if (param) {
        row.key = param->key;
    } else {
        if (key_size > SIZE_MAX - 2 || group_size > SIZE_MAX - 2 - key_size) {
            return false;
        }
        char *names = pjv_mem_alloc(group_size + key_size + 2);
        if (!names) {
            return false;
        }
        char *name = names + group_size + 1;
        memcpy(names, key.group, group_size);
        names[group_size] = '\0';
        memcpy(name, key.key, key_size);
        name[key_size] = '\0';
        row.key = (pjv_key){ names, name };
        row.owns_key = true;
    }
    if (copy_value && !own_value(&row.value, string_size)) {
        if (row.owns_key) {
            pjv_mem_free((void *)row.key.group);
        }
        return false;
    }
    rows->items[rows->count++] = row;
    return true;
}

bool pjv_table_append_n(pjv_table *rows, pjv_key key, const pjv_param *param,
                        pjv_value value, uint32_t write_threshold,
                        size_t group_size, size_t key_size, size_t string_size)
{
    return table_append_n(rows, key, param, value, write_threshold,
                          group_size, key_size, string_size, true);
}

bool pjv_table_append_owned_bytes_n(pjv_table *rows, pjv_key key, const pjv_param *param,
                                    pjv_bytes bytes, uint32_t write_threshold,
                                    size_t group_size, size_t key_size)
{
    pjv_value value = { .type = PJV_BYTES, .as.bytes = bytes };
    return table_append_n(rows, key, param, value, write_threshold, group_size, key_size, 0, false);
}

void pjv_table_release(pjv_table *drop, const pjv_table *keep)
{
    size_t j = 0;
    for (size_t i = 0; i < drop->count; ++i) {
        const pjv_record *row = &drop->items[i];
        const void *data = owned_data(&row->value);
        if (!row->owns_key && !data) {
            continue;
        }
        const pjv_record *shared = NULL;
        if (keep) {
            while (j < keep->count && pjv_key_compare(keep->items[j].key, row->key) < 0) {
                ++j;
            }
            if (j < keep->count && !pjv_key_compare(keep->items[j].key, row->key)) {
                shared = &keep->items[j];
            }
        }
        if (data && (!shared || shared->value.type != row->value.type ||
                     owned_data(&shared->value) != data)) {
            pjv_mem_free((void *)data);
        }
        if (row->owns_key && (!shared || shared->key.group != row->key.group)) {
            pjv_mem_free((void *)row->key.group);
        }
    }
    pjv_mem_free(drop->items);
    *drop = (pjv_table){0};
}

typedef struct {
    const pjv_table *old;
    const pjv_record *edits;
    size_t edit_count;
    size_t old_pos;
    size_t edit_pos;
} merge_cursor;

/* Both passes select rows with this cursor; an empty edit removes a row. */
static const pjv_record *next_merged_row(merge_cursor *cursor, const pjv_record **previous)
{
    while (cursor->old_pos < cursor->old->count || cursor->edit_pos < cursor->edit_count) {
        const pjv_record *old = cursor->old_pos < cursor->old->count ?
                                &cursor->old->items[cursor->old_pos] : NULL;
        const pjv_record *edit = cursor->edit_pos < cursor->edit_count ?
                                 &cursor->edits[cursor->edit_pos] : NULL;
        int cmp = !edit ? -1 : !old ? 1 : pjv_key_compare(old->key, edit->key);
        if (cmp <= 0) {
            ++cursor->old_pos;
        }
        *previous = cmp <= 0 ? old : NULL;
        if (cmp < 0) {
            return old;
        }
        ++cursor->edit_pos;
        if (pjv_record_has_data(edit)) {
            return edit;
        }
    }
    return NULL;
}

pjv_status pjv_table_stage(const pjv_table *old, const pjv_record *edits,
                          size_t count, pjv_table *next)
{
    const merge_cursor start = { .old = old, .edits = edits, .edit_count = count };
    merge_cursor cursor = start;
    const pjv_record *source, *previous;
    size_t length = 0;
    while (next_merged_row(&cursor, &previous)) {
        if (length == SIZE_MAX / sizeof(pjv_record)) {
            return PJV_NO_MEMORY;
        }
        ++length;
    }
    if (!pjv_table_alloc(next, length)) {
        return PJV_NO_MEMORY;
    }

    cursor = start;
    while ((source = next_merged_row(&cursor, &previous))) {
        pjv_record row = *source;
        if (source != previous && !pjv_record_own_edit(&row, previous)) {
            pjv_table_release(next, old);
            return PJV_NO_MEMORY;
        }
        next->items[next->count++] = row;
    }
    return PJV_OK;
}

static unsigned int row_bit(size_t index)
{
    return 1u << (index % CHAR_BIT);
}

static size_t retain_rows(const pjv_table *old, const pjv_key *keys, size_t count,
                          bool keep_listed, const unsigned char *marked, pjv_record *out)
{
    size_t retained = 0, j = 0;
    for (size_t i = 0; i < old->count; ++i) {
        const pjv_record *row = &old->items[i];
        bool listed = false;
        if (marked) {
            listed = (marked[i / CHAR_BIT] & row_bit(i)) != 0;
        } else {
            while (j < count) {
                int cmp = pjv_key_compare(keys[j], row->key);
                if (cmp >= 0) {
                    listed = !cmp;
                    break;
                }
                ++j;
            }
        }
        if (listed == keep_listed) {
            if (out) {
                out[retained] = *row;
            }
            ++retained;
        }
    }
    return retained;
}

pjv_status pjv_table_stage_revert(const pjv_table *old, pjv_revert_mode mode,
                                  const pjv_key *keys, size_t count, pjv_table *next, bool *changed)
{
    *changed = false;
    if (!old->count || (!count && mode == PJV_REVERT_LIST)) {
        return PJV_OK;
    }
    if (!count) {
        *changed = true;
        return PJV_OK;
    }

    size_t i = 1;
    while (i < count && pjv_key_compare(keys[i - 1], keys[i]) <= 0) {
        ++i;
    }
    unsigned char *marked = NULL;
    if (i < count) {
        size_t bytes = old->count / CHAR_BIT + (old->count % CHAR_BIT != 0);
        marked = pjv_mem_alloc(bytes);
        if (!marked) {
            return PJV_NO_MEMORY;
        }
        memset(marked, 0, bytes);
        for (i = 0; i < count; ++i) {
            const pjv_record *row = pjv_table_find(old, keys[i]);
            if (row) {
                size_t index = (size_t)(row - old->items);
                marked[index / CHAR_BIT] |= (unsigned char)row_bit(index);
            }
        }
    }
    bool keep_listed = mode == PJV_REVERT_EXCEPT_LIST;
    size_t retained = retain_rows(old, keys, count, keep_listed, marked, NULL);
    pjv_status status = PJV_OK;
    if (retained != old->count) {
        if (!pjv_table_alloc(next, retained)) {
            status = PJV_NO_MEMORY;
        } else {
            if (retained) {
                next->count = retain_rows(old, keys, count, keep_listed, marked, next->items);
            }
            *changed = true;
        }
    }
    pjv_mem_free(marked);
    return status;
}

/* Configuration index and effective values */

static int param_compare(const void *a, const void *b)
{
    return pjv_key_compare((*(const pjv_param *const *)a)->key,
                           (*(const pjv_param *const *)b)->key);
}

const pjv_param *pjv_state_find_param(const pjv_file_state *file, pjv_key key)
{
    const char *matched_group = key.group;
    size_t lo = 0, hi = file->config->param_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const pjv_param *param = pjv_state_param_at(file, mid);
        int cmp = compare_lookup_key(key, param->key, &matched_group);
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

static bool valid_param(const pjv_param *param, const char *validated_group)
{
    if (!pjv_has_key(param->key) ||
        (param->key.group != validated_group && !pjv_utf8_valid(param->key.group)) ||
        !pjv_utf8_valid(param->key.key) ||
        (param->type != PJV_BOOL && param->type != PJV_NUMBER &&
         param->type != PJV_STRING && param->type != PJV_BYTES)) {
        return false;
    }
    const pjv_bounds *bounds = param->bounds;
    if (((bounds || param->integer_only) && param->type != PJV_NUMBER) ||
        (bounds && (!isfinite(bounds->min) || !isfinite(bounds->max) || bounds->min > bounds->max))) {
        return false;
    }
    if (param->type == PJV_BYTES ?
        (!param->bytes_length || param->bytes_length > PJV_MAX_BYTES_LENGTH) : param->bytes_length != 0) {
        return false;
    }
    const pjv_value *value = &param->default_value;
    return value->type == PJV_NONE ||
           (value->type == param->type && pjv_value_valid(value) &&
            pjv_param_value_matches(param, value));
}

pjv_status pjv_state_prepare(pjv_file_state *file, const pjv_file_config *cfg)
{
    if (!pjv_has_text(cfg->path) || !pjv_has_text(cfg->default_id) ||
        !pjv_utf8_valid(cfg->default_id) || (cfg->name && !pjv_has_text(cfg->name)) ||
        (cfg->param_count && !cfg->params)) {
        return PJV_INVALID_ARGUMENT;
    }
    file->config = cfg;
    bool sorted = true;
    pjv_key previous = {0};
    for (size_t i = 0; i < cfg->param_count; ++i) {
        const pjv_param *param = &cfg->params[i];
        if (!valid_param(param, previous.group)) {
            return PJV_INVALID_ARGUMENT;
        }
        if (sorted && i && pjv_key_compare(previous, param->key) >= 0) {
            sorted = false;
        }
        previous = param->key;
    }
    if (sorted) {
        return PJV_OK;
    }
    file->order = pjv_alloc_array(cfg->param_count, sizeof(*file->order));
    if (!file->order) {
        return PJV_NO_MEMORY;
    }
    for (size_t i = 0; i < cfg->param_count; ++i) {
        file->order[i] = &cfg->params[i];
    }
    pjv_sort(file->order, cfg->param_count, sizeof(*file->order), param_compare);
    for (size_t i = 1; i < cfg->param_count; ++i) {
        if (!pjv_key_compare(file->order[i - 1]->key, file->order[i]->key)) {
            return PJV_INVALID_ARGUMENT;
        }
    }
    return PJV_OK;
}

void pjv_state_clear_disk_defaults(pjv_file_state *file)
{
    pjv_mem_free(file->disk_default_id);
    file->disk_default_id = NULL;
    pjv_table_release(&file->disk_defaults, NULL);
}

void pjv_state_release(pjv_file_state *file)
{
    pjv_state_clear_disk_defaults(file);
    pjv_table_release(&file->overrides, NULL);
    pjv_mem_free(file->order);
    *file = (pjv_file_state){0};
}

typedef struct {
    uint64_t high, low;
} defaults_hash;

static void hash_byte(defaults_hash *hash, unsigned byte)
{
    /* FNV-1a 128: multiply by 2^88 + 315 modulo 2^128, without wide integers. */
    const uint64_t low = hash->low ^ byte;
    const uint64_t a = (low & UINT32_MAX) * 315;
    const uint64_t b = (low >> 32) * 315 + (a >> 32);
    hash->low = (b << 32) | (a & UINT32_MAX);
    hash->high = hash->high * 315 + (b >> 32) + (low << 24);
}

static void hash_text(defaults_hash *hash, const char *text)
{
    const unsigned char *p = (const unsigned char *)text;
    do {
        hash_byte(hash, *p);
    } while (*p++);
}

static pjv_status hash_default(defaults_hash *hash, pjv_key key, pjv_value value)
{
    hash_text(hash, key.group);
    hash_text(hash, key.key);
    switch (value.type) {
    case PJV_BOOL:
        hash_byte(hash, 1);
        hash_byte(hash, value.as.boolean);
        break;
    case PJV_NUMBER: {
#if FLT_RADIX == 2
        int exponent = 0;
        double fraction = frexp(fabs(value.as.number), &exponent);
        hash_byte(hash, 2);
        hash_byte(hash, !!signbit(value.as.number));
        const uint64_t encoded = fraction == 0.0 ? 0 : (uint64_t)exponent;
        for (int shift = 56; shift >= 0; shift -= 8) {
            hash_byte(hash, (unsigned)((encoded >> shift) & 0xff));
        }
        /* Encode exact binary digits independent of double size and byte order. */
        while (fraction != 0.0) {
            fraction *= 256.0;
            const unsigned digit = (unsigned)fraction;
            hash_byte(hash, 1);
            hash_byte(hash, digit);
            fraction -= digit;
        }
        hash_byte(hash, 0);
        break;
#else
        return PJV_FORMAT_ERROR;
#endif
    }
    case PJV_STRING:
        hash_byte(hash, 3);
        hash_text(hash, value.as.string);
        break;
    case PJV_BYTES:
        hash_byte(hash, 4);
        hash_byte(hash, (unsigned)(value.as.bytes.length >> 8));
        hash_byte(hash, (unsigned)(value.as.bytes.length & 0xff));
        for (size_t i = 0; i < value.as.bytes.length; ++i) {
            hash_byte(hash, value.as.bytes.data[i]);
        }
        break;
    default:
        return PJV_FORMAT_ERROR;
    }
    return PJV_OK;
}

pjv_status pjv_state_defaults_uuid(const pjv_file_state *file, bool saved, char out[PJV_UUID_SIZE])
{
    defaults_hash hash = { UINT64_C(0x6c62272e07bb0142), UINT64_C(0x62b821756295c58d) };
    hash_text(&hash, "pjv-defaults-uuid-v1");
    const size_t count = saved ? file->disk_defaults.count : file->config->param_count;
    for (size_t i = 0; i < count; ++i) {
        const pjv_record *record = saved ? &file->disk_defaults.items[i] : NULL;
        const pjv_param *param = saved ? NULL : pjv_state_param_at(file, i);
        const pjv_value value = saved ? record->value : param->default_value;
        if (value.type != PJV_NONE) {
            const pjv_status status = hash_default(&hash, saved ? record->key : param->key, value);
            if (status != PJV_OK) {
                return status;
            }
        }
    }

    const char hex[] = "0123456789abcdef";
    size_t pos = 0;
    for (unsigned i = 0; i < 32; ++i) {
        if (i == 8 || i == 12 || i == 16 || i == 20) {
            out[pos++] = '-';
        }
        const uint64_t half = i < 16 ? hash.high : hash.low;
        unsigned digit = (unsigned)((half >> ((15 - i % 16) * 4)) & 0xf);
        if (i == 12) {
            digit = 8;
        } else if (i == 16) {
            digit = (digit & 3) | 8;
        }
        out[pos++] = hex[digit];
    }
    out[pos] = '\0';
    return PJV_OK;
}

bool pjv_state_has_key(const pjv_file_state *file, pjv_key key)
{
    return pjv_state_find_param(file, key) ||
           (file->disk_defaults.count && pjv_table_find(&file->disk_defaults, key)) ||
           (file->overrides.count && pjv_table_find(&file->overrides, key));
}

pjv_status pjv_state_get(const pjv_file_state *file, pjv_key key, pjv_value *out)
{
    const pjv_record *override = file->overrides.count ? pjv_table_find(&file->overrides, key) : NULL;
    if (override && override->value.type != PJV_NONE) {
        *out = override->value;
        return PJV_OK;
    }
    if (file->disk_defaults.count) {
        const pjv_record *def = pjv_table_find(&file->disk_defaults, key);
        if (def) {
            *out = def->value;
            return PJV_OK;
        }
    }
    const pjv_param *param = pjv_state_find_param(file, key);
    if (!file->disk_default_id && param && param->default_value.type != PJV_NONE) {
        *out = param->default_value;
        return PJV_OK;
    }
    return param || override ? PJV_NO_VALUE : PJV_NOT_FOUND;
}
