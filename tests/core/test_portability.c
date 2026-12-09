/**
 * @file test_portability.c
 * @brief Verify callback-based RAM storage and recovery from allocation failures.
 */
#include "pjv.h"
#include "test_allocator.h"
#include "test_check.h"

#if PJV_HOST_CONVERTER
#include <fenv.h>

#include "pjv_snapshot_convert.h"
#endif

#include <stdlib.h>
#include <string.h>

#define SNAPSHOT_PATH "flash:settings.bin"
#define RAM_CAPACITY 512

typedef union {
  max_align_t alignment;
  uint32_t tag;
} alloc_header;

static size_t alloc_budget = SIZE_MAX;
static size_t allocation_attempts;
static size_t live_allocations;

void* pjv_test_alloc(size_t size) {
  ++allocation_attempts;
  if (!alloc_budget || size > SIZE_MAX - sizeof(alloc_header)) {
    return NULL;
  }
  alloc_header* block = malloc(sizeof(*block) + size);
  if (!block) {
    return NULL;
  }
  if (alloc_budget != SIZE_MAX) {
    --alloc_budget;
  }
  block->tag = UINT32_C(0x504a5654);
  ++live_allocations;
  return block + 1;
}

void pjv_test_free(void* ptr) {
  alloc_header* block = (alloc_header*)ptr - 1;
  CHECK(live_allocations && block->tag == UINT32_C(0x504a5654));
  --live_allocations;
  free(block);
}

typedef struct {
  const char* path;
  char saved[RAM_CAPACITY];
  char scratch[RAM_CAPACITY + 1];
  size_t saved_size;
  size_t reads;
  size_t successful_reads;
  size_t releases;
  size_t writes;
  bool fail_read;
  bool fail_write;
} ram_file;

typedef struct {
  ram_file* files;
  size_t count;
  ram_file* leased;
} ram_store;

static ram_file* find_ram_file(ram_store* store, const char* path) {
  for (size_t i = 0; i < store->count; ++i) {
    if (!strcmp(store->files[i].path, path)) {
      return &store->files[i];
    }
  }
  return NULL;
}

static void set_ram_snapshot(ram_file* db, const void* data, size_t size) {
  CHECK(size <= sizeof(db->saved));
  memcpy(db->saved, data, size);
  db->saved_size = size;
}

static void check_ram_snapshot(const ram_file* db, const void* data, size_t size) {
  CHECK(db->saved_size == size && !memcmp(db->saved, data, size));
}

static pjv_status read_ram(void* user, const char* path, char** data, size_t* size) {
  ram_store* store = user;
  ram_file* db = find_ram_file(store, path);
  CHECK(db && !store->leased);
  ++db->reads;
  if (db->fail_read) {
    return PJV_STORAGE_ERROR;
  }
  if (!db->saved_size) {
    return PJV_NOT_FOUND;
  }
  *size = db->saved_size;
  memcpy(db->scratch, db->saved, *size);
  db->scratch[*size] = '!'; /* Binary reads do not promise a trailing NUL. */
  *data = db->scratch;
  store->leased = db;
  ++db->successful_reads;
  return PJV_OK;
}

static void release_ram(void* user, char* data, size_t size) {
  ram_store* store = user;
  ram_file* db = store->leased;
  CHECK(db && data == db->scratch);
  check_ram_snapshot(db, data, size);
  memset(data, 0, size + 1);
  store->leased = NULL;
  ++db->releases;
}

static void check_read_buffers(const ram_store* store) {
  CHECK(!store->leased);
  for (size_t i = 0; i < store->count; ++i) {
    CHECK(store->files[i].releases == store->files[i].successful_reads);
  }
}

static pjv_status replace_ram(void* user, const char* path, const char* data, size_t size) {
  ram_store* store = user;
  ram_file* db = find_ram_file(store, path);
  CHECK(db && !store->leased);
  ++db->writes;
  if (db->fail_write || size > sizeof(db->saved)) {
    return PJV_STORAGE_ERROR;
  }
  set_ram_snapshot(db, data, size);
  return PJV_OK;
}

