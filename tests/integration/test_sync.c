/**
 * @file test_sync.c
 * @brief Verify lock callback pairing and concurrent access with native mutexes.
 */
#include <string.h>

#include "pjv.h"
#include "test_check.h"

#ifdef PJV_TEST_SYNC_NATIVE
#include "pjv_sync_native.h"
#include "pjv_sync_native_event.h"
#if defined(_WIN32)
#include <process.h>
#endif
#endif

static const pjv_ref name_ref = {"settings", {"app", "name"}};
static const pjv_ref bytes_ref = {"settings", {"app", "bytes"}};
static const pjv_ref flag_ref = {"settings", {"app", "flag"}};
static const pjv_ref number_ref = {"settings", {"app", "number"}};
static const uint8_t initial_bytes[] = {1, 0, 2};
static const uint8_t updated_bytes[] = {3, 0, 4};

static const pjv_param params[] = {
    {.key = {"app", "bytes"},
     .type = PJV_BYTES,
     .bytes_length = sizeof(initial_bytes),
     .default_value = {PJV_BYTES, {.bytes = {initial_bytes, sizeof(initial_bytes)}}}},
    {.key = {"app", "flag"}, .type = PJV_BOOL, .default_value = {PJV_BOOL, {.boolean = true}}},
    {.key = {"app", "name"},
     .type = PJV_STRING,
     .default_value = {PJV_STRING, {.string = "original"}}},
    {.key = {"app", "number"}, .type = PJV_NUMBER, .default_value = {PJV_NUMBER, {.number = 42}}}};
static const pjv_file_config file = {.path = "ram:settings.bin",
                                     .name = "settings",
                                     .default_id = "v1",
                                     .params = params,
                                     .param_count = sizeof(params) / sizeof(params[0]),
                                     .restricted_write = true};
static const pjv_source source = {.name = "app", .level = 1};

typedef struct {
  bool held;
  size_t locks, unlocks;
} test_mutex;

typedef struct {
  char data[512];
  size_t size, saves, attempts;
  bool fail_read, fail_save;
  const test_mutex* expected_mutex;
  void (*on_save)(void* user);
  void* save_user;
} ram_db;

static void require_lock(const ram_db* db) {
  CHECK(!db->expected_mutex || db->expected_mutex->held);
}

static pjv_status read_ram(void* user, const char* path, char** data, size_t* size) {
  ram_db* db = user;
  require_lock(db);
  CHECK(!strcmp(path, file.path));
  if (db->fail_read) {
    return PJV_STORAGE_ERROR;
  }
  if (!db->size) {
    return PJV_NOT_FOUND;
  }
  *data = db->data;
  *size = db->size;
  return PJV_OK;
}

static void release_ram(void* user, char* data, size_t size) {
  ram_db* db = user;
  require_lock(db);
  CHECK(data == db->data && size == db->size);
}

static pjv_status replace_ram(void* user, const char* path, const char* data, size_t size) {
  ram_db* db = user;
  require_lock(db);
  CHECK(!strcmp(path, file.path) && size <= sizeof(db->data));
  ++db->attempts;
  if (db->on_save) {
    db->on_save(db->save_user);
  }
  if (db->fail_save) {
    return PJV_STORAGE_ERROR;
  }
  memcpy(db->data, data, size);
  db->size = size;
  ++db->saves;
  return PJV_OK;
}

static bool authorize(void* user, const char* name, const char* writer) {
  require_lock(user);
  return !strcmp(name, file.name) && !strcmp(writer, source.name);
}

static pjv_config config_for(ram_db* db) {
  return (pjv_config){.file_list = {.ptr = &file, .count = 1},
                      .source_list = {.ptr = &source, .count = 1},
                      .storage = {.user = db,
                                  .read_all = read_ram,
                                  .replace_atomic = replace_ram,
                                  .release_read = release_ram},
                      .auth = {.user_ctx = db, .cb = authorize}};
}

static void mock_lock(void* user) {
  test_mutex* mutex = user;
  CHECK(!mutex->held);
  mutex->held = true;
  ++mutex->locks;
}

static void mock_unlock(void* user) {
  test_mutex* mutex = user;
  CHECK(mutex->held);
  mutex->held = false;
  ++mutex->unlocks;
}

static void check_name(const pjv* ctx, const char* expected) {
  char text[32];
  size_t size;
  EXPECT(pjv_get_string(ctx, name_ref, text, sizeof(text), &size), PJV_OK);
  CHECK(size == strlen(expected) + 1 && !strcmp(text, expected));
}

