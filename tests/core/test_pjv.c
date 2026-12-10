/**
 * @file test_pjv.c
 * @brief Test the parameter API, write rules, value constraints, and snapshot handling.
 */
#include "pjv.h"
#include "test_check.h"

#if PJV_HOST_CONVERTER
#include "pjv_snapshot_convert.h"
#endif

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define APP "app.bin"
#define FACTORY "factory.bin"

static const pjv_key VOLUME = {"audio", "volume"};
static const pjv_key TITLE = {"audio", "title"};
static const pjv_key DIAL = {"audio", "dial"};
static const pjv_key SERIAL = {"device", "serial"};

static const pjv_param app_params[] = {
    {.key = {"audio", "volume"},
     .type = PJV_NUMBER,
     .default_value = {PJV_NUMBER, {.number = 5}},
     .bounds = &(const pjv_bounds){.min = 0, .max = 10}},
    {.key = {"audio", "title"},
     .type = PJV_STRING,
     .default_value = {PJV_STRING, {.string = "built-in"}}},
    {.key = {"audio", "dial"}, .type = PJV_NUMBER, .default_value = {PJV_NUMBER, {.number = 0.2}}},
    {.key = {"screen.v1", "volume"}, .type = PJV_BOOL, .default_value = {PJV_BOOL, {.boolean = true}}},
    {.key = {"audio", "unset"}, .type = PJV_STRING}};
static const pjv_param factory_params[] = {
    {.key = {"device", "serial"},
     .type = PJV_STRING,
     .default_value = {PJV_STRING, {.string = "unprovisioned"}}},
    {.key = {"device", "enabled"}, .type = PJV_BOOL, .default_value = {PJV_BOOL, {.boolean = false}}}};
static const pjv_file_config files[] = {{.path = APP,
                                         .default_id = "app-defaults-a",
                                         .params = app_params,
                                         .param_count = COUNT(app_params)},
                                        {.path = FACTORY,
                                         .restricted_write = true,
                                         .default_id = "factory-defaults-a",
                                         .params = factory_params,
                                         .param_count = COUNT(factory_params)}};
static const pjv_source sources[] = {
    {.name = "worker", .level = 0}, {.name = "service", .level = 5}, {.name = "admin", .level = 9}};

typedef struct {
  char* data[2];
  size_t sizes[2];
  size_t reads[2];
  size_t attempts[2];
  size_t writes[2];
  bool fail_read;
  bool fail_write;
  bool allow_restricted;
  size_t auth_calls;
} store;

static size_t slot(const char* path) {
  CHECK(!strcmp(path, APP) || !strcmp(path, FACTORY));
  return !strcmp(path, FACTORY) ? 1u : 0u;
}

static void put_bytes(store* db, size_t i, const char* bytes, size_t size) {
  char* copy = NULL;
  if (bytes) {
    copy = malloc(size + 1);
    CHECK(copy);
    memcpy(copy, bytes, size);
    copy[size] = '\0';
  }
  free(db->data[i]);
  db->data[i] = copy;
  db->sizes[i] = bytes ? size : 0;
}

static void dispose(store* db) {
  put_bytes(db, 0, NULL, 0);
  put_bytes(db, 1, NULL, 0);
}

static pjv_status read_memory(void* user, const char* path, char** data, size_t* size) {
  store* db = user;
  size_t i = slot(path);
  ++db->reads[i];
  if (db->fail_read) {
    return PJV_STORAGE_ERROR;
  }
  if (!db->data[i]) {
    return PJV_NOT_FOUND;
  }
  *size = db->sizes[i];
  *data = malloc(*size + 1);
  CHECK(*data);
  memcpy(*data, db->data[i], *size + 1);
  return PJV_OK;
}

static void release_memory(void* user, char* data, size_t size) {
  (void)user;
  (void)size;
  free(data);
}

static pjv_status replace_memory(void* user, const char* path, const char* data, size_t size) {
  store* db = user;
  size_t i = slot(path);
  ++db->attempts[i];
  if (db->fail_write) {
    return PJV_STORAGE_ERROR;
  }
  put_bytes(db, i, data, size);
  ++db->writes[i];
  return PJV_OK;
}

static bool allow_write(void* user, const char* file, const char* source) {
  store* db = user;
  CHECK(file && *file && source && *source);
  ++db->auth_calls;
  return db->allow_restricted;
}

static pjv_config config_for(store* db, size_t file_count) {
  return (pjv_config){.file_list = {.ptr = files, .count = file_count},
                      .source_list = {.ptr = sources, .count = COUNT(sources)},
                      .storage = {.user = db,
                                  .read_all = read_memory,
                                  .replace_atomic = replace_memory,
                                  .release_read = release_memory},
                      .auth = {.cb = allow_write, .user_ctx = db}};
}

static pjv* open_config(const pjv_config* config) {
  pjv* ctx;
  EXPECT(pjv_open(config, &ctx), PJV_OK);
  CHECK(ctx);
  return ctx;
}

static pjv_status set_number(pjv* ctx, const char* file, pjv_key key, const char* source,
                             double n) {
  return pjv_write_number(ctx, (pjv_ref){file, key}, source, n);
}

static pjv_status set_string(pjv* ctx, const char* file, pjv_key key, const char* source,
                             const char* s) {
  return pjv_write_string(ctx, (pjv_ref){file, key}, source, s);
}

static void number_is(const pjv* ctx, const char* file, pjv_key key, double n) {
  double value;
  EXPECT(pjv_get_number(ctx, ((pjv_ref){file, key}), &value), PJV_OK);
  CHECK(value == n);
}

static void string_is(const pjv* ctx, const char* file, pjv_key key, const char* s) {
  const size_t capacity = strlen(s) + 1;
  char* value = malloc(capacity);
  CHECK(value);
  size_t size;
  EXPECT(pjv_get_string(ctx, ((pjv_ref){file, key}), value, capacity, &size), PJV_OK);
  CHECK(size == capacity && !memcmp(value, s, size));
  free(value);
}

static void test_read_write_rules(void) {
  store db = {0};
  pjv_config cfg = config_for(&db, 1);
  pjv* ctx = open_config(&cfg);
  CHECK(db.reads[0] == 1 && db.attempts[0] == 0);
  number_is(ctx, APP, VOLUME, 5);
  string_is(ctx, APP, TITLE, "built-in");
  pjv_value out;
  EXPECT(pjv_get(ctx, (pjv_ref){APP, {"screen.v1", "volume"}}, &out), PJV_OK);
  CHECK(out.type == PJV_BOOL && out.as.boolean);
  EXPECT(pjv_get(ctx, (pjv_ref){APP, {"audio", "unset"}}, &out), PJV_NO_VALUE);
  EXPECT(pjv_get(ctx, (pjv_ref){APP, {"audio", "other"}}, &out), PJV_NOT_FOUND);
  EXPECT(pjv_get(ctx, (pjv_ref){FACTORY, SERIAL}, &out), PJV_NOT_FOUND);
  CHECK(out.type == PJV_BOOL && out.as.boolean);
  EXPECT(pjv_write(ctx, (pjv_ref){APP, VOLUME}, "worker", (pjv_value){0}), PJV_INVALID_ARGUMENT);
  EXPECT(set_number(ctx, APP, VOLUME, "unknown", 4), PJV_DENIED);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 10.01), PJV_VALIDATION_FAILED);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", -0.01), PJV_VALIDATION_FAILED);
  EXPECT(set_number(ctx, APP, DIAL, "worker", INFINITY), PJV_INVALID_ARGUMENT);
  EXPECT(set_string(ctx, APP, VOLUME, "worker", "wrong type"), PJV_VALIDATION_FAILED);
  EXPECT(set_string(ctx, APP, TITLE, "worker", "\xff"), PJV_INVALID_ARGUMENT);
  EXPECT(set_string(ctx, APP, TITLE, "worker", "\xe4\xb8"), PJV_INVALID_ARGUMENT);
  EXPECT(set_string(ctx, APP, TITLE, "worker", "\xc0\x80"), PJV_INVALID_ARGUMENT);
  EXPECT(set_string(ctx, APP, TITLE, "worker", "\xed\xa0\x80"), PJV_INVALID_ARGUMENT);
  EXPECT(set_string(ctx, APP, TITLE, "worker", "\xf4\x90\x80\x80"), PJV_INVALID_ARGUMENT);
  EXPECT(set_string(ctx, APP, TITLE, "worker", "abcdefghi\xf0\x9f\x8c"), PJV_INVALID_ARGUMENT);
  EXPECT(set_string(ctx, APP, TITLE, "worker",
                    "abcd\x80"
                    "efgh"),
         PJV_INVALID_ARGUMENT);
  CHECK(db.reads[0] == 1 && db.attempts[0] == 0);

  EXPECT(set_number(ctx, APP, DIAL, "worker", -250), PJV_OK);
  EXPECT(set_number(ctx, APP, DIAL, "worker", -250), PJV_OK);
  EXPECT(set_number(ctx, APP, DIAL, "worker", 0.2), PJV_OK);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 10), PJV_OK);
  EXPECT(set_number(ctx, APP, VOLUME, sources[1].name, 10), PJV_OK);
  CHECK(db.writes[0] == 4);
  char service_name[] = "service";
  EXPECT(set_number(ctx, APP, VOLUME, service_name, 10), PJV_OK);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 8), PJV_DENIED);
  CHECK(db.attempts[0] == 4);

  static const char text[] = "UTF-8: \xe4\xb8\xad\xf4\x8f\xbf\xbf, [{\"volume\": 8}]\\\n";
  char caller_buffer[sizeof(text)];
  memcpy(caller_buffer, text, sizeof(text));
  EXPECT(set_string(ctx, APP, TITLE, "worker", caller_buffer), PJV_OK);
  caller_buffer[0] = 'X';
  string_is(ctx, APP, TITLE, text);
  EXPECT(set_string(ctx, APP, TITLE, "worker", text), PJV_OK);
  EXPECT(set_string(ctx, APP, TITLE, "worker", NULL), PJV_INVALID_ARGUMENT);
  CHECK(db.attempts[0] == 5);
  pjv_value borrowed;
  EXPECT(pjv_get(ctx, (pjv_ref){APP, TITLE}, &borrowed), PJV_OK);
  CHECK(borrowed.type == PJV_STRING);
  db.fail_write = true;
  EXPECT(set_string(ctx, APP, TITLE, "admin", "failed"), PJV_STORAGE_ERROR);
  CHECK(!strcmp(borrowed.as.string, text));
  EXPECT(set_number(ctx, APP, VOLUME, "admin", 7), PJV_STORAGE_ERROR);
  number_is(ctx, APP, VOLUME, 10);
  CHECK(db.writes[0] == 5);
  db.fail_write = false;
  EXPECT(set_number(ctx, APP, VOLUME, "service", 8), PJV_OK);
  pjv_close(ctx);

  ctx = open_config(&cfg);
  number_is(ctx, APP, VOLUME, 8);
  number_is(ctx, APP, DIAL, 0.2);
  string_is(ctx, APP, TITLE, text);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 7), PJV_DENIED);
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
  CHECK(db.writes[0] == 6 && db.writes[1] == 0);
  pjv_close(ctx);
  dispose(&db);
}

