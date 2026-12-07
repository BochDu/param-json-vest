#include "pjv.h"
#include "test_allocator.h"
#include "test_check.h"

#if defined(PJV_ENABLE_SNAPSHOT_CONVERT) && PJV_ENABLE_SNAPSHOT_CONVERT
#include "pjv_snapshot_convert.h"
#endif
#if !PJV_BINARY_SNAPSHOT
#include <parson.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SNAPSHOT_PATH "flash:settings"
#define RAM_CAPACITY 512

typedef union {
    max_align_t alignment;
    uint32_t tag;
} alloc_header;

static size_t alloc_budget = SIZE_MAX;
static size_t allocation_attempts;
static size_t live_allocations;
static size_t watched_size;
static size_t watched_allocations;

void *pjv_test_alloc(size_t size)
{
    ++allocation_attempts;
    if (watched_size && size == watched_size) {
        ++watched_allocations;
    }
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

#if !PJV_BINARY_SNAPSHOT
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
#endif

static void check_host_allocator_unused(void)
{
#if !PJV_BINARY_SNAPSHOT
    CHECK(!host_allocations);
#endif
}

typedef struct {
    const char *path;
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

static void set_ram_snapshot(ram_file *db, const void *data, size_t size)
{
    CHECK(size <= sizeof(db->saved));
    memcpy(db->saved, data, size);
    db->saved_size = size;
}

static void check_ram_snapshot(const ram_file *db, const void *data, size_t size)
{
    CHECK(db->saved_size == size && !memcmp(db->saved, data, size));
}

static pjv_status read_ram(void *user, const char *path, char **data, size_t *size)
{
    ram_store *store = user;
    ram_file *db = find_ram_file(store, path);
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
#if PJV_BINARY_SNAPSHOT
    db->scratch[*size] = '!'; /* Binary reads do not promise a trailing NUL. */
#else
    db->scratch[*size] = '\0';
#endif
    *data = db->scratch;
    store->leased = db;
    ++db->successful_reads;
    return PJV_OK;
}

static void release_ram(void *user, char *data, size_t size)
{
    ram_store *store = user;
    ram_file *db = store->leased;
    CHECK(db && data == db->scratch);
    check_ram_snapshot(db, data, size);
#if !PJV_BINARY_SNAPSHOT
    CHECK(data[size] == '\0');
#endif
    memset(data, 0, size + 1);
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

static pjv_status replace_ram(void *user, const char *path, const char *data, size_t size)
{
    ram_store *store = user;
    ram_file *db = find_ram_file(store, path);
    CHECK(db && !store->leased);
    check_host_allocator_unused();
    ++db->writes;
    if (db->fail_write || size > sizeof(db->saved)) {
        return PJV_STORAGE_ERROR;
    }
    set_ram_snapshot(db, data, size);
    return PJV_OK;
}

static const char settings[] = "settings";
static const pjv_key route = { "app", "route" };
static const pjv_key enabled = { "app", "enabled" };
static const char invalid_snapshot[] = "{}";
#if PJV_BINARY_SNAPSHOT
static const unsigned char saved_snapshot[] = {
    'P', 'J', 'V', 'B', 1, 0, 0, 0, 1, 0, 0, 0, /* version, flags, reserved, format */
    3, 0, 'o', 'l', 'd', 1, 0,                  /* default ID, group count */
    3, 0, 'a', 'p', 'p', 2, 0,                  /* group name, row count */
    8, 0, 'p', 'r', 'e', 'v', 'i', 'o', 'u', 's', 1, 3, /* string default */
    11, 0, 'o', 'l', 'd', '/', 'd', 'e', 'f', 'a', 'u', 'l', 't',
    5, 0, 'r', 'o', 'u', 't', 'e', 6, 3,       /* explicit string and threshold */
    9, 0, 'o', 'l', 'd', '/', 'v', 'a', 'l', 'u', 'e', 5, 0, 0, 0,
    0x4f, 0x4c, 0x77, 0xf3                     /* CRC32 */
};
static const size_t saved_snapshot_size = sizeof(saved_snapshot);
#else
static const char saved_snapshot[] = "{\"format\":1,\"default_id\":\"old\","
                                    "\"groups\":{\"app\":{\"route\":{\"explicit\":\"old/value\",\"threshold\":5},"
                                    "\"previous\":{\"default\":\"old/default\",\"threshold\":0E+4}}}}";
static const size_t saved_snapshot_size = sizeof(saved_snapshot) - 1;
#endif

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
    CHECK(!live_allocations);
    check_host_allocator_unused();

    bool failed_after_last_read = false;
    for (size_t budget = 0; budget < attempts; ++budget) {
        const size_t reads = last->successful_reads;
        alloc_budget = budget;
        pjv_status status = pjv_open(config, &ctx);
        alloc_budget = SIZE_MAX;
        check_read_buffers(store);
        EXPECT(status, PJV_NO_MEMORY);
        CHECK(!ctx && !live_allocations);
        check_host_allocator_unused();
        failed_after_last_read |= last->successful_reads != reads;
    }
    CHECK(failed_after_last_read);
    EXPECT(pjv_open(config, &ctx), PJV_OK);
    check_read_buffers(store);
    check_host_allocator_unused();
    return ctx;
}

static void write_with_failures(pjv *ctx, ram_file *db, pjv_status (*write)(pjv *),
                                pjv_key watched, const char *expected)
{
    size_t writes = db->writes, allocations = live_allocations;
    size_t size = db->saved_size;
    char before[sizeof(db->saved)];
    memcpy(before, db->saved, size);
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
        CHECK(db->writes == writes + 1 && live_allocations == allocations);
        check_host_allocator_unused();
        check_ram_snapshot(db, before, size);
        CHECK(pjv_get_string(ctx, ref, &current) == PJV_OK && current == borrowed && !strcmp(current, expected));
        if (budget == attempts) {
            break;
        }
        alloc_budget = budget;
        EXPECT(write(ctx), PJV_NO_MEMORY);
        alloc_budget = SIZE_MAX;
    }
    EXPECT(write(ctx), PJV_OK);
    CHECK(db->writes == writes + 2);
    check_host_allocator_unused();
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
#if !PJV_BINARY_SNAPSHOT
    char snapshot[sizeof(db.saved) + 1];
    memcpy(snapshot, db.saved, db.saved_size);
    snapshot[db.saved_size] = '\0';
    CHECK(strstr(snapshot, "\"default_id\":\"old\""));
    CHECK(strstr(snapshot, "\"new\\/value\""));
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
    ram_file db[] = { { .path = SNAPSHOT_PATH }, { .path = second_path } };
    ram_store store = { .files = db, .count = sizeof(db) / sizeof(db[0]) };
    const pjv_config config = {
        .file_list = { .ptr = files, .count = sizeof(files) / sizeof(files[0]) },
        .storage = { .user = &store, .read_all = read_ram, .replace_atomic = replace_ram, .release_read = release_ram }
    };
    set_ram_snapshot(&db[0], saved_snapshot, saved_snapshot_size);
    set_ram_snapshot(&db[1], invalid_snapshot, sizeof(invalid_snapshot) - 1);

    pjv *ctx;
    EXPECT(pjv_open(&config, &ctx), PJV_FORMAT_ERROR);
    CHECK(!ctx && !live_allocations);
    check_host_allocator_unused();
    CHECK(db[0].releases == 1 && db[1].releases == 1);
    check_read_buffers(&store);

    db[1].fail_read = true;
    EXPECT(pjv_open(&config, &ctx), PJV_STORAGE_ERROR);
    CHECK(!ctx && !live_allocations);
    check_host_allocator_unused();
    CHECK(db[0].releases == 2 && db[1].reads == 2 && db[1].releases == 1);
    check_read_buffers(&store);
    check_ram_snapshot(&db[0], saved_snapshot, saved_snapshot_size);
    check_ram_snapshot(&db[1], invalid_snapshot, sizeof(invalid_snapshot) - 1);

    db[1].fail_read = false;
    set_ram_snapshot(&db[1], saved_snapshot, saved_snapshot_size);
    ctx = open_with_allocation_failures(&config, &store);
    check_route(ctx, "old/value");
    const char *value;
    EXPECT(pjv_get_string(ctx, (pjv_ref){ second_path, route }, &value), PJV_OK);
    CHECK(!strcmp(value, "old/value"));
    pjv_close(ctx);
    CHECK(!live_allocations && !db[0].writes && !db[1].writes);
    check_host_allocator_unused();
    check_ram_snapshot(&db[0], saved_snapshot, saved_snapshot_size);
    check_ram_snapshot(&db[1], saved_snapshot, saved_snapshot_size);
}

#if !PJV_BINARY_SNAPSHOT
static void test_json_bytes_open(void)
{
    static const uint8_t builtin[37] = {0};
    const pjv_param param = { .key = route, .type = PJV_BYTES, .bytes_length = sizeof(builtin),
                              .default_value = { .type = PJV_BYTES, .as.bytes = { builtin, sizeof(builtin) } } };
    const pjv_file_config file = { .path = SNAPSHOT_PATH, .name = settings, .default_id = "current",
                                   .params = &param, .param_count = 1 };
    ram_file db = { .path = SNAPSHOT_PATH };
    ram_store store = { .files = &db, .count = 1 };
    const pjv_config config = {
        .file_list = { .ptr = &file, .count = 1 },
        .storage = { .user = &store, .read_all = read_ram, .replace_atomic = replace_ram, .release_read = release_ram }
    };
    static const struct {
        char first, last;
        pjv_status status;
        size_t payload_allocations;
    } cases[] = {
        { '0', '0', PJV_OK, 0 },
        { 'A', '0', PJV_OK, 1 },
        { 'A', 'g', PJV_FORMAT_ERROR, 0 }
    };
    char hex[2 * sizeof(builtin) + 1];
    memset(hex, '0', sizeof(hex) - 1);
    hex[sizeof(hex) - 1] = '\0';
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        hex[0] = cases[i].first;
        hex[sizeof(hex) - 2] = cases[i].last;
        char input[256];
        int length = snprintf(input, sizeof(input), "{\"format\":1,\"default_id\":\"current\",\"groups\":{"
                              "\"app\":{\"route\":{\"default\":{\"bytes\":\"%s\"}}}}}", hex);
        CHECK(length > 0 && (size_t)length < sizeof(input));
        set_ram_snapshot(&db, input, (size_t)length);
        watched_size = sizeof(builtin);
        watched_allocations = 0;
        pjv *ctx;
        EXPECT(pjv_open(&config, &ctx), cases[i].status);
        watched_size = 0;
        CHECK(watched_allocations == cases[i].payload_allocations);
        if (cases[i].status == PJV_OK) {
            pjv_bytes value;
            EXPECT(pjv_get_bytes(ctx, (pjv_ref){ settings, route }, &value), PJV_OK);
            CHECK(value.length == sizeof(builtin));
            CHECK(value.data[0] == (cases[i].first == '0' ? 0 : 0xa0));
            pjv_close(ctx);
        } else {
            CHECK(!ctx);
        }
        CHECK(!live_allocations && !db.writes);
        check_read_buffers(&store);
    }
}
#endif