static const char settings[] = "settings";
static const pjv_key route = {"app", "route"};
static const pjv_key enabled = {"app", "enabled"};
static const char invalid_snapshot[] = "{}";
static const unsigned char saved_snapshot[] = {
    'P', 'J', 'V',  'B',  1,    0,   0,   0,   1,   0,   0,   0, /* version, flags, reserved, format
                                                                  */
    3,   0,   'o',  'l',  'd',  1,   0,                          /* default ID, group count */
    3,   0,   'a',  'p',  'p',  2,   0,                          /* group name, row count */
    8,   0,   'p',  'r',  'e',  'v', 'i', 'o', 'u', 's', 1,   3, /* string default */
    11,  0,   'o',  'l',  'd',  '/', 'd', 'e', 'f', 'a', 'u', 'l', 't',
    5,   0,   'r',  'o',  'u',  't', 'e', 6,   3, /* explicit string and threshold */
    9,   0,   'o',  'l',  'd',  '/', 'v', 'a', 'l', 'u', 'e', 5,   0,
    0,   0,   0x4f, 0x4c, 0x77, 0xf3 /* CRC32 */
};
static const size_t saved_snapshot_size = sizeof(saved_snapshot);

static void check_route(const pjv* ctx, const char* expected) {
  char result[32];
  size_t size;
  EXPECT(pjv_get_string(ctx, (pjv_ref){settings, route}, result, sizeof(result), &size), PJV_OK);
  CHECK(size == strlen(expected) + 1 && !strcmp(result, expected));
}

static pjv* open_with_allocation_failures(const pjv_config* config, const ram_store* store) {
  const ram_file* last = &store->files[store->count - 1];
  const size_t start = allocation_attempts;
  pjv* ctx;
  EXPECT(pjv_open(config, &ctx), PJV_OK);
  const size_t attempts = allocation_attempts - start;
  check_read_buffers(store);
  pjv_close(ctx);
  CHECK(!live_allocations);

  bool failed_after_last_read = false;
  for (size_t budget = 0; budget < attempts; ++budget) {
    const size_t reads = last->successful_reads;
    alloc_budget = budget;
    pjv_status status = pjv_open(config, &ctx);
    alloc_budget = SIZE_MAX;
    check_read_buffers(store);
    EXPECT(status, PJV_NO_MEMORY);
    CHECK(!ctx && !live_allocations);
    failed_after_last_read |= last->successful_reads != reads;
  }
  CHECK(failed_after_last_read);
  EXPECT(pjv_open(config, &ctx), PJV_OK);
  check_read_buffers(store);
  return ctx;
}

static size_t write_with_failures(pjv* ctx, ram_file* db, pjv_status (*write)(pjv*),
                                  pjv_key watched, const char* expected) {
  size_t writes = db->writes, allocations = live_allocations;
  size_t size = db->saved_size;
  char before[sizeof(db->saved)];
  memcpy(before, db->saved, size);
  const pjv_ref ref = {settings, watched};
  pjv_value borrowed;
  EXPECT(pjv_get(ctx, ref, &borrowed), PJV_OK);
  CHECK(borrowed.type == PJV_STRING && !strcmp(borrowed.as.string, expected));

  const size_t start = allocation_attempts;
  db->fail_write = true;
  EXPECT(write(ctx), PJV_STORAGE_ERROR);
  db->fail_write = false;
  const size_t attempts = allocation_attempts - start;

  for (size_t budget = 0;; ++budget) {
    pjv_value current;
    CHECK(db->writes == writes + 1 && live_allocations == allocations);
    check_ram_snapshot(db, before, size);
    EXPECT(pjv_get(ctx, ref, &current), PJV_OK);
    CHECK(current.type == PJV_STRING && current.as.string == borrowed.as.string &&
          !strcmp(current.as.string, expected));
    if (budget == attempts) {
      break;
    }
    alloc_budget = budget;
    EXPECT(write(ctx), PJV_NO_MEMORY);
    alloc_budget = SIZE_MAX;
  }
  EXPECT(write(ctx), PJV_OK);
  CHECK(db->writes == writes + 2);
  return attempts;
}