static void test_revert_and_reset_threshold(void) {
  store db = {0};
  pjv_config cfg = config_for(&db, 1);
  pjv* ctx = open_config(&cfg);
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
  CHECK(db.attempts[0] == 0);
  EXPECT(set_number(ctx, APP, VOLUME, "admin", 9), PJV_OK);
  EXPECT(set_string(ctx, APP, TITLE, "admin", "explicit"), PJV_OK);
  const pjv_key retain[] = {TITLE, TITLE};
  const pjv_key typo = {"audio", "tit1e"};
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_EXCEPT_LIST, &typo, 1), PJV_NOT_FOUND);
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_LIST, &VOLUME, SIZE_MAX), PJV_NO_MEMORY);
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_LIST, NULL, 0), PJV_OK);
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, &VOLUME, 1), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, &VOLUME, 0), PJV_INVALID_ARGUMENT);
  CHECK(db.attempts[0] == 2);
  db.fail_write = true;
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_EXCEPT_LIST, retain, COUNT(retain)), PJV_STORAGE_ERROR);
  number_is(ctx, APP, VOLUME, 9);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 3), PJV_DENIED);
  db.fail_write = false;
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_EXCEPT_LIST, retain, COUNT(retain)), PJV_OK);
  number_is(ctx, APP, VOLUME, 5);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 3), PJV_OK);
  string_is(ctx, APP, TITLE, "explicit");
  EXPECT(set_string(ctx, APP, TITLE, "worker", "updated"), PJV_DENIED);
  db.fail_write = true;
  EXPECT(pjv_reset_threshold(ctx, APP, TITLE), PJV_STORAGE_ERROR);
  string_is(ctx, APP, TITLE, "explicit");
  EXPECT(set_string(ctx, APP, TITLE, "worker", "updated"), PJV_DENIED);
  db.fail_write = false;
  EXPECT(pjv_reset_threshold(ctx, APP, TITLE), PJV_OK);
  string_is(ctx, APP, TITLE, "explicit");
  EXPECT(set_string(ctx, APP, TITLE, "worker", "updated"), PJV_OK);
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_LIST, &VOLUME, 1), PJV_OK);
  number_is(ctx, APP, VOLUME, 5);
  string_is(ctx, APP, TITLE, "updated");
  const size_t attempts = db.attempts[0];
  db.fail_write = true;
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_STORAGE_ERROR);
  string_is(ctx, APP, TITLE, "updated");
  db.fail_write = false;
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
  string_is(ctx, APP, TITLE, "built-in");
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
  CHECK(db.attempts[0] == attempts + 2);
  CHECK(!db.auth_calls);
  pjv_close(ctx);
  dispose(&db);
}

static void test_batch_writes(bool restricted) {
  store db = {0};
  pjv_file_config batch_files[] = {files[0], files[1]};
  batch_files[0].restricted_write = restricted;
  pjv_config cfg = config_for(&db, COUNT(batch_files));
  cfg.file_list.ptr = batch_files;
  const char* source = "service";
  pjv* ctx = open_config(&cfg);
  const char same_file[] = APP;
  const pjv_entry entries[] = {{{APP, TITLE}, pjv_value_string("updated")},
                               {{same_file, DIAL}, pjv_value_number(0.25)},
                               {{APP, VOLUME}, pjv_value_number(6)}};
  const pjv_entry duplicates[] = {entries[0], entries[0]};
  const pjv_entry unsorted_duplicates[] = {entries[2], entries[1], entries[2]};
  const pjv_entry wrong_type[] = {entries[0], {{APP, DIAL}, pjv_value_bool(false)}};
  const pjv_entry out_of_range[] = {entries[0], {{APP, VOLUME}, pjv_value_number(11)}};
  const pjv_entry mixed_files[] = {entries[0], {{FACTORY, SERIAL}, pjv_value_string("other")}};
  const pjv_entry no_file = {{NULL, DIAL}, entries[1].value};
  const pjv_entry invalid_key = {{APP, {"audio", ""}}, entries[1].value};
  const pjv_entry missing_key = {{APP, {"audio", "missing"}}, entries[1].value};
  EXPECT(pjv_write_batch(ctx, source, &no_file, 1), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_write_batch(ctx, source, &invalid_key, 1), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_write_batch(ctx, source, NULL, 1), PJV_INVALID_ARGUMENT);
  const char* const invalid_sources[] = {NULL, ""};
  for (size_t i = 0; i < COUNT(invalid_sources); ++i) {
    EXPECT(pjv_write_batch(ctx, invalid_sources[i], entries, COUNT(entries)), PJV_INVALID_ARGUMENT);
    EXPECT(pjv_write_batch(ctx, invalid_sources[i], NULL, 0), PJV_INVALID_ARGUMENT);
  }
  EXPECT(pjv_write_batch(ctx, "unknown", entries, COUNT(entries)), PJV_DENIED);
  EXPECT(pjv_write_batch(ctx, "unknown", NULL, 0), PJV_DENIED);
  EXPECT(pjv_write_batch(NULL, source, NULL, 0), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_write_batch(ctx, source, NULL, 0), PJV_OK);
  EXPECT(pjv_write_batch(ctx, source, &invalid_key, 0), PJV_OK);
  EXPECT(pjv_write_batch(ctx, source, duplicates, COUNT(duplicates)), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_write_batch(ctx, source, unsorted_duplicates, COUNT(unsorted_duplicates)),
         PJV_INVALID_ARGUMENT);
  EXPECT(pjv_write_batch(ctx, source, mixed_files, COUNT(mixed_files)), PJV_INVALID_ARGUMENT);
  CHECK(!db.attempts[0] && !db.attempts[1] && !db.auth_calls);

  if (restricted) {
    EXPECT(pjv_write_batch(ctx, source, entries, COUNT(entries)), PJV_DENIED);
    CHECK(!db.attempts[0] && db.auth_calls == 1);
    EXPECT(pjv_write_batch(ctx, source, wrong_type, COUNT(wrong_type)), PJV_DENIED);
    EXPECT(pjv_write_batch(ctx, source, out_of_range, COUNT(out_of_range)), PJV_DENIED);
    EXPECT(pjv_write_batch(ctx, source, &missing_key, 1), PJV_DENIED);
    CHECK(db.auth_calls == 4);
    db.allow_restricted = true;
  }

  const size_t calls = db.auth_calls;
  EXPECT(pjv_write_batch(ctx, source, wrong_type, COUNT(wrong_type)), PJV_VALIDATION_FAILED);
  EXPECT(pjv_write_batch(ctx, source, out_of_range, COUNT(out_of_range)), PJV_VALIDATION_FAILED);
  EXPECT(pjv_write_batch(ctx, source, &missing_key, 1), PJV_NOT_FOUND);
  CHECK(!db.attempts[0] && db.auth_calls - calls == (restricted ? 3u : 0u));
  db.fail_write = true;
  EXPECT(pjv_write_batch(ctx, source, entries, COUNT(entries)), PJV_STORAGE_ERROR);
  CHECK(!db.data[0]);
  number_is(ctx, APP, VOLUME, 5);
  number_is(ctx, APP, DIAL, 0.2);
  string_is(ctx, APP, TITLE, "built-in");
  db.fail_write = false;
  EXPECT(pjv_write_batch(ctx, source, entries, COUNT(entries)), PJV_OK);
  CHECK(db.attempts[0] == 2 && db.writes[0] == 1 &&
        db.auth_calls - calls == (restricted ? 5u : 0u));

  const pjv_entry same_values[] = {entries[2], entries[0]};
  EXPECT(pjv_write_batch(ctx, "worker", same_values, COUNT(same_values)), PJV_DENIED);
  if (restricted) {
    db.allow_restricted = false;
    EXPECT(pjv_write_batch(ctx, source, same_values, COUNT(same_values)), PJV_DENIED);
    db.allow_restricted = true;
  }
  EXPECT(pjv_write_batch(ctx, source, same_values, COUNT(same_values)), PJV_OK);
  CHECK(db.attempts[0] == 2);
  EXPECT(pjv_write_batch(ctx, "admin", same_values, COUNT(same_values)), PJV_OK);
  CHECK(db.writes[0] == 2 && (restricted || !db.auth_calls));
  pjv_close(ctx);

  ctx = open_config(&cfg);
  EXPECT(pjv_write_batch(ctx, source, same_values, COUNT(same_values)), PJV_DENIED);
  number_is(ctx, APP, VOLUME, 6);
  number_is(ctx, APP, DIAL, 0.25);
  string_is(ctx, APP, TITLE, "updated");
  pjv_close(ctx);
  dispose(&db);
}

