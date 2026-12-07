#include "pjv.h"

#if PJV_ENABLE_LOCKING
#include "pjv_sync_native.h"
#endif

#include <stdio.h>
#include <stdlib.h>

static pjv_status snapshot_missing(void *user, const char *path, char **data, size_t *size)
{
    (void)user;
    (void)path;
    (void)data;
    (void)size;
    return PJV_NOT_FOUND;
}

static pjv_status reject_snapshot_write(void *user, const char *path, const char *data, size_t size)
{
    (void)user;
    (void)path;
    (void)data;
    (void)size;
    return PJV_STORAGE_ERROR;
}

static const pjv_param profile = {
    .key = { .group = "app", .key = "profile" },
    .type = PJV_STRING,
    .default_value = { .type = PJV_STRING, .as.string = "normal" }
};

static const pjv_file_config settings = {
    .name = "settings",
    .path = "settings.bin",
    .default_id = "demo-v1",
    .params = &profile,
    .param_count = 1
};

int main(void)
{
    pjv_config config = {
        .file_list = { .ptr = &settings, .count = 1 },
        .storage = { .read_all = snapshot_missing, .replace_atomic = reject_snapshot_write }
    };
#if PJV_ENABLE_LOCKING
    pjv_sync_native_mutex mutex;
    if (!pjv_sync_native_init(&mutex)) {
        fputs("Could not initialize mutex\n", stderr);
        return EXIT_FAILURE;
    }
    config.mutex = pjv_sync_native_lock(&mutex);
#endif

    pjv *ctx;
    const pjv_ref ref = { .file = settings.name, .key = profile.key };
    char value[32];
    size_t size;
    pjv_status status = pjv_open(&config, &ctx);
    if (status == PJV_OK) {
        status = pjv_get_string(ctx, ref, value, sizeof(value), &size);
        pjv_close(ctx);
    }
#if PJV_ENABLE_LOCKING
    pjv_sync_native_destroy(&mutex);
#endif
    if (status != PJV_OK) {
        fprintf(stderr, "Could not read profile: %d\n", (int)status);
        return EXIT_FAILURE;
    }

    printf("profile = %s\n", value);
    return EXIT_SUCCESS;
}