static bool authorize(void* user, const char* file, const char* source) {
  size_t* calls = user;
  ++*calls;
  return !strcmp(file, settings) && source && !strcmp(source, "app");
}

static pjv_status reset_route(pjv* ctx) { return pjv_reset_threshold(ctx, settings, route); }

static pjv_status set_route(pjv* ctx) {
  return pjv_write_string(ctx, (pjv_ref){settings, route}, "app", "new/value");
}

static pjv_status sync_defaults(pjv* ctx) { return pjv_sync_defaults(ctx, settings); }

static pjv_status revert_route(pjv* ctx) {
  return pjv_revert(ctx, settings, PJV_REVERT_LIST, &route, 1);
}

static pjv_status write_restricted_settings(pjv* ctx) {
  const pjv_entry entries[] = {{{settings, route}, pjv_value_string("restricted")},
                               {{settings, enabled}, pjv_value_bool(true)}};
  return pjv_write_batch(ctx, "app", entries, sizeof(entries) / sizeof(entries[0]));
}

static pjv_status replace_restricted_settings(pjv* ctx) {
  const pjv_entry entries[] = {{{settings, enabled}, pjv_value_bool(true)},
                               {{settings, route}, pjv_value_string("replaced")}};
  return pjv_write_batch(ctx, "app", entries, sizeof(entries) / sizeof(entries[0]));
}