static void test_large_batch(void) {
  enum { PARAM_COUNT = 256 };
  char names[PARAM_COUNT][16];
  pjv_param params[PARAM_COUNT];
  pjv_entry entries[PARAM_COUNT];
  pjv_key retained[PARAM_COUNT / 2 + 1];
  for (size_t i = 0; i < COUNT(params); ++i) {
    int length = snprintf(names[i], sizeof(names[i]), "setting_%03zu", i);
    CHECK(length > 0 && (size_t)length < sizeof(names[i]));
    params[i] = (pjv_param){
        .key = {"bulk", names[i]}, .type = PJV_NUMBER, .default_value = {.type = PJV_NUMBER}};
    entries[COUNT(entries) - 1 - i] =
        (pjv_entry){.ref = {APP, params[i].key}, .value = pjv_value_number((double)(i + 1))};
  }
  for (size_t i = 0; i < COUNT(retained) - 1; ++i) {
    retained[i] = params[COUNT(params) - 2 * (i + 1)].key;
  }
  retained[COUNT(retained) - 1] = retained[0];

  store db = {0};
  const pjv_file_config file = {
      .path = APP, .default_id = "bulk-v1", .params = params, .param_count = COUNT(params)};
  pjv_config cfg = config_for(&db, 1);
  cfg.file_list.ptr = &file;
  pjv* ctx = open_config(&cfg);
  EXPECT(pjv_write_batch(ctx, "service", entries, COUNT(entries)), PJV_OK);
  CHECK(db.writes[0] == 1);
  pjv_close(ctx);

  ctx = open_config(&cfg);
  db.fail_write = true;
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_EXCEPT_LIST, retained, COUNT(retained)),
         PJV_STORAGE_ERROR);
  CHECK(db.writes[0] == 1);
  for (size_t i = 0; i < COUNT(params); ++i) {
    number_is(ctx, APP, params[i].key, (double)(i + 1));
  }
  db.fail_write = false;
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_EXCEPT_LIST, retained, COUNT(retained)), PJV_OK);
  CHECK(db.writes[0] == 2);
  pjv_close(ctx);

  ctx = open_config(&cfg);
  for (size_t i = 0; i < COUNT(params); ++i) {
    number_is(ctx, APP, params[i].key, i % 2 == 0 ? (double)(i + 1) : 0);
  }
  for (size_t i = 0; i < COUNT(entries) / 2; ++i) {
    size_t j = COUNT(entries) - 1 - i;
    pjv_entry tmp = entries[i];
    entries[i] = entries[j];
    entries[j] = tmp;
  }
  EXPECT(pjv_write_batch(ctx, "service", entries, COUNT(entries)), PJV_OK);
  EXPECT(pjv_write_batch(ctx, "service", entries, COUNT(entries)), PJV_OK);
  CHECK(db.writes[0] == 3);
  pjv_close(ctx);

  ctx = open_config(&cfg);
  for (size_t i = 0; i < COUNT(params); ++i) {
    number_is(ctx, APP, params[i].key, (double)(i + 1));
  }
  pjv_close(ctx);
  dispose(&db);
}

static void test_restricted_maintenance_and_recovery(void) {
  const pjv_ref enabled = {FACTORY, {"device", "enabled"}};
  const pjv_entry entries[] = {{{FACTORY, SERIAL}, pjv_value_string("first")},
                               {enabled, pjv_value_bool(true)}};
  store db = {0};
  pjv_config cfg = config_for(&db, 2);
  cfg.auth.cb = NULL;
  pjv* ctx = open_config(&cfg);
  string_is(ctx, FACTORY, SERIAL, "unprovisioned");
  EXPECT(pjv_write_batch(ctx, "worker", entries, 1), PJV_DENIED);
  EXPECT(pjv_write_batch(ctx, "worker", entries, COUNT(entries)), PJV_DENIED);
  EXPECT(set_number(ctx, FACTORY, SERIAL, "worker", 1), PJV_DENIED);
  CHECK(!db.attempts[1] && !db.auth_calls);
  EXPECT(pjv_sync_defaults(ctx, FACTORY), PJV_OK);
  EXPECT(pjv_reset_threshold(ctx, FACTORY, SERIAL), PJV_OK);
  CHECK(db.attempts[1] == 1 && db.writes[1] == 1);
  pjv_close(ctx);

  pjv_file_config revised[] = {files[0], files[1]};
  revised[1].default_id = "factory-defaults-b";
  cfg.file_list.ptr = revised;
  cfg.auth.cb = allow_write;
  ctx = open_config(&cfg);
  EXPECT(pjv_sync_defaults(ctx, FACTORY), PJV_OK);
  EXPECT(pjv_sync_defaults(ctx, FACTORY), PJV_OK);
  CHECK(db.attempts[1] == 2 && db.writes[1] == 2 && !db.auth_calls);
  db.allow_restricted = true;
  EXPECT(pjv_write_batch(ctx, "admin", entries, COUNT(entries)), PJV_OK);
  CHECK(db.auth_calls == 1);
  const size_t attempts = db.attempts[1];
  EXPECT(set_string(ctx, FACTORY, SERIAL, "worker", "blocked by threshold"), PJV_DENIED);
  CHECK(db.auth_calls == 2 && db.attempts[1] == attempts);
  db.allow_restricted = false;
  EXPECT(pjv_reset_threshold(ctx, FACTORY, SERIAL), PJV_OK);
  string_is(ctx, FACTORY, SERIAL, "first");
  EXPECT(set_string(ctx, FACTORY, SERIAL, "worker", "blocked by authorization"), PJV_DENIED);
  CHECK(db.auth_calls == 3);
  pjv_close(ctx);

  pjv_config maintenance = cfg;
  maintenance.auth.cb = NULL;
  maintenance.source_list.ptr = NULL;
  maintenance.source_list.count = 0;
  ctx = open_config(&maintenance);
  const size_t writes = db.writes[1];
  EXPECT(pjv_reset_threshold(ctx, FACTORY, enabled.key), PJV_OK);
  CHECK(db.writes[1] == writes + 1);
  EXPECT(pjv_reset_threshold(ctx, FACTORY, enabled.key), PJV_OK);
  CHECK(db.writes[1] == writes + 1);
  EXPECT(pjv_revert(ctx, FACTORY, PJV_REVERT_ALL, NULL, 0), PJV_OK);
  CHECK(db.writes[1] == writes + 2 && db.auth_calls == 3);
  string_is(ctx, FACTORY, SERIAL, "unprovisioned");
  bool flag;
  EXPECT(pjv_get_bool(ctx, enabled, &flag), PJV_OK);
  CHECK(!flag);
  pjv_close(ctx);

  ctx = open_config(&cfg);
  EXPECT(pjv_write_bool(ctx, enabled, "worker", true), PJV_DENIED);
  db.allow_restricted = true;
  EXPECT(pjv_write_bool(ctx, enabled, "worker", true), PJV_OK);
  EXPECT(pjv_get_bool(ctx, enabled, &flag), PJV_OK);
  CHECK(flag);
  pjv_close(ctx);
  dispose(&db);
}