#if defined(PJV_ENABLE_SNAPSHOT_CONVERT) && PJV_ENABLE_SNAPSHOT_CONVERT
static void check_conversion_allocation_failures(pjv_snapshot_format source, pjv_snapshot_format target,
                                                 const char *input, size_t input_size)
{
    const size_t live_before = live_allocations;
    const size_t start = allocation_attempts;
    char *output;
    size_t output_size;
    EXPECT(pjv_snapshot_convert(source, target, input, input_size, &output, &output_size), PJV_OK);
    pjv_snapshot_convert_free(output);
    const size_t attempts = allocation_attempts - start;
    CHECK(attempts > 1 && live_allocations == live_before);

    char marker;
    for (size_t budget = 0; budget < attempts; ++budget) {
        output = &marker;
        output_size = 123;
        alloc_budget = budget;
        pjv_status status = pjv_snapshot_convert(source, target, input, input_size, &output, &output_size);
        alloc_budget = SIZE_MAX;
        EXPECT(status, PJV_NO_MEMORY);
        CHECK(output == &marker && output_size == 123 && live_allocations == live_before);
    }
}

static void test_snapshot_bytes_wire_format(void)
{
    enum { byte_count = 258, length_offset = 27, payload_offset = 29,
           checksum_offset = payload_offset + byte_count };
    static const unsigned char snapshot[checksum_offset + 4] = {
        'P', 'J', 'V', 'B', 1, 0, 0, 0, 1, 0, 0, 0,
        1, 0, 'x', 1, 0, 1, 0, 'a', 1, 0, 1, 0, 'b', 2, 4,
        2, 1, 0, 0xff,
        [checksum_offset - 1] = 0x81,
        [checksum_offset] = 0xc9, 0xfb, 0x63, 0x49
    };
    char hex[2 * byte_count + 1];
    memset(hex, '0', sizeof(hex) - 1);
    memcpy(hex, "00ff", 4);
    memcpy(hex + sizeof(hex) - 3, "81", 3);
    char json[sizeof(hex) + 100];
    int length = snprintf(json, sizeof(json), "{\"format\":1,\"default_id\":\"x\",\"groups\":{"
                          "\"a\":{\"b\":{\"explicit\":{\"bytes\":\"%s\"}}}}}", hex);
    CHECK(length > 0 && (size_t)length < sizeof(json));

    char *result;
    size_t size;
    EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_BIN, PJV_SNAPSHOT_JSON,
                                (const char *)snapshot, sizeof(snapshot), &result, &size), PJV_OK);
    CHECK(size == (size_t)length && !memcmp(result, json, size));
    pjv_snapshot_convert_free(result);
    EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_BIN,
                                json, (size_t)length, &result, &size), PJV_OK);
    CHECK(size == sizeof(snapshot) && !memcmp(result, snapshot, size));
    pjv_snapshot_convert_free(result);

    static const unsigned char invalid[][6] = {
        { 0, 0, 0xc9, 0x68, 0xfc, 0xa4 }, /* Empty value, with matching CRC32. */
        { 3, 1, 0x2e, 0x1a, 0xab, 0x35 }  /* Claims one more byte than present. */
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        unsigned char bad[sizeof(snapshot)];
        memcpy(bad, snapshot, sizeof(bad));
        memcpy(bad + length_offset, invalid[i], 2);
        memcpy(bad + checksum_offset, invalid[i] + 2, 4);
        result = json;
        size = 0;
        EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_BIN, PJV_SNAPSHOT_JSON,
                                    (const char *)bad, sizeof(bad), &result, &size), PJV_FORMAT_ERROR);
        CHECK(result == json && !size && !live_allocations);
    }
}