static void test_ram_storage(void) {
  ram_file db = {.path = SNAPSHOT_PATH};
  ram_store store = {.files = &db, .count = 1};
  const pjv_param params[] = {
      {.key = route, .type = PJV_STRING, .default_value = {PJV_STRING, {.string = "compiled"}}},
      {.key = enabled, .type = PJV_BOOL, .default_value = {PJV_BOOL, {.boolean = false}}}};
  pjv_file_config file = {.path = SNAPSHOT_PATH,
                          .default_id = "current",
                          .name = settings,
                          .params = params,
                          .param_count = sizeof(params) / sizeof(params[0])};
  const pjv_source source = {.name = "app", .level = 0};
  pjv_config config = {.file_list = {.ptr = &file, .count = 1},
                       .source_list = {.ptr = &source, .count = 1},
                       .storage = {.user = &store,
                                   .read_all = read_ram,
                                   .replace_atomic = replace_ram,
                                   .release_read = release_ram}};
  pjv* ctx;
  EXPECT(pjv_open(&config, &ctx), PJV_OK);
  CHECK(db.reads == 1 && !db.releases);
  const pjv_key keys[] = {route, enabled};
  const pjv_key missing = {"app", "missing"};
  alloc_budget = 0;
  CHECK(pjv_revert(ctx, settings, PJV_REVERT_LIST, keys, 2) == PJV_OK);
  CHECK(pjv_revert(ctx, settings, PJV_REVERT_EXCEPT_LIST, keys, 2) == PJV_OK);
  CHECK(pjv_revert(ctx, settings, PJV_REVERT_LIST, &missing, 1) == PJV_NOT_FOUND);
  CHECK(!db.writes);
  alloc_budget = SIZE_MAX;
  pjv_close(ctx);
  CHECK(!live_allocations);

  db.fail_read = true;
  EXPECT(pjv_open(&config, &ctx), PJV_STORAGE_ERROR);
  CHECK(!ctx && db.reads == 2 && !db.releases);
  db.fail_read = false;
  set_ram_snapshot(&db, invalid_snapshot, sizeof(invalid_snapshot) - 1);
  EXPECT(pjv_open(&config, &ctx), PJV_FORMAT_ERROR);
  CHECK(!ctx && db.reads == 3 && db.releases == 1 && !live_allocations);
  check_read_buffers(&store);

  set_ram_snapshot(&db, saved_snapshot, saved_snapshot_size);
  ctx = open_with_allocation_failures(&config, &store);
  alloc_budget = 0;
  check_route(ctx, "old/value");
  alloc_budget = SIZE_MAX;

  CHECK(set_route(ctx) == PJV_DENIED);
  write_with_failures(ctx, &db, reset_route, route, "old/value");
  check_route(ctx, "old/value");
  write_with_failures(ctx, &db, set_route, route, "old/value");

  const pjv_key previous = {"app", "previous"};
  write_with_failures(ctx, &db, sync_defaults, previous, "old/default");
  size_t size = 99;
  EXPECT(pjv_get_string(ctx, (pjv_ref){settings, previous}, NULL, 0, &size), PJV_NOT_FOUND);
  CHECK(size == 99);
  check_route(ctx, "new/value");
  write_with_failures(ctx, &db, revert_route, route, "new/value");
  check_route(ctx, "compiled");
  pjv_close(ctx);
  CHECK(!live_allocations);

  size_t auth_calls = 0;
  file.restricted_write = true;
  config.auth.cb = authorize;
  config.auth.user_ctx = &auth_calls;
  EXPECT(pjv_open(&config, &ctx), PJV_OK);
  check_read_buffers(&store);
  write_with_failures(ctx, &db, write_restricted_settings, route, "compiled");
  check_route(ctx, "restricted");
  pjv_close(ctx);
  CHECK(!live_allocations);

  EXPECT(pjv_open(&config, &ctx), PJV_OK);
  check_read_buffers(&store);
  check_route(ctx, "restricted");
  bool flag;
  const pjv_ref flag_ref = {settings, enabled};
  CHECK(pjv_get_bool(ctx, flag_ref, &flag) == PJV_OK && flag);

  pjv_entry sorted[] = {{flag_ref, pjv_value_bool(true)},
                        {{settings, route}, pjv_value_string("restricted")}};
  const pjv_key keep[] = {enabled, enabled, route};
  const size_t writes = db.writes, calls = auth_calls, attempts = allocation_attempts;
  alloc_budget = 0;
  EXPECT(pjv_write_batch(ctx, "app", sorted, 2), PJV_OK);
  EXPECT(pjv_revert(ctx, settings, PJV_REVERT_EXCEPT_LIST, keep, 3), PJV_OK);
  sorted[0].value = pjv_value_bool(false);
  sorted[1].value = pjv_value_bool(false);
  EXPECT(pjv_write_batch(ctx, "app", sorted, 2), PJV_VALIDATION_FAILED);
  CHECK(db.writes == writes && auth_calls == calls + 2 && allocation_attempts == attempts);
  CHECK(pjv_get_bool(ctx, flag_ref, &flag) == PJV_OK && flag);

  sorted[1].value = pjv_value_string("restricted");
  alloc_budget = 1;
  EXPECT(pjv_write_batch(ctx, "app", sorted, 2), PJV_OK);
  CHECK(db.writes == writes + 1 && auth_calls == calls + 3 && allocation_attempts == attempts + 1);
  CHECK(pjv_get_bool(ctx, flag_ref, &flag) == PJV_OK && !flag);
  alloc_budget = SIZE_MAX;
  CHECK(pjv_write_string(ctx, (pjv_ref){settings, route}, "app", "updated") == PJV_OK);
  check_route(ctx, "updated");

  const pjv_key unordered[] = {route, enabled, route};
  const size_t before_revert = db.writes, live = live_allocations;
  alloc_budget = 0;
  EXPECT(pjv_revert(ctx, settings, PJV_REVERT_EXCEPT_LIST, unordered, 3), PJV_NO_MEMORY);
  CHECK(db.writes == before_revert && live_allocations == live);
  check_route(ctx, "updated");
  alloc_budget = 1;
  EXPECT(pjv_revert(ctx, settings, PJV_REVERT_EXCEPT_LIST, unordered, 3), PJV_OK);
  CHECK(db.writes == before_revert && live_allocations == live);
  alloc_budget = SIZE_MAX;

  /* The edits, the new string and the BIN allocate; the table does not. */
  CHECK(write_with_failures(ctx, &db, replace_restricted_settings, route, "updated") == 3);
  check_route(ctx, "replaced");
  CHECK(pjv_get_bool(ctx, flag_ref, &flag) == PJV_OK && flag);
  pjv_close(ctx);
  CHECK(!live_allocations);
  EXPECT(pjv_open(&config, &ctx), PJV_OK);
  check_route(ctx, "replaced");
  CHECK(pjv_get_bool(ctx, flag_ref, &flag) == PJV_OK && flag);
  pjv_close(ctx);
  CHECK(!live_allocations);
}

