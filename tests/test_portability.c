#include "pjv.h"
#include "test_allocator.h"
#include "test_check.h"

#include <parson.h>
#include <stdlib.h>
#include <string.h>

#define SNAPSHOT_PATH "flash:settings"

typedef union {
    max_align_t alignment;
    uint32_t tag;
} alloc_header;

static size_t alloc_budget = SIZE_MAX;
static size_t allocation_attempts;
static size_t live_allocations;

void *pjv_test_alloc(size_t size)
{
    ++allocation_attempts;
    if (!alloc_budget || size > SIZE_MAX - sizeof(alloc_header)) {
        return NULL;
    }
    alloc_header *block = malloc(sizeof(*block) + size);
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

void pjv_test_free(void *ptr)
{
    alloc_header *block = (alloc_header *)ptr - 1;
    CHECK(live_allocations && block->tag == UINT32_C(0x504a5654));
    --live_allocations;
    free(block);
}

static size_t host_allocations;

static void *host_alloc(size_t size)
{
    void *ptr = malloc(size);
    host_allocations += ptr != NULL;
    return ptr;
}

static void host_free(void *ptr)
{
    if (ptr) {
        CHECK(host_allocations);
        --host_allocations;
        free(ptr);
    }
}

typedef struct {
    const char *path;
    char saved[512];
    char scratch[512];
    size_t reads;
    size_t successful_reads;
    size_t releases;
    size_t writes;
    bool fail_read;
    bool fail_write;
} ram_file;

typedef struct {
    ram_file *files;
    size_t count;
    ram_file *leased;
} ram_store;

static ram_file *find_ram_file(ram_store *store, const char *path)
{
    for (size_t i = 0; i < store->count; ++i) {
        if (!strcmp(store->files[i].path, path)) {
            return &store->files[i];
        }
    }
    return NULL;
}

static pjv_status read_ram(void *user, const char *path, char **json, size_t *size)
{
    ram_store *store = user;
    ram_file *db = find_ram_file(store, path);
    CHECK(db && !store->leased);
    ++db->reads;
    if (db->fail_read) {
        return PJV_STORAGE_ERROR;
    }
    if (!db->saved[0]) {
        return PJV_NOT_FOUND;
    }
    *size = strlen(db->saved);
    memcpy(db->scratch, db->saved, *size + 1);
    *json = db->scratch;
    store->leased = db;
    ++db->successful_reads;
    return PJV_OK;
}

static void release_ram(void *user, char *json, size_t size)
{
    ram_store *store = user;
    ram_file *db = store->leased;
    CHECK(db && json == db->scratch && size == strlen(db->saved));
    CHECK(!memcmp(json, db->saved, size + 1));
    memset(json, 0, size + 1);
    store->leased = NULL;
    ++db->releases;
}

static void check_read_buffers(const ram_store *store)
{
    CHECK(!store->leased);
    for (size_t i = 0; i < store->count; ++i) {
        CHECK(store->files[i].releases == store->files[i].successful_reads);
    }
}

static pjv_status replace_ram(void *user, const char *path, const char *json, size_t size)
{
    ram_store *store = user;
    ram_file *db = find_ram_file(store, path);
    CHECK(db && !store->leased);
#if defined(PJV_USE_EXTERNAL_PARSON) && PJV_USE_EXTERNAL_PARSON
    CHECK(host_allocations > 0);
#else
    CHECK(!host_allocations);
#endif
    ++db->writes;
    if (db->fail_write || size >= sizeof(db->saved)) {
        return PJV_STORAGE_ERROR;
    }
    memcpy(db->saved, json, size);
    db->saved[size] = '\0';
    return PJV_OK;
}

static const char settings[] = "settings";
static const pjv_key route = { "app", "route" };
static const pjv_key enabled = { "app", "enabled" };
static const char saved_snapshot[] = "{\"format\":1,\"default_id\":\"old\","
                                    "\"groups\":{\"app\":{\"route\":{\"explicit\":\"old/value\",\"threshold\":5},"
                                    "\"previous\":{\"default\":\"old/default\",\"threshold\":0E+4}}}}";

static void check_route(const pjv *ctx, const char *expected)
{
    const char *result;
    CHECK(pjv_get_string(ctx, (pjv_ref){ settings, route }, &result) == PJV_OK && !strcmp(result, expected));
}

static pjv *open_with_allocation_failures(const pjv_config *config, const ram_store *store)
{
    const ram_file *last = &store->files[store->count - 1];
    const size_t start = allocation_attempts;
    pjv *ctx;
    EXPECT(pjv_open(config, &ctx), PJV_OK);
    const size_t attempts = allocation_attempts - start;
    check_read_buffers(store);
    pjv_close(ctx);
    CHECK(!live_allocations && !host_allocations);

    bool failed_after_last_read = false;
    for (size_t budget = 0; budget < attempts; ++budget) {
        const size_t reads = last->successful_reads;
        alloc_budget = budget;
        pjv_status status = pjv_open(config, &ctx);
        alloc_budget = SIZE_MAX;
        check_read_buffers(store);
        CHECK(status == PJV_NO_MEMORY || status == PJV_FORMAT_ERROR);
        CHECK(!ctx && !live_allocations && !host_allocations);
        failed_after_last_read |= last->successful_reads != reads;
    }
    CHECK(failed_after_last_read);
    EXPECT(pjv_open(config, &ctx), PJV_OK);
    check_read_buffers(store);
    CHECK(!host_allocations);
    return ctx;
}

static void write_with_failures(pjv *ctx, ram_file *db, pjv_status (*write)(pjv *),
                                pjv_key watched, const char *expected)
{
    size_t writes = db->writes, allocations = live_allocations;
    char before[sizeof(db->saved)];
    memcpy(before, db->saved, sizeof(before));
    const pjv_ref ref = { settings, watched };
    const char *borrowed;
    CHECK(pjv_get_string(ctx, ref, &borrowed) == PJV_OK && !strcmp(borrowed, expected));

    const size_t start = allocation_attempts;
    db->fail_write = true;
    EXPECT(write(ctx), PJV_STORAGE_ERROR);
    db->fail_write = false;
    const size_t attempts = allocation_attempts - start;

    for (size_t budget = 0; ; ++budget) {
        const char *current;
        CHECK(db->writes == writes + 1 && live_allocations == allocations && !host_allocations);
        CHECK(!memcmp(db->saved, before, sizeof(before)));
        CHECK(pjv_get_string(ctx, ref, &current) == PJV_OK && current == borrowed && !strcmp(current, expected));
        if (budget == attempts) {
            break;
        }
        alloc_budget = budget;
        EXPECT(write(ctx), PJV_NO_MEMORY);
        alloc_budget = SIZE_MAX;
    }
    EXPECT(write(ctx), PJV_OK);
    CHECK(db->writes == writes + 2 && !host_allocations);
}

static bool authorize(void *user, const char *file, const char *source)
{
    (void)user;
    return !strcmp(file, settings) && source && !strcmp(source, "app");
}

static pjv_status reset_route(pjv *ctx)
{
    return pjv_reset_threshold(ctx, settings, route);
}

static pjv_status set_route(pjv *ctx)
{
    return pjv_write_string(ctx, (pjv_ref){ settings, route }, "app", "new/value");
}

static pjv_status sync_defaults(pjv *ctx)
{
    return pjv_sync_defaults(ctx, settings);
}

static pjv_status revert_route(pjv *ctx)
{
    return pjv_revert(ctx, settings, PJV_REVERT_LIST, &route, 1);
}

static pjv_status write_restricted_settings(pjv *ctx)
{
    const pjv_entry entries[] = {
        { { settings, route }, pjv_value_string("restricted") },
        { { settings, enabled }, pjv_value_bool(true) }
    };
    return pjv_write_batch(ctx, "app", entries, sizeof(entries) / sizeof(entries[0]));
}

static void test_ram_storage(void)
{
    ram_file db = { .path = SNAPSHOT_PATH };
    ram_store store = { .files = &db, .count = 1 };
    const pjv_param params[] = {
        { .key = route, .type = PJV_STRING, .default_value = { PJV_STRING, { .string = "compiled" } } },
        { .key = enabled, .type = PJV_BOOL, .default_value = { PJV_BOOL, { .boolean = false } } }
    };
    pjv_file_config file = { .path = SNAPSHOT_PATH, .default_id = "current", .name = settings,
                             .params = params, .param_count = sizeof(params) / sizeof(params[0]) };
    const pjv_source source = { .name = "app", .level = 0 };
    pjv_config config = {
        .file_list = { .ptr = &file, .count = 1 },
        .source_list = { .ptr = &source, .count = 1 },
        .storage = { .user = &store, .read_all = read_ram, .replace_atomic = replace_ram }
    };
    pjv *ctx;
    EXPECT(pjv_open(&config, &ctx), PJV_INVALID_ARGUMENT);
    CHECK(!ctx && !db.reads);
    config.storage.release_read = release_ram;
    EXPECT(pjv_open(&config, &ctx), PJV_OK);
    CHECK(db.reads == 1 && !db.releases);
    const pjv_key keys[] = { route, enabled };
    const pjv_key missing = { "app", "missing" };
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
    memcpy(db.saved, "{}", sizeof("{}"));
    EXPECT(pjv_open(&config, &ctx), PJV_FORMAT_ERROR);
    CHECK(!ctx && db.reads == 3 && db.releases == 1 && !live_allocations);
    check_read_buffers(&store);

    memcpy(db.saved, saved_snapshot, sizeof(saved_snapshot));
    ctx = open_with_allocation_failures(&config, &store);
    alloc_budget = 0;
    check_route(ctx, "old/value");
    alloc_budget = SIZE_MAX;

    CHECK(set_route(ctx) == PJV_DENIED);
    write_with_failures(ctx, &db, reset_route, route, "old/value");
    check_route(ctx, "old/value");
    write_with_failures(ctx, &db, set_route, route, "old/value");
    CHECK(strstr(db.saved, "\"default_id\":\"old\""));
#if defined(PJV_USE_EXTERNAL_PARSON) && PJV_USE_EXTERNAL_PARSON
    CHECK(strstr(db.saved, "\"new/value\""));
#else
    CHECK(strstr(db.saved, "\"new\\/value\""));
#endif

    const pjv_key previous = { "app", "previous" };
    write_with_failures(ctx, &db, sync_defaults, previous, "old/default");
    const char *value;
    CHECK(pjv_get_string(ctx, (pjv_ref){ settings, previous }, &value) == PJV_NOT_FOUND);
    check_route(ctx, "new/value");
    write_with_failures(ctx, &db, revert_route, route, "new/value");
    check_route(ctx, "compiled");
    pjv_close(ctx);
    CHECK(!live_allocations);

    file.restricted_write = true;
    config.auth.cb = authorize;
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
    CHECK(pjv_get_bool(ctx, (pjv_ref){ settings, enabled }, &flag) == PJV_OK && flag);
    CHECK(pjv_write_string(ctx, (pjv_ref){ settings, route }, "app", "updated") == PJV_OK);
    check_route(ctx, "updated");
    pjv_close(ctx);
    CHECK(!live_allocations);
}

static void test_partial_open_cleanup(void)
{
    static const char second_path[] = "flash:backup";
    const pjv_param param = { .key = route, .type = PJV_STRING };
    const pjv_file_config files[] = {
        { .path = SNAPSHOT_PATH, .name = settings, .default_id = "current", .params = &param, .param_count = 1 },
        { .path = second_path, .default_id = "current", .params = &param, .param_count = 1 }
    };
    ram_file db[] = { { .path = SNAPSHOT_PATH }, { .path = second_path, .saved = "{}" } };
    ram_store store = { .files = db, .count = sizeof(db) / sizeof(db[0]) };
    const pjv_config config = {
        .file_list = { .ptr = files, .count = sizeof(files) / sizeof(files[0]) },
        .storage = { .user = &store, .read_all = read_ram, .replace_atomic = replace_ram, .release_read = release_ram }
    };
    memcpy(db[0].saved, saved_snapshot, sizeof(saved_snapshot));

    pjv *ctx;
    EXPECT(pjv_open(&config, &ctx), PJV_FORMAT_ERROR);
    CHECK(!ctx && !live_allocations && !host_allocations);
    CHECK(db[0].releases == 1 && db[1].releases == 1);
    check_read_buffers(&store);

    db[1].fail_read = true;
    EXPECT(pjv_open(&config, &ctx), PJV_STORAGE_ERROR);
    CHECK(!ctx && !live_allocations && !host_allocations);
    CHECK(db[0].releases == 2 && db[1].reads == 2 && db[1].releases == 1);
    check_read_buffers(&store);
    CHECK(!strcmp(db[0].saved, saved_snapshot) && !strcmp(db[1].saved, "{}"));

    db[1].fail_read = false;
    memcpy(db[1].saved, saved_snapshot, sizeof(saved_snapshot));
    ctx = open_with_allocation_failures(&config, &store);
    check_route(ctx, "old/value");
    const char *value;
    EXPECT(pjv_get_string(ctx, (pjv_ref){ second_path, route }, &value), PJV_OK);
    CHECK(!strcmp(value, "old/value"));
    pjv_close(ctx);
    CHECK(!live_allocations && !host_allocations && !db[0].writes && !db[1].writes);
    CHECK(!strcmp(db[0].saved, saved_snapshot) && !strcmp(db[1].saved, saved_snapshot));
}

int main(void)
{
    json_set_allocation_functions(host_alloc, host_free);
    json_set_escape_slashes(0);
    test_ram_storage();
    test_partial_open_cleanup();
    CHECK(!host_allocations);
    JSON_Value *value = json_value_init_string("host/path");
    CHECK(value);
    char *json = json_serialize_to_string(value);
    CHECK(json && host_allocations && !strcmp(json, "\"host/path\""));
    json_free_serialized_string(json);
    json_value_free(value);
    CHECK(!host_allocations);
    return EXIT_SUCCESS;
}