static void test_signed_zero_round_trip(void) {
  if (!signbit(-0.0)) {
    return;
  }
  store db = {0};
  pjv_param param = app_params[2];
  param.default_value.as.number = -0.0;
  pjv_file_config file = files[0];
  file.params = &param;
  file.param_count = 1;
  pjv_config cfg = config_for(&db, 1);
  cfg.file_list.ptr = &file;
  pjv* ctx = open_config(&cfg);
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
  pjv_close(ctx);
  param.default_value.as.number = 0.0;
  ctx = open_config(&cfg);
  const pjv_ref dial = {APP, DIAL};
  double value;
  EXPECT(pjv_get_number(ctx, dial, &value), PJV_OK);
  CHECK(value == 0 && signbit(value));
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
  CHECK(db.writes[0] == 2);
  EXPECT(pjv_get_number(ctx, dial, &value), PJV_OK);
  CHECK(value == 0 && !signbit(value));

  EXPECT(set_number(ctx, APP, DIAL, "worker", 0.0), PJV_OK);
  EXPECT(set_number(ctx, APP, DIAL, "worker", -0.0), PJV_OK);
  CHECK(db.writes[0] == 4);
  EXPECT(pjv_get_number(ctx, dial, &value), PJV_OK);
  CHECK(value == 0 && signbit(value));
  pjv_close(ctx);

  ctx = open_config(&cfg);
  EXPECT(pjv_get_number(ctx, dial, &value), PJV_OK);
  CHECK(value == 0 && signbit(value));
  pjv_close(ctx);
  dispose(&db);
}

static void test_invalid_config(void) {
  store db = {0};
  pjv_config cfg = config_for(&db, 1);
  cfg.storage.release_read = NULL;
  pjv* ctx;
  db.fail_read = true;
  EXPECT(pjv_open(&cfg, &ctx), PJV_STORAGE_ERROR);
  db.fail_read = false;

  const pjv_param duplicates[] = {app_params[0], app_params[0]};
  pjv_file_config file = files[0];
  file.params = duplicates;
  file.param_count = COUNT(duplicates);
  cfg.file_list.ptr = &file;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx);
  const pjv_param missing_type = {.key = VOLUME, .type = PJV_NONE};
  file.params = &missing_type;
  file.param_count = 1;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx);
  file.params = NULL;
  file.param_count = 0;
  cfg.storage.replace_atomic = NULL;
  size_t reads = db.reads[0];
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx && db.reads[0] == reads);
  file.restricted_write = true;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx && db.reads[0] == reads);
}

static void test_business_api(void) {
  static const char settings[] = "settings";
  static const char factory[] = "factory";
  store db = {0};
  pjv_file_config named[] = {files[0], files[1]};
  named[0].name = settings;
  named[1].name = factory;
  pjv_config cfg = config_for(&db, COUNT(named));
  cfg.file_list.ptr = named;

  const pjv_ref volume = {settings, VOLUME};
  const pjv_ref screen = {settings, {"screen.v1", "volume"}};
  const pjv_ref unset = {settings, {"audio", "unset"}};
  pjv* ctx = open_config(&cfg);
  pjv_value value = pjv_value_number(-1);
  EXPECT(pjv_get(ctx, (pjv_ref){APP, VOLUME}, &value), PJV_NOT_FOUND);
  EXPECT(pjv_get(ctx, (pjv_ref){factory, VOLUME}, &value), PJV_NOT_FOUND);
  EXPECT(pjv_get(ctx, (pjv_ref){NULL, VOLUME}, &value), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_get(ctx, (pjv_ref){settings, {"audio", ""}}, &value), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_get(ctx, volume, NULL), PJV_INVALID_ARGUMENT);
  CHECK(value.type == PJV_NUMBER && value.as.number == -1);
  uint32_t threshold = 99;
  EXPECT(pjv_get_default(ctx, (pjv_ref){APP, VOLUME}, &value), PJV_NOT_FOUND);
  EXPECT(pjv_get_default(ctx, unset, &value), PJV_NO_VALUE);
  EXPECT(pjv_get_explicit(ctx, (pjv_ref){factory, VOLUME}, &value), PJV_NOT_FOUND);
  EXPECT(pjv_get_explicit(ctx, volume, &value), PJV_NO_VALUE);
  EXPECT(pjv_get_write_threshold(ctx, (pjv_ref){factory, VOLUME}, &threshold), PJV_NOT_FOUND);
  EXPECT(pjv_get_write_threshold(ctx, (pjv_ref){settings, {"audio", ""}}, &threshold),
         PJV_INVALID_ARGUMENT);
  EXPECT(pjv_get_write_threshold(ctx, volume, NULL), PJV_INVALID_ARGUMENT);
  CHECK(value.type == PJV_NUMBER && value.as.number == -1 && threshold == 99);
  EXPECT(pjv_get_default(ctx, volume, &value), PJV_OK);
  CHECK(value.type == PJV_NUMBER && value.as.number == 5);
  EXPECT(pjv_get_write_threshold(ctx, unset, &threshold), PJV_OK);
  CHECK(threshold == 0);
  EXPECT(pjv_get_default(ctx, (pjv_ref){factory, SERIAL}, &value), PJV_OK);
  CHECK(db.auth_calls == 0 && db.attempts[0] == 0 && db.attempts[1] == 0);
  number_is(ctx, settings, VOLUME, 5);

  bool flag = true;
  char text[] = "unchanged";
  size_t text_size = 99;
  double number = -1;
  EXPECT(pjv_get_bool(ctx, volume, &flag), PJV_VALIDATION_FAILED);
  EXPECT(pjv_get_number(ctx, screen, &number), PJV_VALIDATION_FAILED);
  EXPECT(pjv_get_string(ctx, volume, text, sizeof(text), &text_size), PJV_VALIDATION_FAILED);
  EXPECT(pjv_get_string(ctx, unset, text, sizeof(text), &text_size), PJV_NO_VALUE);
  EXPECT(pjv_get_number(ctx, (pjv_ref){APP, VOLUME}, &number), PJV_NOT_FOUND);
  CHECK(flag && number == -1 && text_size == 99 && !strcmp(text, "unchanged"));
  EXPECT(pjv_get_bool(ctx, screen, NULL), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_get_number(ctx, volume, NULL), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_get_string(ctx, (pjv_ref){settings, TITLE}, NULL, sizeof(text), &text_size),
         PJV_INVALID_ARGUMENT);

  EXPECT(pjv_get(ctx, screen, &value), PJV_OK);
  CHECK(value.type == PJV_BOOL && value.as.boolean);
  value.as.boolean = false;
  EXPECT(pjv_write(ctx, (pjv_ref){APP, screen.key}, "worker", value), PJV_NOT_FOUND);
  EXPECT(pjv_write(ctx, screen, "worker", value), PJV_OK);
  EXPECT(pjv_get(ctx, unset, &value), PJV_NO_VALUE);
  CHECK(value.type == PJV_BOOL && !value.as.boolean);
  EXPECT(set_string(ctx, settings, TITLE, "worker", "updated"), PJV_OK);
  EXPECT(set_string(ctx, factory, SERIAL, "worker", "blocked"), PJV_DENIED);
  EXPECT(set_number(ctx, settings, VOLUME, "worker", 11), PJV_VALIDATION_FAILED);
  EXPECT(set_number(ctx, settings, VOLUME, "worker", 7), PJV_OK);
  EXPECT(set_number(ctx, settings, VOLUME, "admin", 8), PJV_OK);
  EXPECT(set_number(ctx, settings, VOLUME, "worker", 9), PJV_DENIED);
  EXPECT(pjv_sync_defaults(ctx, settings), PJV_OK);
  CHECK(db.writes[0] == 4 && db.attempts[1] == 0 && db.auth_calls == 1);
  pjv_close(ctx);

  ctx = open_config(&cfg);
  number_is(ctx, settings, VOLUME, 8);
  EXPECT(pjv_get_bool(ctx, screen, &flag), PJV_OK);
  CHECK(!flag);
  string_is(ctx, settings, TITLE, "updated");
  EXPECT(set_number(ctx, settings, VOLUME, "worker", 6), PJV_DENIED);
  EXPECT(set_number(ctx, settings, VOLUME, "admin", 6), PJV_OK);
  pjv_close(ctx);

  cfg.source_list.ptr = NULL;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx);
  cfg.source_list.ptr = sources;
  const size_t app_reads = db.reads[0], factory_reads = db.reads[1];
  const char duplicate_name[] = "settings", duplicate_path[] = APP;
  named[1].name = duplicate_name;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx && db.reads[0] == app_reads && db.reads[1] == factory_reads);

  named[1].name = factory;
  named[1].path = duplicate_path;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx && db.reads[0] == app_reads && db.reads[1] == factory_reads);
  dispose(&db);
}