static pjv_status read_allocated_ram(void* user, const char* path, char** data, size_t* size) {
  ram_file* db = find_ram_file(user, path);
  CHECK(db && db->saved_size);
  char* copy = pjv_test_alloc(db->saved_size);
  if (!copy) {
    return PJV_NO_MEMORY;
  }
  memcpy(copy, db->saved, db->saved_size);
  *data = copy;
  *size = db->saved_size;
  ++db->successful_reads;
  return PJV_OK;
}

static void test_default_read_release(void) {
  ram_file db = {.path = SNAPSHOT_PATH};
  ram_store store = {.files = &db, .count = 1};
  const pjv_param param = {.key = route, .type = PJV_STRING};
  const pjv_file_config file = {.path = SNAPSHOT_PATH,
                                .name = settings,
                                .default_id = "current",
                                .params = &param,
                                .param_count = 1};
  const pjv_config config = {.file_list = {.ptr = &file, .count = 1},
                             .storage = {.user = &store,
                                         .read_all = read_allocated_ram,
                                         .replace_atomic = replace_ram,
                                         .release_read = pjv_release_read_default}};
  pjv* ctx;
  set_ram_snapshot(&db, saved_snapshot, saved_snapshot_size);
  EXPECT(pjv_open(&config, &ctx), PJV_OK);
  check_route(ctx, "old/value");
  pjv_close(ctx);
  CHECK(db.successful_reads == 1 && !live_allocations);

  set_ram_snapshot(&db, invalid_snapshot, sizeof(invalid_snapshot) - 1);
  EXPECT(pjv_open(&config, &ctx), PJV_FORMAT_ERROR);
  CHECK(!ctx && db.successful_reads == 2 && !live_allocations && !db.writes);
}

static void test_partial_open_cleanup(void) {
  static const char second_path[] = "flash:backup.bin";
  const pjv_param param = {.key = route, .type = PJV_STRING};
  const pjv_file_config files[] = {
      {.path = SNAPSHOT_PATH,
       .name = settings,
       .default_id = "current",
       .params = &param,
       .param_count = 1},
      {.path = second_path, .default_id = "current", .params = &param, .param_count = 1}};
  ram_file db[] = {{.path = SNAPSHOT_PATH}, {.path = second_path}};
  ram_store store = {.files = db, .count = sizeof(db) / sizeof(db[0])};
  const pjv_config config = {.file_list = {.ptr = files, .count = sizeof(files) / sizeof(files[0])},
                             .storage = {.user = &store,
                                         .read_all = read_ram,
                                         .replace_atomic = replace_ram,
                                         .release_read = release_ram}};
  set_ram_snapshot(&db[0], saved_snapshot, saved_snapshot_size);
  set_ram_snapshot(&db[1], invalid_snapshot, sizeof(invalid_snapshot) - 1);

  pjv* ctx;
  EXPECT(pjv_open(&config, &ctx), PJV_FORMAT_ERROR);
  CHECK(!ctx && !live_allocations);
  CHECK(db[0].releases == 1 && db[1].releases == 1);
  check_read_buffers(&store);

  db[1].fail_read = true;
  EXPECT(pjv_open(&config, &ctx), PJV_STORAGE_ERROR);
  CHECK(!ctx && !live_allocations);
  CHECK(db[0].releases == 2 && db[1].reads == 2 && db[1].releases == 1);
  check_read_buffers(&store);
  check_ram_snapshot(&db[0], saved_snapshot, saved_snapshot_size);
  check_ram_snapshot(&db[1], invalid_snapshot, sizeof(invalid_snapshot) - 1);

  db[1].fail_read = false;
  set_ram_snapshot(&db[1], saved_snapshot, saved_snapshot_size);
  ctx = open_with_allocation_failures(&config, &store);
  check_route(ctx, "old/value");
  char value[sizeof("old/value")];
  size_t size;
  EXPECT(pjv_get_string(ctx, (pjv_ref){second_path, route}, value, sizeof(value), &size), PJV_OK);
  pjv_close(ctx);
  CHECK(size == sizeof(value) && !strcmp(value, "old/value"));
  CHECK(!live_allocations && !db[0].writes && !db[1].writes);
  check_ram_snapshot(&db[0], saved_snapshot, saved_snapshot_size);
  check_ram_snapshot(&db[1], saved_snapshot, saved_snapshot_size);
}