static void test_snapshot_bytes_allocations(void)
{
    static const char input[] = "{\"format\":1,\"default_id\":\"old\",\"groups\":{\"app\":{"
                                "\"fixed\":{\"default\":{\"bytes\":\"00ff\"},"
                                "\"explicit\":{\"bytes\":\"ff00\"}}}}}";
    char *bin;
    size_t bin_size;
    EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_BIN, input, sizeof(input) - 1,
                                &bin, &bin_size), PJV_OK);
    check_conversion_allocation_failures(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_BIN, input, sizeof(input) - 1);
    check_conversion_allocation_failures(PJV_SNAPSHOT_BIN, PJV_SNAPSHOT_JSON, bin, bin_size);
    pjv_snapshot_convert_free(bin);
    CHECK(!live_allocations);
}

static void test_snapshot_json_metadata(void)
{
    static const struct {
        const char *format;
        const char *threshold;
        pjv_status status;
        bool has_threshold;
    } examples[] = {
        { "1.000e+0", "429496729500e-2", PJV_OK, true },
        { "1", "-0.000e+3", PJV_OK, false },
        { "1", "4294967296", PJV_FORMAT_ERROR, false },
        { "1", "4294967295.0000000001", PJV_FORMAT_ERROR, false },
        { "1", "1.00000000000000001", PJV_FORMAT_ERROR, false },
        { "1", "-0.001", PJV_FORMAT_ERROR, false },
        { "1.00000000000000001", "1", PJV_FORMAT_ERROR, false },
        { "0.99999999999999999", "1", PJV_FORMAT_ERROR, false }
    };
    for (size_t i = 0; i < sizeof(examples) / sizeof(examples[0]); ++i) {
        char input[256];
        int length = snprintf(input, sizeof(input),
                              "{\"format\":%s,\"default_id\":\"old\",\"groups\":{\"app\":{"
                              "\"route\":{\"explicit\":1.00000000000000001,\"threshold\":%s}}}}",
                              examples[i].format, examples[i].threshold);
        CHECK(length > 0 && (size_t)length < sizeof(input));
        char *bin = input;
        size_t bin_size = 123;
        EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_BIN, input, (size_t)length,
                                    &bin, &bin_size), examples[i].status);
        if (examples[i].status != PJV_OK) {
            CHECK(bin == input && bin_size == 123);
            continue;
        }
        char *json;
        size_t json_size;
        EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_BIN, PJV_SNAPSHOT_JSON, bin, bin_size,
                                    &json, &json_size), PJV_OK);
        const char *threshold = strstr(json, "\"threshold\":");
        if (examples[i].has_threshold) {
            CHECK(threshold && !strncmp(threshold, "\"threshold\":4294967295}",
                                        sizeof("\"threshold\":4294967295}") - 1));
            CHECK(strstr(json, "\"explicit\":1,"));
        } else {
            CHECK(!threshold && strstr(json, "\"explicit\":1}"));
        }
        CHECK(json_size == strlen(json));
        pjv_snapshot_convert_free(json);
        pjv_snapshot_convert_free(bin);
    }
    CHECK(!live_allocations);
}