static void test_bounds_config(void) {
  static const pjv_bounds invalid[] = {{1, 0}, {0, INFINITY}, {NAN, 0}};
  static const pjv_bounds zero_only = {0, 0};
  store db = {0};
  pjv_param param = app_params[0];
  pjv_file_config file = files[0];
  file.params = &param;
  file.param_count = 1;
  pjv_config cfg = config_for(&db, 1);
  cfg.file_list.ptr = &file;

  pjv* ctx;
  for (size_t i = 0; i < COUNT(invalid); ++i) {
    param.bounds = &invalid[i];
    EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
    CHECK(!ctx);
  }
  param = app_params[1];
  param.bounds = &zero_only;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx && !db.reads[0]);

  param = app_params[0];
  param.bounds = &zero_only;
  const double out_of_range[] = {-0.5, 0.5};
  for (size_t i = 0; i < COUNT(out_of_range); ++i) {
    param.default_value.as.number = out_of_range[i];
    EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
    CHECK(!ctx && !db.reads[0] && !db.attempts[0]);
  }

  param.default_value = (pjv_value){0};
  ctx = open_config(&cfg);
  double value;
  EXPECT(pjv_get_number(ctx, ((pjv_ref){APP, VOLUME}), &value), PJV_NO_VALUE);
  pjv_close(ctx);

  param.default_value = pjv_value_number(0);
  ctx = open_config(&cfg);
  number_is(ctx, APP, VOLUME, 0);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 1), PJV_VALIDATION_FAILED);
  CHECK(!db.attempts[0]);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 0), PJV_OK);
  number_is(ctx, APP, VOLUME, 0);
  pjv_close(ctx);
  dispose(&db);
}

static void test_integer_constraints(void) {
  store db = {0};
  const pjv_param integer = {.key = VOLUME,
                             .type = PJV_NUMBER,
                             .default_value = {PJV_NUMBER, {.number = 2}},
                             .bounds = &(const pjv_bounds){.min = -3, .max = 3},
                             .integer_only = true};
  pjv_param param = integer;
  pjv_file_config file = files[0];
  file.params = &param;
  file.param_count = 1;
  pjv_config cfg = config_for(&db, 1);
  cfg.file_list.ptr = &file;

  pjv* ctx;
  param.default_value.as.number = 1.5;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx && !db.reads[0]);
  param.default_value.as.number = 4;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx && !db.reads[0]);
  param = app_params[1];
  param.integer_only = true;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx && !db.reads[0]);

  param = integer;
  ctx = open_config(&cfg);
  number_is(ctx, APP, VOLUME, 2);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 1.5), PJV_VALIDATION_FAILED);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 4), PJV_VALIDATION_FAILED);
  CHECK(!db.attempts[0]);
  number_is(ctx, APP, VOLUME, 2);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", -3), PJV_OK);
  CHECK(db.writes[0] == 1);
  pjv_close(ctx);

  ctx = open_config(&cfg);
  number_is(ctx, APP, VOLUME, -3);
  pjv_close(ctx);
  dispose(&db);
}

static void test_integer_precision_range(void) {
  static const double limit = 9007199254740992.0;
  static const double outside = 9007199254740994.0;
  store db = {0};
  pjv_param param = {.key = VOLUME,
                     .type = PJV_NUMBER,
                     .default_value = {PJV_NUMBER, {.number = 0}},
                     .integer_only = true};
  pjv_file_config file = files[0];
  file.params = &param;
  file.param_count = 1;
  pjv_config cfg = config_for(&db, 1);
  cfg.file_list.ptr = &file;

  pjv* ctx;
  param.default_value.as.number = -outside;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx && !db.reads[0]);
  param.default_value.as.number = outside;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  CHECK(!ctx && !db.reads[0]);

  param.default_value.as.number = -limit;
  ctx = open_config(&cfg);
  number_is(ctx, APP, VOLUME, -limit);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", outside), PJV_VALIDATION_FAILED);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", -outside), PJV_VALIDATION_FAILED);
  CHECK(!db.attempts[0]);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", limit), PJV_OK);
  pjv_close(ctx);
  ctx = open_config(&cfg);
  number_is(ctx, APP, VOLUME, limit);
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
  number_is(ctx, APP, VOLUME, -limit);
  pjv_close(ctx);
  dispose(&db);
}

static void test_integer_constraint_batch(void) {
  const pjv_param params[] = {
      {.key = DIAL, .type = PJV_NUMBER, .default_value = {PJV_NUMBER, {.number = 0.2}}},
      {.key = VOLUME,
       .type = PJV_NUMBER,
       .default_value = {PJV_NUMBER, {.number = 5}},
       .bounds = &(const pjv_bounds){.min = -5, .max = 10},
       .integer_only = true}};
  const pjv_file_config file = {
      .path = APP, .default_id = "integer-defaults", .params = params, .param_count = COUNT(params)};
  store db = {0};
  pjv_config cfg = config_for(&db, 1);
  cfg.file_list.ptr = &file;
  pjv* ctx = open_config(&cfg);
  pjv_entry batch[] = {{{APP, DIAL}, pjv_value_number(0.25)},
                       {{APP, VOLUME}, pjv_value_number(3.5)}};
  EXPECT(pjv_write_batch(ctx, "worker", batch, COUNT(batch)), PJV_VALIDATION_FAILED);
  CHECK(!db.attempts[0]);
  number_is(ctx, APP, VOLUME, 5);
  number_is(ctx, APP, DIAL, 0.2);

  batch[1].value = pjv_value_number(10.0);
  EXPECT(pjv_write_batch(ctx, "worker", batch, COUNT(batch)), PJV_OK);
  pjv_close(ctx);
  ctx = open_config(&cfg);
  number_is(ctx, APP, VOLUME, 10);
  number_is(ctx, APP, DIAL, 0.25);
  pjv_close(ctx);
  dispose(&db);
}

static void test_invalid_source_names(void) {
  store db = {0};
  pjv_config cfg = config_for(&db, 1);
  pjv_source bindings[] = {{.name = "operator", .level = 2},
                           {.name = "service", .level = 5},
                           {.name = "technician", .level = UINT32_MAX - 1},
                           {.name = "owner", .level = UINT32_MAX}};
  cfg.source_list.ptr = bindings;
  cfg.source_list.count = COUNT(bindings);
  cfg.auth.cb = NULL;
  const char* const invalid_names[] = {NULL, "", bindings[0].name};
  pjv* ctx;
  for (size_t i = 0; i < COUNT(invalid_names); ++i) {
    bindings[1].name = invalid_names[i];
    EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
    CHECK(!ctx && !db.reads[0]);
  }
}

static void test_defaults_changed(void) {
  store db = {0};
  pjv_param params[COUNT(app_params)];
  memcpy(params, app_params, sizeof(params));
  params[2].default_value.as.number = 0.25;
  pjv_file_config file = files[0];
  file.params = params;
  pjv_config cfg = config_for(&db, 1);
  cfg.file_list.ptr = &file;
  pjv* ctx = open_config(&cfg);
  bool changed = true;
  EXPECT(pjv_default_id_changed(ctx, APP, &changed), PJV_NO_VALUE);
  CHECK(changed);
  EXPECT(pjv_default_uuid_changed(ctx, APP, &changed), PJV_NO_VALUE);
  CHECK(changed && !db.attempts[0]);
  EXPECT(pjv_default_id_changed(ctx, "unknown", &changed), PJV_NOT_FOUND);
  EXPECT(pjv_default_uuid_changed(ctx, "unknown", &changed), PJV_NOT_FOUND);
  CHECK(changed);
  EXPECT(pjv_default_id_changed(ctx, APP, NULL), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_default_uuid_changed(ctx, APP, NULL), PJV_INVALID_ARGUMENT);
  EXPECT(set_string(ctx, APP, TITLE, "admin", "saved"), PJV_OK);
  pjv_close(ctx);

  params[0].default_value.as.number = 6;
  ctx = open_config(&cfg);
  EXPECT(pjv_default_id_changed(ctx, APP, &changed), PJV_OK);
  CHECK(!changed);
  EXPECT(pjv_default_uuid_changed(ctx, APP, &changed), PJV_OK);
  CHECK(changed);
  number_is(ctx, APP, VOLUME, 5);
  CHECK(db.attempts[0] == 1);
  pjv_close(ctx);

  ctx = open_config(&cfg);
  db.fail_write = true;
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_STORAGE_ERROR);
  changed = false;
  EXPECT(pjv_default_uuid_changed(ctx, APP, &changed), PJV_OK);
  CHECK(changed);
  number_is(ctx, APP, VOLUME, 5);
  db.fail_write = false;
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
  EXPECT(pjv_default_uuid_changed(ctx, APP, &changed), PJV_OK);
  CHECK(!changed);
  number_is(ctx, APP, VOLUME, 6);
  string_is(ctx, APP, TITLE, "saved");
  EXPECT(set_string(ctx, APP, TITLE, "worker", "lower"), PJV_DENIED);
  pjv_close(ctx);

  file.default_id = "same-values-new-id";
  ctx = open_config(&cfg);
  EXPECT(pjv_default_id_changed(ctx, APP, &changed), PJV_OK);
  CHECK(changed);
  EXPECT(pjv_default_uuid_changed(ctx, APP, &changed), PJV_OK);
  CHECK(!changed);
  CHECK(db.writes[0] == 2);
  pjv_close(ctx);

  params[0].default_value.as.number = 7;
  ctx = open_config(&cfg);
  EXPECT(pjv_default_id_changed(ctx, APP, &changed), PJV_OK);
  CHECK(changed);
  changed = false;
  EXPECT(pjv_default_uuid_changed(ctx, APP, &changed), PJV_OK);
  CHECK(changed && db.writes[0] == 2);
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
  EXPECT(pjv_default_id_changed(ctx, APP, &changed), PJV_OK);
  CHECK(!changed);
  changed = true;
  EXPECT(pjv_default_uuid_changed(ctx, APP, &changed), PJV_OK);
  CHECK(!changed && db.writes[0] == 3);
  pjv_close(ctx);
  dispose(&db);
}