static void check_pairs(test_mutex* mutex, size_t calls) {
  const size_t expected = PJV_ENABLE_LOCKING ? calls : 0;
  CHECK(!mutex->held && mutex->locks == expected && mutex->unlocks == expected);
  mutex->locks = mutex->unlocks = 0;
}

static void test_locking(void) {
  pjv* ctx;
  test_mutex mutex = {0};
  ram_db db = {.expected_mutex = PJV_ENABLE_LOCKING ? &mutex : NULL, .fail_read = true};
  pjv_config config = config_for(&db);
  config.mutex = (pjv_lock){.user = &mutex, .lock = mock_lock};
  EXPECT(pjv_open(&config, &ctx), PJV_ENABLE_LOCKING ? PJV_INVALID_ARGUMENT : PJV_STORAGE_ERROR);
  CHECK(!ctx);
  check_pairs(&mutex, 0);
  config.mutex.unlock = mock_unlock;
  EXPECT(pjv_open(&config, &ctx), PJV_STORAGE_ERROR);
  CHECK(!ctx);
  check_pairs(&mutex, 1);
  double number = 0;
  EXPECT(pjv_get_number(NULL, number_ref, &number), PJV_INVALID_ARGUMENT);
  db.fail_read = false;
  EXPECT(pjv_open(&config, &ctx), PJV_OK);
  check_pairs(&mutex, 1);
  bool flag = false;
  EXPECT(pjv_get_bool(ctx, flag_ref, &flag), PJV_OK);
  check_pairs(&mutex, 1);
  EXPECT(pjv_get_number(ctx, number_ref, &number), PJV_OK);
  check_pairs(&mutex, 1);
  CHECK(flag && number == 42);

  pjv_value value;
  EXPECT(pjv_get(ctx, flag_ref, &value), PJV_OK);
  CHECK(value.type == PJV_BOOL && value.as.boolean);
  check_pairs(&mutex, 1);
  EXPECT(pjv_get_default(ctx, flag_ref, &value), PJV_OK);
  CHECK(value.type == PJV_BOOL && value.as.boolean);
  check_pairs(&mutex, 1);
  EXPECT(pjv_get_explicit(ctx, flag_ref, &value), PJV_NO_VALUE);
  check_pairs(&mutex, 1);
  uint32_t threshold = 99;
  EXPECT(pjv_get_write_threshold(ctx, flag_ref, &threshold), PJV_OK);
  CHECK(threshold == 0);
  check_pairs(&mutex, 1);

  char text[24] = "untouched";
  uint8_t bytes[3] = {0};
  size_t size = 99;
  EXPECT(pjv_get_string(ctx, name_ref, text, 4, &size), PJV_BUFFER_TOO_SMALL);
  CHECK(size == sizeof("original") && !strcmp(text, "untouched"));
  check_pairs(&mutex, 1);
  EXPECT(pjv_get_bytes(ctx, bytes_ref, NULL, 0, &size), PJV_BUFFER_TOO_SMALL);
  CHECK(size == sizeof(initial_bytes));
  EXPECT(pjv_get_bytes(ctx, bytes_ref, bytes, 2, &size), PJV_BUFFER_TOO_SMALL);
  CHECK(bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 0);
  EXPECT(pjv_get_string(ctx, bytes_ref, text, sizeof(text), &size), PJV_VALIDATION_FAILED);
  check_pairs(&mutex, 3);
  EXPECT(pjv_get_string(ctx, name_ref, NULL, 1, &size), PJV_INVALID_ARGUMENT);
  EXPECT(pjv_get_string(ctx, name_ref, text, sizeof(text), NULL), PJV_INVALID_ARGUMENT);
  CHECK(size == sizeof(initial_bytes) && !strcmp(text, "untouched"));
  check_pairs(&mutex, 0);
  EXPECT(pjv_get_string(ctx, name_ref, text, sizeof("original"), &size), PJV_OK);
  CHECK(size == sizeof("original"));
  check_pairs(&mutex, 1);
  EXPECT(pjv_get_bytes(ctx, bytes_ref, bytes, sizeof(bytes), &size), PJV_OK);
  CHECK(size == sizeof(initial_bytes));
  check_pairs(&mutex, 1);

  EXPECT(pjv_sync_defaults(ctx, file.name), PJV_OK);
  check_pairs(&mutex, 1);
  EXPECT(pjv_default_id_changed(ctx, file.name, &flag), PJV_OK);
  CHECK(!flag);
  check_pairs(&mutex, 1);
  EXPECT(pjv_default_uuid_changed(ctx, file.name, &flag), PJV_OK);
  CHECK(!flag);
  check_pairs(&mutex, 1);
  const pjv_entry edits[] = {
      {bytes_ref, pjv_value_bytes((pjv_bytes){updated_bytes, sizeof(updated_bytes)})},
      {name_ref, pjv_value_string("changed")}};
  EXPECT(pjv_write_batch(ctx, source.name, edits, 2), PJV_OK);
  check_pairs(&mutex, 1);
  CHECK(!strcmp(text, "original") && !memcmp(bytes, initial_bytes, sizeof(bytes)));
  check_name(ctx, "changed");
  check_pairs(&mutex, 1);
  const ram_db before = db;
  db.fail_save = true;
  EXPECT(pjv_write_string(ctx, name_ref, source.name, "failed"), PJV_STORAGE_ERROR);
  check_pairs(&mutex, 1);
  check_name(ctx, "changed");
  check_pairs(&mutex, 1);
  CHECK(db.attempts == before.attempts + 1 && db.saves == before.saves && db.size == before.size);
  CHECK(!memcmp(db.data, before.data, db.size));
  db.fail_save = false;
  EXPECT(pjv_reset_threshold(ctx, file.name, name_ref.key), PJV_OK);
  check_pairs(&mutex, 1);
  EXPECT(pjv_revert(ctx, file.name, PJV_REVERT_ALL, NULL, 0), PJV_OK);
  check_pairs(&mutex, 1);
  check_name(ctx, "original");
  check_pairs(&mutex, 1);
  pjv_close(ctx);
  check_pairs(&mutex, 1);
  EXPECT(pjv_open(&config, &ctx), PJV_OK);
  check_name(ctx, "original");
  pjv_close(ctx);
  check_pairs(&mutex, 3);
}

