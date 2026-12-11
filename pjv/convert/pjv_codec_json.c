/**
 * @file pjv_codec_json.c
 * @brief Parse and serialize JSON snapshots for the host-side converter.
 */
#include "pjv_codec_json.h"

#if PJV_HOST_CONVERTER || defined(PJV_BUILD_HOST_TOOL)
#include <fenv.h>
#include <limits.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pjv_codec.h"
#include "pjv_mem.h"
#include "pjv_yyjson.h"

static bool json_numeric_environment(void) {
#ifdef FE_TONEAREST
  if (fegetround() != FE_TONEAREST) {
    return false;
  }
#endif
  return !strcmp(localeconv()->decimal_point, ".");
}

static void sort_rows_if_needed(pjv_table* table) {
  for (size_t i = 1; i < table->count; ++i) {
    if (pjv_key_compare(table->items[i - 1].key, table->items[i].key) > 0) {
      qsort(table->items, table->count, sizeof(*table->items), pjv_record_compare);
      return;
    }
  }
}

static bool json_space(unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

/* The parser has already validated the JSON number grammar. Removing the
   coefficient's trailing zeros reduces the integer test to its decimal scale. */
static bool decode_uint32(const char* first, const char* end, uint32_t* out) {
  bool negative = *first == '-';
  const char* p = first + negative;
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

static bool json_uint32(const yyjson_val* value, uint32_t* out) {
  const char* token = yyjson_get_raw(value);
  return token && decode_uint32(token, token + yyjson_get_len(value), out);
}

static pjv_status snapshot_frame(const char* json, size_t size) {
  if (!json || !size || size == SIZE_MAX) {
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

static int hex_digit(unsigned char c) {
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

static int hex_byte(const char* hex) {
  int high = hex_digit((unsigned char)hex[0]);
  int low = hex_digit((unsigned char)hex[1]);
  return high < 0 || low < 0 ? -1 : high * 16 + low;
}

static bool validate_json_bytes(const yyjson_val* object) {
  const yyjson_val* bytes = yyjson_obj_get(object, "bytes");
  const char* hex = yyjson_get_str(bytes);
  size_t size = yyjson_get_len(bytes);
  size_t length = size / 2;
  if (!hex || yyjson_obj_size(object) != 1 || !length || size % 2 ||
      length > PJV_MAX_BYTES_LENGTH) {
    return false;
  }
  for (size_t i = 0; i < length; ++i) {
    if (hex_byte(hex + 2 * i) < 0) {
      return false;
    }
  }
  return true;
}

static pjv_value decode_scalar(const yyjson_val* json) {
  if (yyjson_is_bool(json)) {
    return (pjv_value){.type = PJV_BOOL, .as.boolean = yyjson_get_bool(json)};
  }
  if (yyjson_is_str(json)) {
    return (pjv_value){.type = PJV_STRING, .as.string = yyjson_get_str(json)};
  }
  const char* token = yyjson_get_raw(json);
  if (token) {
    /* RAW preserves both the number's full decimal text and the sign of -0. */
    return (pjv_value){.type = PJV_NUMBER, .as.number = strtod(token, NULL)};
  }
  return (pjv_value){0};
}

static bool validate_json_value(const yyjson_val* json) {
  if (!json) {
    return true;
  }
  if (yyjson_is_obj(json)) {
    return validate_json_bytes(json);
  }
  pjv_value value = decode_scalar(json);
  return value.type == PJV_STRING
             ? pjv_utf8_valid_n(value.as.string, yyjson_get_len(json))
             : pjv_value_valid(&value);
}

/* Only called after the validation pass; allocate bytes directly for the table. */
static bool append_json_record(pjv_table* rows, pjv_key key, const yyjson_val* json,
                               size_t group_size, size_t key_size, uint32_t write_threshold) {
  if (!yyjson_is_obj(json)) {
    return pjv_table_append_n(rows, key, NULL, decode_scalar(json), write_threshold, group_size,
                              key_size, yyjson_is_str(json) ? yyjson_get_len(json) : 0);
  }
  const yyjson_val* bytes = yyjson_obj_get(json, "bytes");
  const char* hex = yyjson_get_str(bytes);
  size_t length = yyjson_get_len(bytes) / 2;
  uint8_t* data = pjv_mem_alloc(length);
  if (!data) {
    return false;
  }
  for (size_t i = 0; i < length; ++i) {
    data[i] = (uint8_t)hex_byte(hex + 2 * i);
  }
  if (!pjv_table_append_owned_bytes_n(rows, key, NULL, (pjv_bytes){data, length}, write_threshold,
                                      group_size, key_size)) {
    pjv_mem_free(data);
    return false;
  }
  return true;
}

static int compare_names(const void* a, const void* b) {
  return strcmp(*(const char* const*)a, *(const char* const*)b);
}

static pjv_status validate_member_names(const yyjson_val* object) {
  if (!yyjson_is_obj(object)) {
    return PJV_FORMAT_ERROR;
  }
  yyjson_obj_iter iter = yyjson_obj_iter_with(object);
  const char* previous = NULL;
  bool sorted = true;
  yyjson_val* key;
  while ((key = yyjson_obj_iter_next(&iter))) {
    const char* name = yyjson_get_str(key);
    size_t length = yyjson_get_len(key);
    if (!length || memchr(name, '\0', length)) {
      return PJV_FORMAT_ERROR;
    }
    int cmp = previous ? strcmp(previous, name) : -1;
    if (!cmp) {
      return PJV_FORMAT_ERROR;
    }
    sorted &= cmp < 0;
    previous = name;
  }
  if (sorted) {
    return PJV_OK;
  }

  size_t count = yyjson_obj_size(object);
  const char** names = pjv_alloc_array(count, sizeof(*names));
  if (!names) {
    return PJV_NO_MEMORY;
  }
  iter = yyjson_obj_iter_with(object);
  for (size_t i = 0; i < count; ++i) {
    names[i] = yyjson_get_str(yyjson_obj_iter_next(&iter));
  }
  pjv_sort(names, count, sizeof(*names), compare_names);
  pjv_status status = PJV_OK;
  for (size_t i = 1; i < count; ++i) {
    if (!strcmp(names[i - 1], names[i])) {
      status = PJV_FORMAT_ERROR;
      break;
    }
  }
  pjv_mem_free(names);
  return status;
}

/* A NULL counts means the JSON structure and value encodings were already validated. */
static pjv_status decode_rows(pjv_file_state* file, const yyjson_val* groups, load_counts* counts) {
  yyjson_obj_iter group_iter = yyjson_obj_iter_with(groups);
  yyjson_val* group;
  while ((group = yyjson_obj_iter_next(&group_iter))) {
    const yyjson_val* params = yyjson_obj_iter_get_val(group);
    if (counts) {
      pjv_status status = validate_member_names(params);
      if (status != PJV_OK) {
        return status;
      }
    }
    size_t group_size = yyjson_get_len(group);
    yyjson_obj_iter param_iter = yyjson_obj_iter_with(params);
    yyjson_val* name;
    while ((name = yyjson_obj_iter_next(&param_iter))) {
      pjv_key key = {yyjson_get_str(group), yyjson_get_str(name)};
      size_t key_size = yyjson_get_len(name);
      const yyjson_val* entry = yyjson_obj_iter_get_val(name);
      const yyjson_val* def = yyjson_obj_get(entry, "default");
      const yyjson_val* explicit = yyjson_obj_get(entry, "explicit");
      const yyjson_val* saved_threshold = yyjson_obj_get(entry, "threshold");
      if (counts) {
        size_t fields = (def ? 1u : 0u) + (explicit ? 1u : 0u) + (saved_threshold ? 1u : 0u);
        if (!fields || fields != yyjson_obj_size(entry)) {
          return PJV_FORMAT_ERROR;
        }
      }
      uint32_t write_threshold = 0;
      if (saved_threshold && !json_uint32(saved_threshold, &write_threshold)) {
        return PJV_FORMAT_ERROR;
      }
      bool has_override = explicit || write_threshold;
      if (counts) {
        if (!validate_json_value(def) || !validate_json_value(explicit)) {
          return PJV_FORMAT_ERROR;
        }
        counts->defaults += def != NULL;
        counts->overrides += has_override;
      } else if ((def && !append_json_record(&file->disk_defaults, key, def, group_size, key_size,
                                             0)) ||
                 (has_override && !append_json_record(&file->overrides, key, explicit, group_size,
                                                     key_size, write_threshold))) {
        return PJV_NO_MEMORY;
      }
    }
  }
  return PJV_OK;
}

static pjv_status decode_snapshot(pjv_file_state* file, const yyjson_val* root) {
  const yyjson_val* groups = yyjson_obj_get(root, "groups");
  const yyjson_val* id_value = yyjson_obj_get(root, "default_id");
  const char* id = yyjson_get_str(id_value);
  size_t id_size = yyjson_get_len(id_value);
  uint32_t format;
  if (yyjson_obj_size(root) != 3 || !json_uint32(yyjson_obj_get(root, "format"), &format) ||
      format != PJV_FORMAT_V1 || !id || !id_size || !pjv_utf8_valid_n(id, id_size)) {
    return PJV_FORMAT_ERROR;
  }
  pjv_status status = validate_member_names(groups);
  if (status != PJV_OK) {
    return status;
  }
  load_counts counts = {0};
  status = decode_rows(file, groups, &counts);
  if (status != PJV_OK) {
    return status;
  }
  file->disk_default_id = pjv_copy_string_n(id, id_size);
  if (!file->disk_default_id || !pjv_table_alloc(&file->disk_defaults, counts.defaults) ||
      !pjv_table_alloc(&file->overrides, counts.overrides)) {
    return PJV_NO_MEMORY;
  }
  if (counts.defaults || counts.overrides) {
    status = decode_rows(file, groups, NULL);
    if (status != PJV_OK) {
      return status;
    }
    sort_rows_if_needed(&file->disk_defaults);
    sort_rows_if_needed(&file->overrides);
  }
  return PJV_OK;
}

pjv_status pjv_json_decode(pjv_file_state* file, const char* json, size_t size) {
  if (!json_numeric_environment()) {
    return PJV_FORMAT_ERROR;
  }
  pjv_status status = snapshot_frame(json, size);
  if (status != PJV_OK) {
    return status;
  }
  yyjson_read_err error;
  yyjson_doc* doc = yyjson_read_opts((char*)json, size, YYJSON_READ_NUMBER_AS_RAW,
                                     &pjv_yyjson_allocator, &error);
  if (!doc) {
    return error.code == YYJSON_READ_ERROR_MEMORY_ALLOCATION ? PJV_NO_MEMORY : PJV_FORMAT_ERROR;
  }
  status = decode_snapshot(file, yyjson_doc_get_root(doc));
  yyjson_doc_free(doc);
  return status;
}

/* Snapshot encoding */

static yyjson_mut_val* create_object(yyjson_mut_doc* doc, yyjson_mut_val* parent,
                                     const char* name) {
  yyjson_mut_val* key = yyjson_mut_str(doc, name);
  yyjson_mut_val* object = yyjson_mut_obj(doc);
  return yyjson_mut_obj_add(parent, key, object) ? object : NULL;
}

static pjv_status encode_bytes(yyjson_mut_doc* doc, yyjson_mut_val* entry, const char* layer,
                               pjv_bytes bytes) {
  static const char digits[] = "0123456789abcdef";
  if (!bytes.data || !bytes.length || bytes.length > PJV_MAX_BYTES_LENGTH ||
      bytes.length > (SIZE_MAX - 1) / 2) {
    return PJV_FORMAT_ERROR;
  }
  yyjson_mut_val* object = create_object(doc, entry, layer);
  if (!object) {
    return PJV_NO_MEMORY;
  }
  size_t size = 2 * bytes.length;
  char* hex = pjv_mem_alloc(size);
  if (!hex) {
    return PJV_NO_MEMORY;
  }
  for (size_t i = 0; i < bytes.length; ++i) {
    hex[2 * i] = digits[bytes.data[i] >> 4];
    hex[2 * i + 1] = digits[bytes.data[i] & 0x0f];
  }
  bool added = yyjson_mut_obj_add_strncpy(doc, object, "bytes", hex, size);
  pjv_mem_free(hex);
  return added ? PJV_OK : PJV_NO_MEMORY;
}

static pjv_status encode_value(yyjson_mut_doc* doc, yyjson_mut_val* entry, const char* layer,
                               pjv_value value) {
  bool added;
  switch (value.type) {
    case PJV_NONE:
      return PJV_OK;
    case PJV_BOOL:
      added = yyjson_mut_obj_add_bool(doc, entry, layer, value.as.boolean);
      break;
    case PJV_NUMBER: {
      /* Keep the previous converter's spelling, including -0 and integral doubles. */
      char token[32];
      int length = snprintf(token, sizeof(token), "%.17g", value.as.number);
      if (length <= 0 || (size_t)length >= sizeof(token)) {
        return PJV_FORMAT_ERROR;
      }
      yyjson_mut_val* key = yyjson_mut_str(doc, layer);
      yyjson_mut_val* number = yyjson_mut_rawncpy(doc, token, (size_t)length);
      added = yyjson_mut_obj_add(entry, key, number);
      break;
    }
    case PJV_STRING:
      added = yyjson_mut_obj_add_str(doc, entry, layer, value.as.string);
      break;
    case PJV_BYTES:
      return encode_bytes(doc, entry, layer, value.as.bytes);
    default:
      return PJV_FORMAT_ERROR;
  }
  return added ? PJV_OK : PJV_NO_MEMORY;
}

static pjv_status encode_entry(yyjson_mut_doc* doc, yyjson_mut_val* group,
                               const pjv_record* def, const pjv_record* over) {
  yyjson_mut_val* entry = create_object(doc, group, (def ? def : over)->key.key);
  if (!entry) {
    return PJV_NO_MEMORY;
  }
  pjv_status status = def ? encode_value(doc, entry, "default", def->value) : PJV_OK;
  if (status == PJV_OK && over) {
    status = encode_value(doc, entry, "explicit", over->value);
    if (status == PJV_OK && over->write_threshold &&
        !yyjson_mut_obj_add_uint(doc, entry, "threshold", over->write_threshold)) {
      status = PJV_NO_MEMORY;
    }
  }
  return status;
}

static pjv_table take_group(pjv_table* rows) {
  pjv_table group = {.items = rows->items, .count = 1};
  while (group.count < rows->count &&
         !strcmp(rows->items[0].key.group, rows->items[group.count].key.group)) {
    ++group.count;
  }
  rows->items += group.count;
  rows->count -= group.count;
  return group;
}

static pjv_status encode_group(yyjson_mut_doc* doc, yyjson_mut_val* groups, const char* name,
                               pjv_table defaults, pjv_table overrides) {
  yyjson_mut_val* group = create_object(doc, groups, name);
  if (!group) {
    return PJV_NO_MEMORY;
  }
  size_t o = 0;
  for (size_t d = 0; d < defaults.count; ++d) {
    const pjv_record* def = &defaults.items[d];
    while (o < overrides.count && strcmp(overrides.items[o].key.key, def->key.key) < 0) {
      ++o;
    }
    const pjv_record* over = o < overrides.count &&
                                     !strcmp(overrides.items[o].key.key, def->key.key)
                                 ? &overrides.items[o++]
                                 : NULL;
    pjv_status status = encode_entry(doc, group, def, over);
    if (status != PJV_OK) {
      return status;
    }
  }
  size_t d = 0;
  for (o = 0; o < overrides.count; ++o) {
    const pjv_record* over = &overrides.items[o];
    while (d < defaults.count && strcmp(defaults.items[d].key.key, over->key.key) < 0) {
      ++d;
    }
    if (d == defaults.count || strcmp(defaults.items[d].key.key, over->key.key)) {
      pjv_status status = encode_entry(doc, group, NULL, over);
      if (status != PJV_OK) {
        return status;
      }
    }
  }
  return PJV_OK;
}

static pjv_status encode_rows(yyjson_mut_doc* doc, yyjson_mut_val* groups,
                              const pjv_file_state* file) {
  /* Keep the legacy JSON order: groups and keys with defaults come first. */
  pjv_table defaults = file->disk_defaults;
  pjv_table overrides = file->overrides;
  while (defaults.count) {
    pjv_table group = take_group(&defaults);
    const char* name = group.items[0].key.group;
    while (overrides.count && strcmp(overrides.items[0].key.group, name) < 0) {
      (void)take_group(&overrides);
    }
    pjv_table matching = {0};
    if (overrides.count && !strcmp(overrides.items[0].key.group, name)) {
      matching = take_group(&overrides);
    }
    pjv_status status = encode_group(doc, groups, name, group, matching);
    if (status != PJV_OK) {
      return status;
    }
  }
  defaults = file->disk_defaults;
  overrides = file->overrides;
  while (overrides.count) {
    pjv_table group = take_group(&overrides);
    const char* name = group.items[0].key.group;
    while (defaults.count && strcmp(defaults.items[0].key.group, name) < 0) {
      (void)take_group(&defaults);
    }
    if (!defaults.count || strcmp(defaults.items[0].key.group, name)) {
      pjv_status status = encode_group(doc, groups, name, (pjv_table){0}, group);
      if (status != PJV_OK) {
        return status;
      }
    }
  }
  return PJV_OK;
}

static pjv_status serialize_snapshot(const yyjson_mut_doc* doc, char** json, size_t* size) {
  yyjson_write_err error;
  size_t length;
  char* text = yyjson_mut_write_opts(doc, YYJSON_WRITE_ESCAPE_SLASHES, &pjv_yyjson_allocator,
                                      &length, &error);
  if (!text) {
    return error.code == YYJSON_WRITE_ERROR_MEMORY_ALLOCATION ? PJV_NO_MEMORY : PJV_FORMAT_ERROR;
  }
  if (length >= INT_MAX) {
    pjv_mem_free(text);
    return PJV_FORMAT_ERROR;
  }
  *json = text;
  *size = length;
  return PJV_OK;
}

pjv_status pjv_json_encode(const pjv_file_state* file, char** json, size_t* size) {
  if (!json_numeric_environment()) {
    return PJV_FORMAT_ERROR;
  }
  yyjson_mut_doc* doc = yyjson_mut_doc_new(&pjv_yyjson_allocator);
  if (!doc) {
    return PJV_NO_MEMORY;
  }
  yyjson_mut_val* root = yyjson_mut_obj(doc);
  yyjson_mut_doc_set_root(doc, root);
  pjv_status status = PJV_NO_MEMORY;
  if (root && yyjson_mut_obj_add_uint(doc, root, "format", PJV_FORMAT_V1) &&
      yyjson_mut_obj_add_str(doc, root, "default_id", file->disk_default_id)) {
    yyjson_mut_val* groups = create_object(doc, root, "groups");
    if (groups) {
      status = encode_rows(doc, groups, file);
      if (status == PJV_OK) {
        status = serialize_snapshot(doc, json, size);
      }
    }
  }
  yyjson_mut_doc_free(doc);
  return status;
}
#endif