static void test_snapshot_layers(void) {
  store db = {0};
  pjv_param params[] = {
      {.key = {"g", "a"}, .type = PJV_NUMBER, .default_value = {PJV_NUMBER, {.number = 1}}},
      {.key = {"g", "b"}, .type = PJV_NUMBER, .default_value = {PJV_NUMBER, {.number = 2}}},
      {.key = {"next", "label"}, .type = PJV_STRING, .default_value = {PJV_STRING, {.string = ""}}},
      {.key = {"next", "added"}, .type = PJV_NUMBER, .default_value = {PJV_NUMBER, {.number = 3}}}};
  const pjv_key a = params[0].key, b = params[1].key;
  const pjv_key label = params[2].key, added = params[3].key;
  pjv_file_config file = files[0];
  file.params = params;
  file.param_count = COUNT(params) - 1;
  pjv_config cfg = config_for(&db, 1);
  cfg.file_list.ptr = &file;
  pjv* ctx = open_config(&cfg);
  EXPECT(set_number(ctx, APP, a, "admin", 99), PJV_OK);
  pjv_close(ctx);

  params[0].default_value.as.number = 10;
  params[1].default_value.as.number = 20;
  params[2].default_value.as.string = "new";
  file.param_count = COUNT(params);
  EXPECT(pjv_open_strict(&cfg, &ctx), PJV_OK);
  CHECK(ctx);
  const pjv_ref a_ref = {APP, a}, added_ref = {APP, added};
  pjv_value layer;
  uint32_t threshold;
  EXPECT(pjv_get_default(ctx, a_ref, &layer), PJV_OK);
  CHECK(layer.type == PJV_NUMBER && layer.as.number == 1);
  EXPECT(pjv_get_default(ctx, added_ref, &layer), PJV_NO_VALUE);
  CHECK(layer.type == PJV_NUMBER && layer.as.number == 1);
  EXPECT(pjv_get_explicit(ctx, a_ref, &layer), PJV_OK);
  CHECK(layer.type == PJV_NUMBER && layer.as.number == 99);
  EXPECT(pjv_get_write_threshold(ctx, a_ref, &threshold), PJV_OK);
  CHECK(threshold == 9);
  number_is(ctx, APP, a, 99);
  number_is(ctx, APP, b, 2);
  string_is(ctx, APP, label, "");
  double value = -1;
  EXPECT(pjv_get_number(ctx, (pjv_ref){APP, added}, &value), PJV_NO_VALUE);
  CHECK(value == -1);
  CHECK(db.writes[0] == 1);
  EXPECT(set_number(ctx, APP, a, "worker", 5), PJV_DENIED);
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
  CHECK(db.writes[0] == 2);
  EXPECT(pjv_get_default(ctx, a_ref, &layer), PJV_OK);
  CHECK(layer.type == PJV_NUMBER && layer.as.number == 10);
  EXPECT(pjv_get_write_threshold(ctx, a_ref, &threshold), PJV_OK);
  CHECK(threshold == 9);
  number_is(ctx, APP, a, 99);
  number_is(ctx, APP, b, 20);
  string_is(ctx, APP, label, "new");
  number_is(ctx, APP, added, 3);
  EXPECT(set_number(ctx, APP, b, "worker", 21), PJV_OK);
  EXPECT(set_string(ctx, APP, label, "worker", ""), PJV_OK);
  pjv_close(ctx);

  ctx = open_config(&cfg);
  number_is(ctx, APP, b, 21);
  number_is(ctx, APP, added, 3);
  string_is(ctx, APP, label, "");
  EXPECT(set_number(ctx, APP, a, "worker", 5), PJV_DENIED);
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
  pjv_close(ctx);
  ctx = open_config(&cfg);
  EXPECT(pjv_get_explicit(ctx, a_ref, &layer), PJV_NO_VALUE);
  EXPECT(pjv_get_write_threshold(ctx, a_ref, &threshold), PJV_OK);
  CHECK(threshold == 0);
  number_is(ctx, APP, a, 10);
  number_is(ctx, APP, b, 20);
  string_is(ctx, APP, label, "new");
  pjv_close(ctx);
  dispose(&db);
}

static void test_snapshot_integer_schema_change(void) {
  static const struct {
    double value;
    bool explicit;
  } invalid[] = {
      {2.5, false}, {2.5, true}, {9007199254740994.0, false}, {-9007199254740994.0, true}};
  for (size_t i = 0; i < COUNT(invalid); ++i) {
    store db = {0};
    pjv_param param = app_params[0];
    param.bounds = NULL;
    param.default_value.as.number = invalid[i].explicit ? 5 : invalid[i].value;
    pjv_file_config file = files[0];
    file.params = &param;
    file.param_count = 1;
    pjv_config cfg = config_for(&db, 1);
    cfg.file_list.ptr = &file;
    pjv* ctx = open_config(&cfg);
    if (invalid[i].explicit) {
      EXPECT(set_number(ctx, APP, VOLUME, "worker", invalid[i].value), PJV_OK);
    } else {
      EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
    }
    pjv_close(ctx);
    const size_t size = db.sizes[0];
    char* snapshot = malloc(size);
    CHECK(snapshot);
    memcpy(snapshot, db.data[0], size);
    param.default_value.as.number = 5;
    param.integer_only = true;
    EXPECT(pjv_open(&cfg, &ctx), PJV_FORMAT_ERROR);
    CHECK(!ctx && db.attempts[0] == 1 && db.sizes[0] == size &&
          !memcmp(db.data[0], snapshot, size));
    free(snapshot);
    dispose(&db);
  }
}

static void test_snapshot_schema_validation(void) {
  const struct {
    pjv_value value;
    bool explicit;
    pjv_status strict_status;
  } cases[] = {{pjv_value_number(10), false, PJV_OK},
               {pjv_value_number(0), true, PJV_OK},
               {pjv_value_number(11), false, PJV_FORMAT_ERROR},
               {pjv_value_number(-1), true, PJV_FORMAT_ERROR},
               {pjv_value_string("old type"), false, PJV_FORMAT_ERROR},
               {pjv_value_string("old type"), true, PJV_FORMAT_ERROR}};
  const pjv_ref ref = {APP, VOLUME};
  for (size_t i = 0; i < COUNT(cases); ++i) {
    const pjv_value saved = cases[i].value;
    store db = {0};
    pjv_param param = app_params[0];
    param.type = saved.type;
    param.bounds = NULL;
    param.default_value = !cases[i].explicit         ? saved
                          : saved.type == PJV_NUMBER ? pjv_value_number(5)
                                                     : (pjv_value){0};
    pjv_file_config file = files[0];
    file.params = &param;
    file.param_count = 1;
    pjv_config cfg = config_for(&db, 1);
    cfg.file_list.ptr = &file;

    pjv* ctx = open_config(&cfg);
    if (cases[i].explicit) {
      EXPECT(pjv_write(ctx, ref, "worker", saved), PJV_OK);
    } else {
      EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
    }
    pjv_close(ctx);

    param = app_params[0];
    ctx = open_config(&cfg);
    if (saved.type == PJV_NUMBER) {
      number_is(ctx, APP, VOLUME, saved.as.number);
    } else {
      string_is(ctx, APP, VOLUME, saved.as.string);
    }
    pjv_close(ctx);

    EXPECT(pjv_open_strict(&cfg, &ctx), cases[i].strict_status);
    if (cases[i].strict_status == PJV_OK) {
      CHECK(ctx);
      number_is(ctx, APP, VOLUME, saved.as.number);
      pjv_close(ctx);
    } else {
      CHECK(!ctx);
      if (saved.type == PJV_NUMBER) {
        param.integer_only = true;
        EXPECT(pjv_open(&cfg, &ctx), PJV_FORMAT_ERROR);
        CHECK(!ctx);
      }
    }
    CHECK(db.attempts[0] == 1);
    dispose(&db);
  }
}

static void set_bin_crc(unsigned char* bin, size_t size) {
  const size_t end = size - 4;
  uint32_t crc = UINT32_MAX;
  for (size_t i = 0; i < end; ++i) {
    crc ^= bin[i];
    for (unsigned int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ ((crc & 1u) ? UINT32_C(0xedb88320) : 0u);
    }
  }
  crc ^= UINT32_MAX;
  for (size_t i = 0; i < 4; ++i) {
    bin[end + i] = (unsigned char)(crc >> (8 * i));
  }
}