static void test_snapshot_conversion(void)
{
    static const char expected[] = "{\"format\":1,\"default_id\":\"old\",\"groups\":{\"app\":{"
                                   "\"enabled\":{\"default\":false},\"lock\":{\"threshold\":9},"
                                   "\"route\":{\"explicit\":\"old\\/value\",\"threshold\":5}}}}";
    char input[sizeof(expected) - 1];
    memcpy(input, expected, sizeof(input));

    char *bin;
    size_t bin_size;
    EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_BIN, input, sizeof(input), &bin, &bin_size), PJV_OK);
    CHECK(!memcmp(input, expected, sizeof(input)) && bin_size > 4 && !memcmp(bin, "PJVB", 4));
    char *json;
    size_t json_size;
    EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_BIN, PJV_SNAPSHOT_JSON, bin, bin_size, &json, &json_size), PJV_OK);
    CHECK(json_size == strlen(json));
    char *round_trip;
    size_t round_trip_size;
    EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_BIN, json, json_size,
                                &round_trip, &round_trip_size), PJV_OK);
    CHECK(round_trip_size == bin_size && !memcmp(round_trip, bin, bin_size));
    pjv_snapshot_convert_free(round_trip);

    const pjv_param params[] = { { .key = enabled, .type = PJV_BOOL }, { .key = route, .type = PJV_STRING } };
    const pjv_file_config file = { .path = SNAPSHOT_PATH, .name = settings, .default_id = "current",
                                   .params = params, .param_count = sizeof(params) / sizeof(params[0]) };
    ram_file db = { .path = SNAPSHOT_PATH };
    ram_store store = { .files = &db, .count = 1 };
    const pjv_config config = {
        .file_list = { .ptr = &file, .count = 1 },
        .storage = { .user = &store, .read_all = read_ram, .replace_atomic = replace_ram, .release_read = release_ram }
    };
