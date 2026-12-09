/**
 * @file demo.c
 * @brief Demonstrate a single in-memory snapshot across save, close, and reopen.
 * @note The example does not provide persistence across process exits or power failures.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pjv.h"

#ifdef PJV_DEMO_NATIVE_MUTEX
#include "pjv_sync_native.h"
#endif

typedef struct {
  char data[256];
  size_t size;
} memory_snapshot;

static pjv_status read_snapshot(void* user, const char* path, char** data, size_t* size) {
  memory_snapshot* snapshot = user;
  (void)path;
  if (!snapshot->size) {
    return PJV_NOT_FOUND;
  }
  *data = snapshot->data;
  *size = snapshot->size;
  return PJV_OK;
}

static void release_snapshot(void* user, char* data, size_t size) {
  (void)user;
  (void)data;
  (void)size;
}

static pjv_status replace_snapshot(void* user, const char* path, const char* data, size_t size) {
  memory_snapshot* snapshot = user;
  (void)path;
  if (size > sizeof(snapshot->data)) {
    return PJV_STORAGE_ERROR;
  }
  memcpy(snapshot->data, data, size);
  snapshot->size = size;
  return PJV_OK;
}

static const pjv_param profile = {.key = {.group = "app", .key = "profile"},
                                  .type = PJV_STRING,
                                  .default_value = {.type = PJV_STRING, .as.string = "normal"}};

static const pjv_file_config settings = {.name = "settings",
                                         .path = "settings.bin",
                                         .default_id = "demo-v1",
                                         .params = &profile,
                                         .param_count = 1};

int main(void) {
  static const pjv_source source = {.name = "demo", .level = 1};
  memory_snapshot snapshot = {0};
  pjv_config config = {.file_list = {.ptr = &settings, .count = 1},
                       .source_list = {.ptr = &source, .count = 1},
                       .storage = {.user = &snapshot,
                                   .read_all = read_snapshot,
                                   .replace_atomic = replace_snapshot,
                                   .release_read = release_snapshot}};
#ifdef PJV_DEMO_NATIVE_MUTEX
  pjv_sync_native_mutex mutex;
  if (!pjv_sync_native_init(&mutex)) {
    fputs("Could not initialize mutex\n", stderr);
    return EXIT_FAILURE;
  }
  config.mutex = pjv_sync_native_lock(&mutex);
#endif

  pjv* ctx;
  const pjv_ref ref = {.file = settings.name, .key = profile.key};
  char value[32];
  size_t size;
  pjv_status status = pjv_open(&config, &ctx);
  if (status == PJV_OK) {
    status = pjv_get_string(ctx, ref, value, sizeof(value), &size);
    if (status == PJV_OK) {
      printf("profile = %s\n", value);
      status = pjv_write_string(ctx, ref, source.name, "eco");
    }
    pjv_close(ctx);
  }
  if (status == PJV_OK) {
    status = pjv_open(&config, &ctx);
    if (status == PJV_OK) {
      status = pjv_get_string(ctx, ref, value, sizeof(value), &size);
      pjv_close(ctx);
    }
  }
#ifdef PJV_DEMO_NATIVE_MUTEX
  pjv_sync_native_destroy(&mutex);
#endif
  if (status != PJV_OK) {
    fprintf(stderr, "Could not save and reopen profile: %d\n", (int)status);
    return EXIT_FAILURE;
  }

  printf("reopened profile = %s\n", value);
  return strcmp(value, "eco") == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