#if PJV_HOST_CONVERTER
static char* convert_with_failures(pjv_snapshot_format source, pjv_snapshot_format target,
                                   const char* input, size_t input_size, size_t* size) {
  char* result;
  const size_t live = live_allocations, start = allocation_attempts;
  EXPECT(pjv_snapshot_convert(source, target, input, input_size, &result, size), PJV_OK);
  const size_t attempts = allocation_attempts - start;
  CHECK(attempts && live_allocations == live + 1);
  for (size_t budget = 0; budget < attempts; ++budget) {
    char sentinel, *out = &sentinel;
    size_t out_size = SIZE_MAX;
    alloc_budget = budget;
    pjv_status status = pjv_snapshot_convert(source, target, input, input_size, &out, &out_size);
    alloc_budget = SIZE_MAX;
    EXPECT(status, PJV_NO_MEMORY);
    CHECK(out == &sentinel && out_size == SIZE_MAX && live_allocations == live + 1);
  }
  return result;
}

static void test_conversion_allocation_failures(void) {
  size_t json_size, bin_size;
  char* json = convert_with_failures(PJV_SNAPSHOT_BIN, PJV_SNAPSHOT_JSON,
                                     (const char*)saved_snapshot, saved_snapshot_size, &json_size);
  char* bin =
      convert_with_failures(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_BIN, json, json_size, &bin_size);
  CHECK(bin_size == saved_snapshot_size && !memcmp(bin, saved_snapshot, bin_size));
#if defined(FE_TONEAREST) && defined(FE_UPWARD)
  const int previous_rounding = fegetround();
  CHECK(previous_rounding == FE_TONEAREST);
  CHECK(fesetround(FE_UPWARD) == 0);
  char sentinel, *out = &sentinel;
  size_t out_size = SIZE_MAX;
  EXPECT(
      pjv_snapshot_convert(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_BIN, json, json_size, &out, &out_size),
      PJV_FORMAT_ERROR);
  CHECK(out == &sentinel && out_size == SIZE_MAX && fegetround() == FE_UPWARD);
  EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_BIN, PJV_SNAPSHOT_JSON, bin, bin_size, &out, &out_size),
         PJV_FORMAT_ERROR);
  CHECK(out == &sentinel && out_size == SIZE_MAX && fegetround() == FE_UPWARD);
  CHECK(fesetround(previous_rounding) == 0);
#endif
  pjv_snapshot_convert_free(bin);
  pjv_snapshot_convert_free(json);
  CHECK(!live_allocations);
}
#endif

int main(void) {
  test_ram_storage();
  test_default_read_release();
  test_partial_open_cleanup();
#if PJV_HOST_CONVERTER
  test_conversion_allocation_failures();
#endif
  return EXIT_SUCCESS;
}