static void test_snapshot_unknown_threshold(void) {
  unsigned char bin[] = {
      'P', 'J', 'V', 'B', 1,   0,   0,   0,   1, 0, 0, 0, 3,
      0,   'o', 'l', 'd', 1,   0,                            /* Default ID, group count. */
      5,   0,   'a', 'u', 'd', 'i', 'o', 1,   0,             /* Group name, row count. */
      6,   0,   'v', 'o', 'l', 'u', 'm', 'e', 4, 5, 0, 0, 0, /* Threshold only. */
      0,   0,   0,   0                                       /* CRC32, filled below. */
  };
  set_bin_crc(bin, sizeof(bin));
  store db = {0};
  put_bytes(&db, 0, (const char*)bin, sizeof(bin));
  pjv_param param = app_params[0];
  pjv_file_config file = files[0];
  file.params = &param;
  file.param_count = 1;
  pjv_config cfg = config_for(&db, 1);
  cfg.file_list.ptr = &file;

  pjv* ctx;
  EXPECT(pjv_open_strict(&cfg, &ctx), PJV_OK);
  CHECK(ctx);
  double value;
  EXPECT(pjv_get_number(ctx, (pjv_ref){APP, VOLUME}, &value), PJV_NO_VALUE);
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 6), PJV_DENIED);
  pjv_close(ctx);

  param.key = DIAL;
  ctx = open_config(&cfg);
  const pjv_ref volume = {APP, VOLUME};
  pjv_value layer = pjv_value_number(-1);
  uint32_t threshold;
  EXPECT(pjv_get_default(ctx, volume, &layer), PJV_NO_VALUE);
  EXPECT(pjv_get_explicit(ctx, volume, &layer), PJV_NO_VALUE);
  CHECK(layer.type == PJV_NUMBER && layer.as.number == -1);
  EXPECT(pjv_get_write_threshold(ctx, volume, &threshold), PJV_OK);
  CHECK(threshold == 5);
  pjv_close(ctx);
  EXPECT(pjv_open_strict(&cfg, &ctx), PJV_FORMAT_ERROR);
  CHECK(!ctx && !db.attempts[0]);
  dispose(&db);
}

static void test_binary_snapshot_round_trip(void) {
  store db = {0};
  pjv_config cfg = config_for(&db, 1);
  pjv* ctx = open_config(&cfg);
  CHECK(db.reads[0] == 1 && !db.writes[0]);
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
  CHECK(db.writes[0] == 1 && db.sizes[0] > 20);
  CHECK(!memcmp(db.data[0], "PJVB", 4));
  pjv_close(ctx);

  ctx = open_config(&cfg);
  number_is(ctx, APP, VOLUME, 5);
  string_is(ctx, APP, TITLE, "built-in");
  EXPECT(set_number(ctx, APP, VOLUME, "worker", 7), PJV_OK);
  EXPECT(set_string(ctx, APP, TITLE, "worker", "saved text"), PJV_OK);
  EXPECT(set_number(ctx, APP, DIAL, "worker", -0.0), PJV_OK);
  pjv_close(ctx);

  ctx = open_config(&cfg);
  number_is(ctx, APP, VOLUME, 7);
  string_is(ctx, APP, TITLE, "saved text");
  double dial = 0;
  EXPECT(pjv_get_number(ctx, (pjv_ref){APP, DIAL}, &dial), PJV_OK);
  CHECK(dial == 0 && signbit(dial));
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
  number_is(ctx, APP, VOLUME, 5);
  pjv_close(ctx);
  dispose(&db);
}

static void test_binary_snapshot_rejects_corruption(void) {
  store db = {0};
  pjv_config cfg = config_for(&db, 1);
  pjv* ctx = open_config(&cfg);
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
  pjv_close(ctx);
  const size_t size = db.sizes[0];
  char* good = malloc(size);
  CHECK(good);
  memcpy(good, db.data[0], size);
  set_bin_crc((unsigned char*)good, size);
  CHECK(!memcmp(good, db.data[0], size));

  char text[] = "not-a-snapshot";
  put_bytes(&db, 0, text, strlen(text));
  pjv* rejected = NULL;
  EXPECT(pjv_open(&cfg, &rejected), PJV_FORMAT_ERROR);
  CHECK(!rejected);

  good[0] = 'X';
  put_bytes(&db, 0, good, size);
  rejected = NULL;
  EXPECT(pjv_open(&cfg, &rejected), PJV_FORMAT_ERROR);
  CHECK(!rejected);
  good[0] = 'P';

  good[size - 1] ^= 1;
  put_bytes(&db, 0, good, size);
  rejected = NULL;
  EXPECT(pjv_open(&cfg, &rejected), PJV_FORMAT_ERROR);
  CHECK(!rejected);
  good[size - 1] ^= 1;

  put_bytes(&db, 0, good, size - 1);
  rejected = NULL;
  EXPECT(pjv_open(&cfg, &rejected), PJV_FORMAT_ERROR);
  CHECK(!rejected);

  const size_t header_fields[] = {4, 5, 7, 11}; /* Version, flags, reserved, format. */
  for (size_t i = 0; i < COUNT(header_fields); ++i) {
    const size_t offset = header_fields[i];
    good[offset] ^= 1;
    set_bin_crc((unsigned char*)good, size);
    put_bytes(&db, 0, good, size);
    EXPECT(pjv_open(&cfg, &rejected), PJV_FORMAT_ERROR);
    CHECK(!rejected && db.attempts[0] == 1);
    good[offset] ^= 1;
  }

  free(good);
  dispose(&db);
}

#if SIZE_MAX > UINT16_MAX
static void test_binary_limits(void) {
  store db = {0};
  pjv_config cfg = config_for(&db, 1);
  const size_t limit = UINT16_MAX;
  char* text = malloc(limit + 2);
  CHECK(text);
  memset(text, 'x', limit + 1);
  text[limit] = '\0';
  pjv* ctx = open_config(&cfg);
  EXPECT(set_string(ctx, APP, TITLE, "worker", text), PJV_OK);
  pjv_close(ctx);
  ctx = open_config(&cfg);
  string_is(ctx, APP, TITLE, text);
  text[limit] = 'x';
  text[limit + 1] = '\0';
  EXPECT(set_string(ctx, APP, TITLE, "worker", text), PJV_FORMAT_ERROR);
  CHECK(db.attempts[0] == 1);
  text[limit] = '\0';
  string_is(ctx, APP, TITLE, text);
  pjv_close(ctx);
  free(text);
  dispose(&db);

  db = (store){0};
  const size_t count = limit + 1;
  pjv_param* params = malloc(count * sizeof(*params));
  char(*keys)[6] = malloc(count * sizeof(*keys));
  CHECK(params && keys);
  for (uint32_t i = 0; i < count; ++i) {
    CHECK(snprintf(keys[i], sizeof(keys[i]), "%05" PRIu32, i) == 5);
    params[i] =
        (pjv_param){.key = {"g", keys[i]}, .type = PJV_BOOL, .default_value = pjv_value_bool(true)};
  }
  pjv_file_config file = files[0];
  file.params = params;
  file.param_count = limit;
  cfg.file_list.ptr = &file;
  ctx = open_config(&cfg);
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
  pjv_close(ctx);
  ctx = open_config(&cfg);
  bool flag = false;
  EXPECT(pjv_get_bool(ctx, (pjv_ref){APP, params[limit - 1].key}, &flag), PJV_OK);
  CHECK(flag);
  pjv_close(ctx);
  file.param_count = count;
  ctx = open_config(&cfg);
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_FORMAT_ERROR);
  CHECK(db.attempts[0] == 1);
  EXPECT(pjv_get_bool(ctx, (pjv_ref){APP, params[limit].key}, &flag), PJV_NO_VALUE);
  pjv_close(ctx);
  dispose(&db);
  free(keys);
  free(params);
}
#endif

static void test_binary_cases(void) {
  CHECK(!strcmp(PJV_SNAPSHOT_EXTENSION, "bin"));
  test_binary_snapshot_round_trip();
  test_binary_snapshot_rejects_corruption();
#if SIZE_MAX > UINT16_MAX
  test_binary_limits();
#endif
}

static void test_api_cases(void) {
  test_business_api();
  test_invalid_source_names();
  test_read_write_rules();
}

static const uint8_t default8[8] = {0, 0xff, 0, 0x12};
static const uint8_t default16[16] = {[15] = 0xfe};
static const uint8_t default45[45] = {[44] = 0x81};

static void bytes_are(const pjv* ctx, pjv_ref ref, const uint8_t* expected, size_t length) {
  uint8_t actual[sizeof(default45)];
  size_t size;
  EXPECT(pjv_get_bytes(ctx, ref, actual, sizeof(actual), &size), PJV_OK);
  CHECK(size == length && !memcmp(actual, expected, length));
}