#ifdef PJV_TEST_SYNC_NATIVE
typedef void (*worker_fn)(void*);
typedef struct {
  worker_fn run;
  void* arg;
#if defined(_WIN32)
  HANDLE thread;
#else
  pthread_t thread;
#endif
} worker;

#if defined(_WIN32)
static unsigned __stdcall run_worker(void* arg) {
  worker* w = arg;
  w->run(w->arg);
  return 0;
}

static void start_worker(worker* w) {
  w->thread = (HANDLE)_beginthreadex(NULL, 0, run_worker, w, 0, NULL);
  CHECK(w->thread);
}

static void join_worker(worker* w) {
  CHECK(WaitForSingleObject(w->thread, INFINITE) == WAIT_OBJECT_0);
  CHECK(CloseHandle(w->thread));
}
#else
static void* run_worker(void* arg) {
  worker* w = arg;
  w->run(w->arg);
  return NULL;
}

static void start_worker(worker* w) { CHECK(!pthread_create(&w->thread, NULL, run_worker, w)); }
static void join_worker(worker* w) { CHECK(!pthread_join(w->thread, NULL)); }
#endif

typedef struct {
  pjv* ctx;
  pjv_sync_native_event* start;
} shared_work;

static void write_many(void* arg) {
  const shared_work* work = arg;
  CHECK(pjv_sync_native_event_wait(work->start));
  for (size_t i = 0; i < 500; ++i) {
    const pjv_entry edits[] = {
        {bytes_ref, pjv_value_bytes((pjv_bytes){i % 2 ? initial_bytes : updated_bytes, 3})},
        {name_ref, pjv_value_string(i % 2 ? "original" : "alternate long text")}};
    EXPECT(pjv_write_batch(work->ctx, source.name, edits, 2), PJV_OK);
  }
}

static void read_many(void* arg) {
  const shared_work* work = arg;
  CHECK(pjv_sync_native_event_wait(work->start));
  for (size_t i = 0; i < 1000; ++i) {
    char text[32];
    uint8_t bytes[3];
    size_t size;
    EXPECT(pjv_get_string(work->ctx, name_ref, text, sizeof(text), &size), PJV_OK);
    CHECK((size == sizeof("original") && !strcmp(text, "original")) ||
          (size == sizeof("alternate long text") && !strcmp(text, "alternate long text")));
    EXPECT(pjv_get_bytes(work->ctx, bytes_ref, bytes, sizeof(bytes), &size), PJV_OK);
    CHECK(size == sizeof(bytes) &&
          (!memcmp(bytes, initial_bytes, size) || !memcmp(bytes, updated_bytes, size)));
  }
}