#if PJV_BINARY_SNAPSHOT
    set_ram_snapshot(&db, bin, bin_size);
#else
    set_ram_snapshot(&db, json, json_size);
#endif
    pjv *ctx;
    EXPECT(pjv_open(&config, &ctx), PJV_OK);
    check_route(ctx, "old/value");
    pjv_close(ctx);
    check_read_buffers(&store);
    CHECK(!db.writes);

    check_conversion_allocation_failures(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_BIN, input, sizeof(input));
    check_conversion_allocation_failures(PJV_SNAPSHOT_BIN, PJV_SNAPSHOT_JSON, bin, bin_size);

    char *untouched = input;
    size_t untouched_size = 123;
    EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_JSON, input, sizeof(input),
                                &untouched, &untouched_size), PJV_INVALID_ARGUMENT);
    EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_JSON, PJV_SNAPSHOT_BIN, NULL, sizeof(input),
                                &untouched, &untouched_size), PJV_INVALID_ARGUMENT);
    bin[bin_size - 1] ^= 1;
    EXPECT(pjv_snapshot_convert(PJV_SNAPSHOT_BIN, PJV_SNAPSHOT_JSON, bin, bin_size,
                                &untouched, &untouched_size), PJV_FORMAT_ERROR);
    CHECK(untouched == input && untouched_size == 123 && !memcmp(input, expected, sizeof(input)));
    pjv_snapshot_convert_free(json);
    pjv_snapshot_convert_free(bin);
    pjv_snapshot_convert_free(NULL);
    CHECK(!live_allocations);
    check_host_allocator_unused();
}
#endif

int main(void)
{
#if !PJV_BINARY_SNAPSHOT
    json_set_allocation_functions(host_alloc, host_free);
    json_set_escape_slashes(0);
#endif
    test_ram_storage();
    test_partial_open_cleanup();
#if defined(PJV_ENABLE_SNAPSHOT_CONVERT) && PJV_ENABLE_SNAPSHOT_CONVERT
    test_snapshot_conversion();
    test_snapshot_bytes_wire_format();
    test_snapshot_bytes_allocations();
    test_snapshot_json_metadata();
#endif
#if !PJV_BINARY_SNAPSHOT
    test_json_bytes_open();
    CHECK(!host_allocations);
    JSON_Value *value = json_value_init_string("host/path");
    CHECK(value);
    char *json = json_serialize_to_string(value);
    CHECK(json && host_allocations && !strcmp(json, "\"host/path\""));
    json_free_serialized_string(json);
    json_value_free(value);
    CHECK(!host_allocations);
#endif
    return EXIT_SUCCESS;
}