static void test_fixed_bytes(void) {
  const pjv_param fixed_params[] = {
      {.key = {"device", "blob16"},
       .type = PJV_BYTES,
       .default_value = {PJV_BYTES, {.bytes = {default16, sizeof(default16)}}},
       .bytes_length = sizeof(default16)},
      {.key = {"device", "blob45"},
       .type = PJV_BYTES,
       .default_value = {PJV_BYTES, {.bytes = {default45, sizeof(default45)}}},
       .bytes_length = sizeof(default45)},
      {.key = {"device", "blob8"},
       .type = PJV_BYTES,
       .default_value = {PJV_BYTES, {.bytes = {default8, sizeof(default8)}}},
       .bytes_length = sizeof(default8)}};
  const pjv_file_config schema = {.path = APP,
                                  .default_id = "fixed-bytes",
                                  .params = fixed_params,
                                  .param_count = COUNT(fixed_params)};
  const pjv_ref ref8 = {APP, {"device", "blob8"}};
  const pjv_ref ref16 = {APP, {"device", "blob16"}};
  const pjv_ref ref45 = {APP, {"device", "blob45"}};
  store db = {0};
  pjv_config cfg = config_for(&db, 1);
  cfg.file_list.ptr = &schema;
  pjv* ctx = open_config(&cfg);
  bytes_are(ctx, ref8, default8, sizeof(default8));
  bytes_are(ctx, ref16, default16, sizeof(default16));
  bytes_are(ctx, ref45, default45, sizeof(default45));
  size_t text_size = 0;
  EXPECT(pjv_get_string(ctx, ref8, NULL, 0, &text_size), PJV_VALIDATION_FAILED);
  CHECK(text_size == 0);

  uint8_t data45[46] = {[1] = 0xff, [44] = 0xee};
  const uint8_t data8[8] = {[7] = 0xa1};
  const pjv_bytes value45 = {data45, 45};
  const pjv_bytes value8 = {data8, sizeof(data8)};
  pjv_entry batch[] = {{ref8, pjv_value_bytes(value8)},
                       {ref45, pjv_value_bytes((pjv_bytes){data45, 44})}};
  EXPECT(pjv_write_batch(ctx, "service", batch, COUNT(batch)), PJV_VALIDATION_FAILED);
  EXPECT(pjv_write_bytes(ctx, ref45, "service", (pjv_bytes){data45, 46}), PJV_VALIDATION_FAILED);
  EXPECT(pjv_write_bytes(ctx, ref45, "service", (pjv_bytes){data45, 0}), PJV_VALIDATION_FAILED);
  EXPECT(pjv_write_bytes(ctx, ref45, "service", (pjv_bytes){NULL, 45}), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_write_string(ctx, ref45, "service", "not bytes"), PJV_VALIDATION_FAILED);
  CHECK(!db.attempts[0]);
  bytes_are(ctx, ref8, default8, sizeof(default8));
  bytes_are(ctx, ref45, default45, sizeof(default45));

  batch[1].value = pjv_value_bytes(value45);
  EXPECT(pjv_write_batch(ctx, "service", batch, COUNT(batch)), PJV_OK);
  EXPECT(pjv_write_batch(ctx, "service", batch, COUNT(batch)), PJV_OK);
  CHECK(db.attempts[0] == 1);
  EXPECT(pjv_write_bytes(ctx, ref45, "worker", value45), PJV_DENIED);
  EXPECT(pjv_reset_threshold(ctx, APP, ref45.key), PJV_OK);
  data45[44] = 0xa2;
  db.fail_write = true;
  EXPECT(pjv_write_bytes(ctx, ref45, "worker", value45), PJV_STORAGE_ERROR);
  data45[44] = 0xee;
  bytes_are(ctx, ref45, data45, 45);
  bytes_are(ctx, ref8, data8, sizeof(data8));
  pjv_close(ctx);

  CHECK((unsigned char)db.data[0][4] == 1 && (unsigned char)db.data[0][8] == 1);
  ctx = open_config(&cfg);
  bytes_are(ctx, ref8, data8, sizeof(data8));
  bytes_are(ctx, ref16, default16, sizeof(default16));
  bytes_are(ctx, ref45, data45, 45);
  pjv_value generic;
  EXPECT(pjv_get(ctx, ref45, &generic), PJV_OK);
  CHECK(generic.type == PJV_BYTES && generic.as.bytes.length == 45);
  data45[44] = 0xa2;
  CHECK(generic.as.bytes.data[44] == 0xee);
  db.fail_write = false;
  EXPECT(pjv_write_bytes(ctx, ref45, "worker", value45), PJV_OK);
  uint8_t saved[sizeof(default45)];
  size_t saved_size;
  EXPECT(pjv_get_bytes(ctx, ref45, saved, sizeof(saved), &saved_size), PJV_OK);
  CHECK(saved_size == value45.length && !memcmp(saved, value45.data, saved_size));
  data45[44] = 0x55;
  CHECK(saved[44] == 0xa2);
  const size_t writes = db.writes[0];
  EXPECT(pjv_write_bytes(ctx, ref45, "worker", (pjv_bytes){saved, saved_size}), PJV_OK);
  CHECK(db.writes[0] == writes);
  EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
  bytes_are(ctx, ref45, default45, sizeof(default45));
  pjv_close(ctx);

  pjv_param params[3];
  CHECK(schema.param_count == COUNT(params));
  memcpy(params, schema.params, sizeof(params));
  pjv_file_config changed_schema = schema;
  changed_schema.params = params;
  cfg.file_list.ptr = &changed_schema;
  const uint8_t new_default45[45] = {[44] = 0x82};
  params[1].default_value = pjv_value_bytes((pjv_bytes){new_default45, sizeof(new_default45)});
  ctx = open_config(&cfg);
  bool changed = false;
  EXPECT(pjv_default_uuid_changed(ctx, APP, &changed), PJV_OK);
  CHECK(changed);
  bytes_are(ctx, ref45, default45, sizeof(default45));
  EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
  bytes_are(ctx, ref45, new_default45, sizeof(new_default45));
  pjv_close(ctx);

  params[1].bytes_length = 46;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  params[1].default_value = (pjv_value){0};
  EXPECT(pjv_open(&cfg, &ctx), PJV_FORMAT_ERROR);
  params[1].bytes_length = 0;
  EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
  dispose(&db);

  db = (store){0};
  params[1].bytes_length = value45.length;
  ctx = open_config(&cfg);
  EXPECT(pjv_write_bytes(ctx, ref45, "worker", value45), PJV_OK);
  pjv_close(ctx);

  params[1].bytes_length = value45.length + 1;
  EXPECT(pjv_open(&cfg, &ctx), PJV_FORMAT_ERROR);
  CHECK(!ctx && db.attempts[0] == 1);
  params[1].bytes_length = 0;
  params[1].type = PJV_STRING;
  EXPECT(pjv_open(&cfg, &ctx), PJV_FORMAT_ERROR);
  CHECK(!ctx && db.attempts[0] == 1);
  dispose(&db);
}

static void test_validation_cases(void) {
  test_invalid_config();
  test_bounds_config();
  test_integer_constraints();
  test_integer_precision_range();
  test_integer_constraint_batch();
  test_fixed_bytes();
}

static void test_update_cases(void) {
  test_revert_and_reset_threshold();
  test_batch_writes(false);
  test_batch_writes(true);
  test_large_batch();
  test_restricted_maintenance_and_recovery();
}

#if PJV_HOST_CONVERTER
static void test_device_conversion(void) {
  static const char json[] =
      "{\"format\":1,\"default_id\":\"app-defaults-a\","
      "\"groups\":{\"audio\":{\"volume\":{\"explicit\":8}}}}!";
  const size_t length = sizeof(json) - 2;
  char *bin, *converted;
  size_t bin_size, json_size;
  EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_BIN, json, length, &bin, &bin_size),
         PJV_OK);
  EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_BIN, PJV_SNAPSHOT_JSON, bin, bin_size, &converted,
                              &json_size),
         PJV_OK);
  CHECK(json_size == length && !memcmp(converted, json, length) && !converted[length]);
  pjv_snapshot_convert_free(converted);

  store db = {0};
  put_bytes(&db, 0, bin, bin_size);
  pjv_snapshot_convert_free(bin);
  pjv_config config = config_for(&db, 1);
  pjv* ctx;
  EXPECT(pjv_open_strict(&config, &ctx), PJV_OK);
  CHECK(ctx);
  number_is(ctx, APP, VOLUME, 8);
  pjv_close(ctx);

  pjv_param param = app_params[0];
  param.bounds = &(const pjv_bounds){.min = 0, .max = 7};
  pjv_file_config target = files[0];
  target.params = &param;
  target.param_count = 1;
  config.file_list.ptr = &target;
  EXPECT(pjv_open_strict(&config, &ctx), PJV_FORMAT_ERROR);
  CHECK(!ctx && db.reads[0] == 2 && !db.attempts[0]);
  dispose(&db);
}
#endif

static void test_snapshot_cases(void) {
  test_defaults_changed();
  test_snapshot_layers();
  test_snapshot_integer_schema_change();
  test_snapshot_schema_validation();
  test_snapshot_unknown_threshold();
  test_signed_zero_round_trip();
#if PJV_HOST_CONVERTER
  test_device_conversion();
#endif
}

int main(int argc, char** argv) {
  const struct {
    const char* name;
    void (*run)(void);
  } groups[] = {
      {"api", test_api_cases},        {"validation", test_validation_cases},
      {"updates", test_update_cases}, {"snapshots", test_snapshot_cases},
      {"binary", test_binary_cases},
  };
  for (size_t i = 0; i < COUNT(groups); ++i) {
    if (argc == 1) {
      groups[i].run();
    } else if (argc == 2 && !strcmp(argv[1], groups[i].name)) {
      groups[i].run();
      return EXIT_SUCCESS;
    }
  }
  if (argc != 1) {
    fprintf(stderr, "Usage: %s [api|validation|updates|snapshots|binary]\n", argv[0]);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