static void test_concurrent_reads(void) {
  ram_db db = {0};
  pjv_config config = config_for(&db);
  pjv* ctx;
  pjv_sync_native_mutex mutex;
  CHECK(pjv_sync_native_init(&mutex));
  config.mutex = pjv_sync_native_lock(&mutex);
  EXPECT(pjv_open(&config, &ctx), PJV_OK);
  pjv_sync_native_event start;
  CHECK(pjv_sync_native_event_init(&start));
  shared_work work = {ctx, &start};
  worker threads[] = {{.run = write_many, .arg = &work},
                      {.run = read_many, .arg = &work},
                      {.run = read_many, .arg = &work}};
  for (size_t i = 0; i < sizeof(threads) / sizeof(threads[0]); ++i) {
    start_worker(&threads[i]);
  }
  CHECK(pjv_sync_native_event_set(&start));
  for (size_t i = 0; i < sizeof(threads) / sizeof(threads[0]); ++i) {
    join_worker(&threads[i]);
  }
  CHECK(db.saves == 500);
  check_name(ctx, "original");
  pjv_close(ctx);
  pjv_sync_native_destroy(&mutex);
  CHECK(pjv_sync_native_event_destroy(&start));
}

typedef struct {
  pjv* ctx;
  pjv_lock native;
  pjv_sync_native_event attempted, saving, proceed;
} contention_case;

static void signal_and_lock(void* user) {
  contention_case* test = user;
  CHECK(pjv_sync_native_event_set(&test->attempted));
  test->native.lock(test->native.user);
}

static void unlock_native(void* user) {
  contention_case* test = user;
  test->native.unlock(test->native.user);
}

static void hold_save(void* user) {
  contention_case* test = user;
  CHECK(pjv_sync_native_event_set(&test->saving));
  CHECK(pjv_sync_native_event_wait(&test->proceed));
}

static void blocked_write(void* arg) {
  const contention_case* test = arg;
  EXPECT(pjv_write_string(test->ctx, name_ref, source.name, "committed"), PJV_OK);
}

static void queued_read(void* arg) {
  const contention_case* test = arg;
  check_name(test->ctx, "committed");
}

static void test_close_after_join(void) {
  pjv_sync_native_mutex mutex;
  CHECK(pjv_sync_native_init(&mutex));
  contention_case test = {.native = pjv_sync_native_lock(&mutex)};
  CHECK(pjv_sync_native_event_init(&test.attempted));
  CHECK(pjv_sync_native_event_init(&test.saving));
  CHECK(pjv_sync_native_event_init(&test.proceed));
  ram_db db = {.on_save = hold_save, .save_user = &test};
  pjv_config config = config_for(&db);
  config.mutex = (pjv_lock){.user = &test, .lock = signal_and_lock, .unlock = unlock_native};
  EXPECT(pjv_open(&config, &test.ctx), PJV_OK);

  worker writer = {.run = blocked_write, .arg = &test}, reader = {.run = queued_read, .arg = &test};
  start_worker(&writer);
  CHECK(pjv_sync_native_event_wait(&test.saving));
  CHECK(pjv_sync_native_event_reset(&test.attempted));
  start_worker(&reader);
  CHECK(pjv_sync_native_event_wait(&test.attempted));
  CHECK(pjv_sync_native_event_set(&test.proceed));
  join_worker(&writer);
  join_worker(&reader);
  CHECK(db.saves == 1);
  pjv_close(test.ctx);
  EXPECT(pjv_open(&config, &test.ctx), PJV_OK);
  check_name(test.ctx, "committed");
  pjv_close(test.ctx);
  pjv_sync_native_destroy(&mutex);
  CHECK(pjv_sync_native_event_destroy(&test.proceed));
  CHECK(pjv_sync_native_event_destroy(&test.saving));
  CHECK(pjv_sync_native_event_destroy(&test.attempted));
}
#endif

int main(int argc, char** argv) {
#ifdef PJV_TEST_SYNC_NATIVE
  if (argc == 2 && !strcmp(argv[1], "--native")) {
    test_concurrent_reads();
    test_close_after_join();
    return EXIT_SUCCESS;
  }
#endif
  (void)argv;
  CHECK(argc == 1);
  test_locking();
  return EXIT_SUCCESS;
}
