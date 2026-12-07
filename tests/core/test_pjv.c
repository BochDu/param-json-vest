#include "pjv_schema.h"
#include "test_check.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define APP "app.json"
#define FACTORY "factory.json"

static const pjv_key VOLUME = { "audio", "volume" };
static const pjv_key TITLE = { "audio", "title" };
static const pjv_key DIAL = { "audio", "dial" };
static const pjv_key SERIAL = { "device", "serial" };

static const pjv_param app_params[] = {
    PJV_PARAM_NUMBER(audio, volume, 5, PJV_BOUNDS(0, 10)),
    PJV_PARAM_STRING(audio, title, "built-in"),
    PJV_PARAM_NUMBER(audio, dial, 0.2, NULL),
    { .key = { "screen.v1", "volume" }, .type = PJV_BOOL, .default_value = { PJV_BOOL, { .boolean = true } } },
    { .key = { "audio", "unset" }, .type = PJV_STRING }
};
static const pjv_param factory_params[] = {
    PJV_PARAM_STRING(device, serial, "unprovisioned"),
    PJV_PARAM_BOOL(device, enabled, false)
};
static const pjv_file_config files[] = {
    { .path = APP, .default_id = "app-defaults-a",
      .params = app_params, .param_count = PJV_ARRAY_COUNT(app_params) },
    { .path = FACTORY, .restricted_write = true, .default_id = "factory-defaults-a",
      .params = factory_params, .param_count = PJV_ARRAY_COUNT(factory_params) }
};
static const pjv_source sources[] = {
    PJV_SOURCE_INIT(worker, 0),
    PJV_SOURCE_INIT(service, 5),
    PJV_SOURCE_INIT(admin, 9)
};

typedef struct {
    char *data[2];
    size_t sizes[2];
    size_t reads[2];
    size_t attempts[2];
    size_t writes[2];
    bool fail_read;
    bool fail_write;
    bool allow_restricted;
    size_t auth_calls;
} store;

static size_t slot(const char *path)
{
    CHECK(!strcmp(path, APP) || !strcmp(path, FACTORY));
    return !strcmp(path, FACTORY) ? 1u : 0u;
}

static void put_bytes(store *db, size_t i, const char *bytes, size_t size)
{
    char *copy = NULL;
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

static void put(store *db, size_t i, const char *json)
{
    put_bytes(db, i, json, json ? strlen(json) : 0);
}

static void dispose(store *db)
{
    put(db, 0, NULL);
    put(db, 1, NULL);
}

static pjv_status read_memory(void *user, const char *path, char **data, size_t *size)
{
    store *db = user;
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

static void release_memory(void *user, char *data, size_t size)
{
    (void)user;
    (void)size;
    free(data);
}

static pjv_status replace_memory(void *user, const char *path, const char *data, size_t size)
{
    store *db = user;
    size_t i = slot(path);
    ++db->attempts[i];
    if (db->fail_write) {
        return PJV_STORAGE_ERROR;
    }
    put_bytes(db, i, data, size);
    ++db->writes[i];
    return PJV_OK;
}

static bool allow_write(void *user, const char *file, const char *source)
{
    store *db = user;
    CHECK(file && *file && source && *source);
    ++db->auth_calls;
    return db->allow_restricted;
}

static pjv_config config_for(store *db, size_t file_count)
{
    return (pjv_config){
        .file_list = { .ptr = files, .count = file_count },
        .source_list = { .ptr = sources, .count = COUNT(sources) },
        .storage = { .user = db, .read_all = read_memory, .replace_atomic = replace_memory,
                     .release_read = release_memory },
        .auth = { .cb = allow_write, .user_ctx = db }
    };
}

static pjv *open_config(const pjv_config *config)
{
    pjv *ctx;
    EXPECT(pjv_open(config, &ctx), PJV_OK);
    CHECK(ctx);
    return ctx;
}

static pjv_status set_number(pjv *ctx, const char *file, pjv_key key, const char *source, double n)
{
    return pjv_write_number(ctx, (pjv_ref){ file, key }, source, n);
}

static pjv_status set_string(pjv *ctx, const char *file, pjv_key key, const char *source, const char *s)
{
    return pjv_write_string(ctx, (pjv_ref){ file, key }, source, s);
}

static void number_is(const pjv *ctx, const char *file, pjv_key key, double n)
{
    double value;
    EXPECT(pjv_get_number(ctx, ((pjv_ref){ file, key }), &value), PJV_OK);
    CHECK(value == n);
}

static void string_is(const pjv *ctx, const char *file, pjv_key key, const char *s)
{
    const char *value;
    EXPECT(pjv_get_string(ctx, ((pjv_ref){ file, key }), &value), PJV_OK);
    CHECK(!strcmp(value, s));
}

static void test_read_write_rules(void)
{
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    pjv *ctx = open_config(&cfg);
    CHECK(db.reads[0] == 1 && db.attempts[0] == 0);
    number_is(ctx, APP, VOLUME, 5);
    string_is(ctx, APP, TITLE, "built-in");
    pjv_value out;
    EXPECT(pjv_get(ctx, (pjv_ref){ APP, { "screen.v1", "volume" } }, &out), PJV_OK);
    CHECK(out.type == PJV_BOOL && out.as.boolean);
    EXPECT(pjv_get(ctx, (pjv_ref){ APP, { "audio", "unset" } }, &out), PJV_NO_VALUE);
    EXPECT(pjv_get(ctx, (pjv_ref){ APP, { "audio", "other" } }, &out), PJV_NOT_FOUND);
    EXPECT(pjv_get(ctx, (pjv_ref){ FACTORY, SERIAL }, &out), PJV_NOT_FOUND);
    CHECK(out.type == PJV_BOOL && out.as.boolean);
    EXPECT(pjv_write(ctx, (pjv_ref){ APP, VOLUME }, "worker", (pjv_value){0}), PJV_INVALID_ARGUMENT);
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
    EXPECT(set_string(ctx, APP, TITLE, "worker", "abcd\x80" "efgh"), PJV_INVALID_ARGUMENT);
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
    const char *borrowed;
    EXPECT(pjv_get_string(ctx, (pjv_ref){ APP, TITLE }, &borrowed), PJV_OK);
    db.fail_write = true;
    EXPECT(set_string(ctx, APP, TITLE, "admin", "failed"), PJV_STORAGE_ERROR);
    CHECK(!strcmp(borrowed, text));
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

static void test_revert_and_reset_threshold(void)
{
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    pjv *ctx = open_config(&cfg);
    EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
    CHECK(db.attempts[0] == 0);
    EXPECT(set_number(ctx, APP, VOLUME, "admin", 9), PJV_OK);
    EXPECT(set_string(ctx, APP, TITLE, "admin", "explicit"), PJV_OK);
    const pjv_key retain[] = { TITLE, TITLE };
    const pjv_key typo = { "audio", "tit1e" };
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

#if !PJV_BINARY_SNAPSHOT
static void test_default_replacement(void)
{
    static const char old_snapshot[] =
        "{\"format\":1,\"default_id\":\"old\",\"groups\":{"
        "\"audio\":{\"removed\":{\"default\":1},\"volume\":{\"default\":2,\"threshold\":9},"
        "\"legacy\":{\"default\":\"old\",\"explicit\":\"retained\",\"threshold\":5}}}}";
    store db = {0};
    put(&db, 0, old_snapshot);
    pjv_config cfg = config_for(&db, 1);
    pjv *ctx = open_config(&cfg);
    const pjv_key removed = { "audio", "removed" };
    const pjv_key legacy = { "audio", "legacy" };
    number_is(ctx, APP, VOLUME, 2);
    number_is(ctx, APP, removed, 1);
    pjv_value out;
    EXPECT(pjv_get(ctx, (pjv_ref){ APP, TITLE }, &out), PJV_NO_VALUE);
    EXPECT(set_number(ctx, APP, VOLUME, "worker", 3), PJV_DENIED);
    EXPECT(pjv_get(ctx, (pjv_ref){ APP, DIAL }, &out), PJV_NO_VALUE);
    db.fail_write = true;
    EXPECT(pjv_sync_defaults(ctx, APP), PJV_STORAGE_ERROR);
    CHECK(!strcmp(db.data[0], old_snapshot));
    number_is(ctx, APP, VOLUME, 2);
    db.fail_write = false;
    EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
    CHECK(db.writes[0] == 1);
    number_is(ctx, APP, VOLUME, 5);
    number_is(ctx, APP, DIAL, 0.2);
    EXPECT(pjv_get(ctx, (pjv_ref){ APP, removed }, &out), PJV_NOT_FOUND);
    string_is(ctx, APP, legacy, "retained");
    CHECK(!strstr(db.data[0], "\"default\":\"old\""));
    EXPECT(set_number(ctx, APP, VOLUME, "worker", 3), PJV_DENIED);
    EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
    CHECK(db.writes[0] == 1);
    pjv_close(ctx);

    ctx = open_config(&cfg);
    string_is(ctx, APP, legacy, "retained");
    const pjv_key restore[] = { VOLUME, legacy };
    EXPECT(set_number(ctx, APP, VOLUME, "worker", 3), PJV_DENIED);
    EXPECT(pjv_revert(ctx, APP, PJV_REVERT_LIST, restore, COUNT(restore)), PJV_OK);
    EXPECT(pjv_get(ctx, (pjv_ref){ APP, legacy }, &out), PJV_NOT_FOUND);
    number_is(ctx, APP, VOLUME, 5);
    CHECK(db.writes[0] == 2 && !strstr(db.data[0], "\"threshold\""));
    pjv_close(ctx);

    put(&db, 0, "{\"format\":1,\"default_id\":\"app-defaults-a\","
                "\"groups\":{\"audio\":{\"volume\":{\"default\":4}}}}");
    ctx = open_config(&cfg);
    number_is(ctx, APP, VOLUME, 4);
    EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
    number_is(ctx, APP, VOLUME, 5);
    CHECK(db.writes[0] == 3);
    pjv_close(ctx);
    dispose(&db);
}

static void test_reset_threshold_only_rows(void)
{
    static const pjv_key threshold_only = { "legacy", "threshold-only" };
    static const pjv_key label = { "legacy", "label" };
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    put(&db, 0, "{\"format\":1,\"default_id\":\"old\",\"groups\":{"
                "\"legacy\":{\"threshold-only\":{\"threshold\":5},\"label\":{\"default\":\"saved\"}},"
                "\"audio\":{\"volume\":{\"default\":2,\"threshold\":9},\"dial\":{\"default\":3}}}}");
    pjv *ctx = open_config(&cfg);
    pjv_value value;
    EXPECT(pjv_get(ctx, (pjv_ref){ APP, threshold_only }, &value), PJV_NO_VALUE);
    db.fail_write = true;
    EXPECT(pjv_reset_threshold(ctx, APP, VOLUME), PJV_STORAGE_ERROR);
    EXPECT(set_number(ctx, APP, VOLUME, "worker", 7), PJV_DENIED);
    db.fail_write = false;
    EXPECT(pjv_reset_threshold(ctx, APP, VOLUME), PJV_OK);
    EXPECT(pjv_reset_threshold(ctx, APP, VOLUME), PJV_OK);
    CHECK(db.writes[0] == 1);
    number_is(ctx, APP, VOLUME, 2);
    EXPECT(pjv_reset_threshold(ctx, APP, threshold_only), PJV_OK);
    EXPECT(pjv_get(ctx, (pjv_ref){ APP, threshold_only }, &value), PJV_NOT_FOUND);
    CHECK(db.writes[0] == 2 && !strstr(db.data[0], "\"threshold\""));
    pjv_close(ctx);

    ctx = open_config(&cfg);
    EXPECT(pjv_get(ctx, (pjv_ref){ APP, threshold_only }, &value), PJV_NOT_FOUND);
    number_is(ctx, APP, VOLUME, 2);
    number_is(ctx, APP, DIAL, 3);
    string_is(ctx, APP, label, "saved");
    EXPECT(set_number(ctx, APP, VOLUME, "worker", 7), PJV_OK);
    pjv_close(ctx);
    dispose(&db);
}

#endif

static void test_batch_writes(bool restricted)
{
    store db = {0};
    pjv_file_config batch_files[] = { files[0], files[1] };
    batch_files[0].restricted_write = restricted;
    pjv_config cfg = config_for(&db, COUNT(batch_files));
    cfg.file_list.ptr = batch_files;
    const char *source = "service";
    pjv *ctx = open_config(&cfg);
    const char same_file[] = APP;
    const pjv_entry entries[] = {
        { { APP, TITLE }, pjv_value_string("updated") },
        { { same_file, DIAL }, pjv_value_number(0.25) },
        { { APP, VOLUME }, pjv_value_number(6) }
    };
    const pjv_entry duplicates[] = { entries[0], entries[0] };
    const pjv_entry unsorted_duplicates[] = { entries[2], entries[1], entries[2] };
    const pjv_entry wrong_type[] = { entries[0], { { APP, DIAL }, pjv_value_bool(false) } };
    const pjv_entry out_of_range[] = { entries[0], { { APP, VOLUME }, pjv_value_number(11) } };
    const pjv_entry mixed_files[] = { entries[0], { { FACTORY, SERIAL }, pjv_value_string("other") } };
    const pjv_entry no_file = { { NULL, DIAL }, entries[1].value };
    const pjv_entry invalid_key = { { APP, { "audio", "" } }, entries[1].value };
    const pjv_entry missing_key = { { APP, { "audio", "missing" } }, entries[1].value };
    EXPECT(pjv_write_batch(ctx, source, &no_file, 1), PJV_INVALID_ARGUMENT);
    EXPECT(pjv_write_batch(ctx, source, &invalid_key, 1), PJV_INVALID_ARGUMENT);
    EXPECT(pjv_write_batch(ctx, source, NULL, 1), PJV_INVALID_ARGUMENT);
    const char *const invalid_sources[] = { NULL, "" };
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
    EXPECT(pjv_write_batch(ctx, source, unsorted_duplicates, COUNT(unsorted_duplicates)), PJV_INVALID_ARGUMENT);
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
    CHECK(db.attempts[0] == 2 && db.writes[0] == 1 && db.auth_calls - calls == (restricted ? 5u : 0u));

    const pjv_entry same_values[] = { entries[2], entries[0] };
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

static void test_large_batch(void)
{
    enum { PARAM_COUNT = 256 };
    char names[PARAM_COUNT][16];
    pjv_param params[PARAM_COUNT];
    pjv_entry entries[PARAM_COUNT];
    pjv_key retained[PARAM_COUNT / 2 + 1];
    for (size_t i = 0; i < COUNT(params); ++i) {
        int length = snprintf(names[i], sizeof(names[i]), "setting_%03zu", i);
        CHECK(length > 0 && (size_t)length < sizeof(names[i]));
        params[i] = (pjv_param){
            .key = { "bulk", names[i] }, .type = PJV_NUMBER, .default_value = { .type = PJV_NUMBER }
        };
        entries[COUNT(entries) - 1 - i] = (pjv_entry){
            .ref = { APP, params[i].key }, .value = pjv_value_number((double)(i + 1))
        };
    }
    for (size_t i = 0; i < COUNT(retained) - 1; ++i) {
        retained[i] = params[COUNT(params) - 2 * (i + 1)].key;
    }
    retained[COUNT(retained) - 1] = retained[0];

    store db = {0};
    const pjv_file_config file = {
        .path = APP, .default_id = "bulk-v1", .params = params, .param_count = COUNT(params)
    };
    pjv_config cfg = config_for(&db, 1);
    cfg.file_list.ptr = &file;
    pjv *ctx = open_config(&cfg);
    EXPECT(pjv_write_batch(ctx, "service", entries, COUNT(entries)), PJV_OK);
    CHECK(db.writes[0] == 1);
    pjv_close(ctx);

    ctx = open_config(&cfg);
    db.fail_write = true;
    EXPECT(pjv_revert(ctx, APP, PJV_REVERT_EXCEPT_LIST, retained, COUNT(retained)), PJV_STORAGE_ERROR);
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

static void test_restricted_maintenance_and_recovery(void)
{
    const pjv_ref enabled = { FACTORY, { "device", "enabled" } };
    const pjv_entry entries[] = {
        { { FACTORY, SERIAL }, pjv_value_string("first") },
        { enabled, pjv_value_bool(true) }
    };
    store db = {0};
    pjv_config cfg = config_for(&db, 2);
    cfg.auth.cb = NULL;
    pjv *ctx = open_config(&cfg);
    string_is(ctx, FACTORY, SERIAL, "unprovisioned");
    EXPECT(pjv_write_batch(ctx, "worker", entries, 1), PJV_DENIED);
    EXPECT(pjv_write_batch(ctx, "worker", entries, COUNT(entries)), PJV_DENIED);
    EXPECT(set_number(ctx, FACTORY, SERIAL, "worker", 1), PJV_DENIED);
    CHECK(!db.attempts[1] && !db.auth_calls);
    EXPECT(pjv_sync_defaults(ctx, FACTORY), PJV_OK);
    EXPECT(pjv_reset_threshold(ctx, FACTORY, SERIAL), PJV_OK);
    CHECK(db.attempts[1] == 1 && db.writes[1] == 1);
    pjv_close(ctx);

    pjv_file_config revised[] = { files[0], files[1] };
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

#if !PJV_BINARY_SNAPSHOT
static void test_snapshot_numbers(void)
{
    static const struct {
        const char *token;
        double value;
        bool valid;
    } cases[] = {
        { "0e0", 0, true }, { "-0E+8", 0, true }, { "0e-2", 0, true },
        { "0.0e0", 0, true }, { "2.5e+0", 2.5, true },
        { "60.", 0, false }, { "1.e2", 0, false }, { "1e+", 0, false },
        { "00", 0, false }, { "0x10", 0, false }
    };
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    char json[256];
    for (size_t i = 0; i < COUNT(cases); ++i) {
        int len = snprintf(json, sizeof(json),
            "{\"format\":1,\"default_id\":\"v1\",\"groups\":{"
            "\"audio\":{\"volume\":{\"explicit\":%s},\"title\":{\"explicit\":\"0e0 and 60.\"}}}}",
            cases[i].token);
        CHECK(len > 0 && (size_t)len < sizeof(json));
        put(&db, 0, json);
        pjv *ctx;
        EXPECT(pjv_open(&cfg, &ctx), cases[i].valid ? PJV_OK : PJV_FORMAT_ERROR);
        if (cases[i].valid) {
            number_is(ctx, APP, VOLUME, cases[i].value);
            string_is(ctx, APP, TITLE, "0e0 and 60.");
            pjv_close(ctx);
        } else {
            CHECK(!ctx);
        }
    }
    CHECK(!db.attempts[0]);
    dispose(&db);
}

#endif

static void test_signed_zero_round_trip(void)
{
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
    pjv *ctx = open_config(&cfg);
    EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
    pjv_close(ctx);
    param.default_value.as.number = 0.0;
    ctx = open_config(&cfg);
    const pjv_ref dial = { APP, DIAL };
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

#if !PJV_BINARY_SNAPSHOT
static void test_invalid_snapshots_and_config(void)
{
    static const char *const invalid[] = {
        "{}",
        "{\"format\":3,\"default_id\":\"v1\",\"groups\":{}}",
        "{\"format\":1.00000000000000001,\"default_id\":\"v1\",\"groups\":{}}",
        "{\"format\":1,\"default_id\":\"v1\",\"groups\":{},\"unexpected\":true}",
        "{\"format\":1,\"default_id\":\"v1\",\"groups\":{}} trailing",
        "{\"format\":1,\"default_id\":\"v1\",\"groups\":{},}",
        "{\"format\":1,\"default_id\":\"v1\",\"groups\":{"
          "\"audio\":{\"volume\":{\"threshold\":1.5}}}}",
        "{\"format\":1,\"default_id\":\"v1\",\"groups\":{"
          "\"audio\":{\"volume\":{\"threshold\":4294967295.0000000001}}}}",
        "{\"format\":1,\"default_id\":\"v1\",\"groups\":{"
          "\"audio\":{\"title\":{\"explicit\":\"a\\u0000b\"}}}}",
        "{\"format\":1,\"default_id\":\"v1\",\"groups\":{},\"groups\":{}}",
        "{\"format\":1,\"default_id\":\"old\",\"groups\":{"
          "\"legacy\":{\"retired\":{\"default\":null}}}}",
        "{\"format\":1,\"default_id\":\"app-defaults-a\",\"groups\":{"
          "\"audio\":{\"volume\":{\"default\":5,\"explicit\":null}}}}"
    };
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
#if !defined(PJV_REQUIRE_RELEASE_READ) || !PJV_REQUIRE_RELEASE_READ
    cfg.storage.release_read = NULL;
#endif
    pjv *ctx;
    for (size_t i = 0; i < COUNT(invalid); ++i) {
        put(&db, 0, invalid[i]);
        EXPECT(pjv_open(&cfg, &ctx), PJV_FORMAT_ERROR);
        CHECK(!ctx && db.attempts[0] == 0 && !strcmp(db.data[0], invalid[i]));
    }
    db.fail_read = true;
    EXPECT(pjv_open(&cfg, &ctx), PJV_STORAGE_ERROR);
    db.fail_read = false;
    put(&db, 0, "{\"fo\\u0072mat\":1e0,\"default_id\":\"v1\",\"groups\":{"
                "\"audio\":{\"volume\":{\"default\":2,\"explicit\":6,\"\\u0074hreshold\":4294967295.0}}}}");
    ctx = open_config(&cfg);
    EXPECT(set_number(ctx, APP, VOLUME, "admin", 7), PJV_DENIED);
    CHECK(!db.attempts[0]);
    number_is(ctx, APP, VOLUME, 6);
    EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
    number_is(ctx, APP, VOLUME, 2);
    CHECK(strstr(db.data[0], "\"default_id\":\"v1\"") &&
          !strstr(db.data[0], "\"threshold\"") && !strstr(db.data[0], "\"explicit\""));
    pjv_close(ctx);

    ctx = open_config(&cfg);
    number_is(ctx, APP, VOLUME, 2);
    EXPECT(set_number(ctx, APP, VOLUME, "worker", 7), PJV_OK);
    pjv_close(ctx);
    dispose(&db);

    const pjv_param duplicates[] = { app_params[0], app_params[0] };
    pjv_file_config file = files[0];
    file.params = duplicates;
    file.param_count = COUNT(duplicates);
    cfg.file_list.ptr = &file;
    EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
    CHECK(!ctx);
    const pjv_param missing_type = { .key = VOLUME, .type = PJV_NONE };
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

#endif

static void test_business_api(void)
{
    static const char settings[] = "settings";
    static const char factory[] = "factory";
    store db = {0};
    pjv_file_config named[] = { files[0], files[1] };
    named[0].name = settings;
    named[1].name = factory;
    pjv_config cfg = config_for(&db, COUNT(named));
    cfg.file_list.ptr = named;

    const pjv_ref volume = { settings, VOLUME };
    const pjv_ref screen = { settings, { "screen.v1", "volume" } };
    const pjv_ref unset = { settings, { "audio", "unset" } };
    pjv *ctx = open_config(&cfg);
    pjv_value value = pjv_value_number(-1);
    EXPECT(pjv_get(ctx, (pjv_ref){ APP, VOLUME }, &value), PJV_NOT_FOUND);
    EXPECT(pjv_get(ctx, (pjv_ref){ factory, VOLUME }, &value), PJV_NOT_FOUND);
    EXPECT(pjv_get(ctx, (pjv_ref){ NULL, VOLUME }, &value), PJV_INVALID_ARGUMENT);
    EXPECT(pjv_get(ctx, (pjv_ref){ settings, { "audio", "" } }, &value), PJV_INVALID_ARGUMENT);
    EXPECT(pjv_get(ctx, volume, NULL), PJV_INVALID_ARGUMENT);
    CHECK(value.type == PJV_NUMBER && value.as.number == -1);
    number_is(ctx, settings, VOLUME, 5);

    bool flag = true;
    const char sentinel[] = "unchanged";
    const char *text = sentinel;
    double number = -1;
    EXPECT(pjv_get_bool(ctx, volume, &flag), PJV_VALIDATION_FAILED);
    EXPECT(pjv_get_number(ctx, screen, &number), PJV_VALIDATION_FAILED);
    EXPECT(pjv_get_string(ctx, volume, &text), PJV_VALIDATION_FAILED);
    EXPECT(pjv_get_string(ctx, unset, &text), PJV_NO_VALUE);
    EXPECT(pjv_get_number(ctx, (pjv_ref){ APP, VOLUME }, &number), PJV_NOT_FOUND);
    CHECK(flag && number == -1 && text == sentinel);
    EXPECT(pjv_get_bool(ctx, screen, NULL), PJV_INVALID_ARGUMENT);
    EXPECT(pjv_get_number(ctx, volume, NULL), PJV_INVALID_ARGUMENT);
    EXPECT(pjv_get_string(ctx, (pjv_ref){ settings, TITLE }, NULL), PJV_INVALID_ARGUMENT);

    EXPECT(pjv_get(ctx, screen, &value), PJV_OK);
    CHECK(value.type == PJV_BOOL && value.as.boolean);
    value.as.boolean = false;
    EXPECT(pjv_write(ctx, (pjv_ref){ APP, screen.key }, "worker", value), PJV_NOT_FOUND);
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
    named[1].name = named[0].name;
    EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
    CHECK(!ctx);
    dispose(&db);
}

static void test_bounds_config(void)
{
    static const pjv_bounds invalid[] = { { 1, 0 }, { 0, INFINITY }, { NAN, 0 } };
    static const pjv_bounds zero_only = { 0, 0 };
    store db = {0};
    pjv_param param = app_params[0];
    pjv_file_config file = files[0];
    file.params = &param;
    file.param_count = 1;
    pjv_config cfg = config_for(&db, 1);
    cfg.file_list.ptr = &file;

    pjv *ctx;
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
    const double out_of_range[] = { -0.5, 0.5 };
    for (size_t i = 0; i < COUNT(out_of_range); ++i) {
        param.default_value.as.number = out_of_range[i];
        EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
        CHECK(!ctx && !db.reads[0] && !db.attempts[0]);
    }

    param.default_value = (pjv_value){0};
    ctx = open_config(&cfg);
    double value;
    EXPECT(pjv_get_number(ctx, ((pjv_ref){ APP, VOLUME }), &value), PJV_NO_VALUE);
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

static void test_integer_constraints(void)
{
    store db = {0};
    const pjv_param integer = PJV_PARAM_INTEGER(audio, volume, 2, PJV_BOUNDS(-3, 3));
    pjv_param param = integer;
    pjv_file_config file = files[0];
    file.params = &param;
    file.param_count = 1;
    pjv_config cfg = config_for(&db, 1);
    cfg.file_list.ptr = &file;

    pjv *ctx;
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

static void test_integer_precision_range(void)
{
    static const double limit = 9007199254740992.0;
    static const double outside = 9007199254740994.0;
    store db = {0};
    pjv_param param = PJV_PARAM_INTEGER(audio, volume, 0, PJV_NO_BOUNDS);
    pjv_file_config file = files[0];
    file.params = &param;
    file.param_count = 1;
    pjv_config cfg = config_for(&db, 1);
    cfg.file_list.ptr = &file;

    pjv *ctx;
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

#define PJV_SCHEMA_EMIT PJV_SCHEMA_DEFINE
#define PJV_SCHEMA_SYMBOL PJV_SCHEMA_FILE(integer_constraints)
PJV_SCHEMA(
    (.path = APP, .default_id = "integer-defaults"),
    PJV_ROW_NUMBER(audio, dial, 0.2, PJV_NO_BOUNDS)
    PJV_ROW_INTEGER(audio, volume, 5, PJV_BOUNDS(-5, 10))
)
#undef PJV_SCHEMA_SYMBOL
#undef PJV_SCHEMA_EMIT

static void test_integer_constraint_batch(void)
{
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    cfg.file_list.ptr = &PJV_SCHEMA_FILE(integer_constraints);
    pjv *ctx = open_config(&cfg);
    pjv_entry batch[] = {
        { { APP, DIAL }, pjv_value_number(0.25) },
        { { APP, VOLUME }, pjv_value_number(3.5) }
    };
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

#if !PJV_BINARY_SNAPSHOT
static void test_integer_constraint_snapshots(void)
{
    static const char *const invalid[] = {
        "\"default\":3.5,\"explicit\":3", "\"explicit\":3.5",
        "\"default\":-6", "\"default\":3,\"explicit\":11", "\"explicit\":true"
    };
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    cfg.file_list.ptr = &PJV_SCHEMA_FILE(integer_constraints);
    for (size_t i = 0; i < COUNT(invalid); ++i) {
        char json[160];
        int len = snprintf(json, sizeof(json), "{\"format\":1,\"default_id\":\"old\","
                           "\"groups\":{\"audio\":{\"volume\":{%s}}}}", invalid[i]);
        CHECK(len > 0 && (size_t)len < sizeof(json));
        put(&db, 0, json);
        pjv *ctx;
        EXPECT(pjv_open(&cfg, &ctx), PJV_FORMAT_ERROR);
        CHECK(!ctx && !db.attempts[0] && !strcmp(db.data[0], json));
    }

    put(&db, 0, "{\"format\":1,\"default_id\":\"old\",\"groups\":{\"audio\":{"
                "\"volume\":{\"default\":3.0,\"explicit\":6e0}}}}");
    pjv *ctx = open_config(&cfg);
    number_is(ctx, APP, VOLUME, 6);
    EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
    number_is(ctx, APP, VOLUME, 3);
    pjv_close(ctx);
    dispose(&db);
}

static void test_source_levels(void)
{
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    pjv_source bindings[] = {
        { .name = "operator", .level = 2 },
        { .name = "service", .level = 5 },
        { .name = "technician", .level = UINT32_MAX - 1 },
        { .name = "owner", .level = UINT32_MAX }
    };
    cfg.source_list.ptr = bindings;
    cfg.source_list.count = COUNT(bindings);
    cfg.auth.cb = NULL;
    const char *const invalid_names[] = { NULL, "", bindings[0].name };
    pjv *ctx;
    for (size_t i = 0; i < COUNT(invalid_names); ++i) {
        bindings[1].name = invalid_names[i];
        EXPECT(pjv_open(&cfg, &ctx), PJV_INVALID_ARGUMENT);
        CHECK(!ctx && !db.reads[0]);
    }
    bindings[1].name = "service";

    put(&db, 0, "{\"format\":1,\"default_id\":\"v1\",\"groups\":{"
                "\"audio\":{\"volume\":{\"default\":5,\"explicit\":6,\"threshold\":5}}}}");
    ctx = open_config(&cfg);
    number_is(ctx, APP, VOLUME, 6);
    EXPECT(set_number(ctx, APP, VOLUME, "operator", 7), PJV_DENIED);
    CHECK(!db.attempts[0]);
    EXPECT(set_number(ctx, APP, VOLUME, "service", 7), PJV_OK);
    EXPECT(set_number(ctx, APP, VOLUME, "owner", 7), PJV_OK);
    CHECK(db.writes[0] == 2);
    pjv_close(ctx);

    ctx = open_config(&cfg);
    number_is(ctx, APP, VOLUME, 7);
    EXPECT(set_number(ctx, APP, VOLUME, "technician", 8), PJV_DENIED);
    CHECK(db.attempts[0] == 2);
    EXPECT(set_number(ctx, APP, VOLUME, "owner", 8), PJV_OK);
    EXPECT(pjv_revert(ctx, APP, PJV_REVERT_EXCEPT_LIST, NULL, 0), PJV_OK);
    number_is(ctx, APP, VOLUME, 5);
    EXPECT(set_number(ctx, APP, VOLUME, "operator", 8), PJV_OK);
    pjv_close(ctx);
    dispose(&db);
}

static void test_typed_reads_saved_values(void)
{
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    put(&db, 0, "{\"format\":1,\"default_id\":\"old\",\"groups\":{\"audio\":{"
                "\"volume\":{\"default\":2,\"explicit\":\"saved\"},\"title\":{\"default\":true}}}}");
    pjv *ctx = open_config(&cfg);
    const pjv_ref volume = { APP, VOLUME };
    const pjv_ref title = { APP, TITLE };
    double number = -1;
    const char *text = NULL;
    bool flag = false;
    EXPECT(pjv_get_number(ctx, volume, &number), PJV_VALIDATION_FAILED);
    CHECK(number == -1);
    EXPECT(pjv_get_string(ctx, volume, &text), PJV_OK);
    CHECK(!strcmp(text, "saved"));
    EXPECT(pjv_get_bool(ctx, title, &flag), PJV_OK);
    CHECK(flag && !db.attempts[0]);
    pjv_close(ctx);
    dispose(&db);
}

#endif

static void test_defaults_changed(void)
{
    store db = {0};
    pjv_param params[COUNT(app_params)];
    memcpy(params, app_params, sizeof(params));
    params[2].default_value.as.number = 0.25;
    pjv_file_config file = files[0];
    file.params = params;
    pjv_config cfg = config_for(&db, 1);
    cfg.file_list.ptr = &file;
    pjv *ctx = open_config(&cfg);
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

static void test_snapshot_layers(void)
{
    store db = {0};
    pjv_param params[] = {
        PJV_PARAM_NUMBER(g, a, 1, PJV_NO_BOUNDS),
        PJV_PARAM_NUMBER(g, b, 2, PJV_NO_BOUNDS),
        PJV_PARAM_STRING(next, label, ""),
        PJV_PARAM_NUMBER(next, added, 3, PJV_NO_BOUNDS)
    };
    const pjv_key a = params[0].key, b = params[1].key;
    const pjv_key label = params[2].key, added = params[3].key;
    pjv_file_config file = files[0];
    file.params = params;
    file.param_count = COUNT(params) - 1;
    pjv_config cfg = config_for(&db, 1);
    cfg.file_list.ptr = &file;
    pjv *ctx = open_config(&cfg);
    EXPECT(set_number(ctx, APP, a, "admin", 99), PJV_OK);
    pjv_close(ctx);

    params[1].default_value.as.number = 20;
    params[2].default_value.as.string = "new";
    file.param_count = COUNT(params);
    ctx = open_config(&cfg);
    number_is(ctx, APP, a, 99);
    number_is(ctx, APP, b, 2);
    string_is(ctx, APP, label, "");
    double value = -1;
    EXPECT(pjv_get_number(ctx, (pjv_ref){ APP, added }, &value), PJV_NO_VALUE);
    CHECK(value == -1);
    CHECK(db.writes[0] == 1);
    EXPECT(set_number(ctx, APP, a, "worker", 5), PJV_DENIED);
    EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
    EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
    CHECK(db.writes[0] == 2);
    number_is(ctx, APP, a, 99);
    number_is(ctx, APP, b, 20);
    string_is(ctx, APP, label, "new");
    number_is(ctx, APP, added, 3);
    EXPECT(set_number(ctx, APP, b, "worker", 21), PJV_OK);
    EXPECT(set_string(ctx, APP, label, "worker", ""), PJV_OK);
    pjv_close(ctx);

    ctx = open_config(&cfg);
    number_is(ctx, APP, b, 21);
    string_is(ctx, APP, label, "");
    EXPECT(set_number(ctx, APP, a, "worker", 5), PJV_DENIED);
    EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
    pjv_close(ctx);
    ctx = open_config(&cfg);
    number_is(ctx, APP, a, 1);
    number_is(ctx, APP, b, 20);
    string_is(ctx, APP, label, "new");
    pjv_close(ctx);
    dispose(&db);
}

static void test_snapshot_integer_schema_change(void)
{
    static const struct { double value; bool explicit; } invalid[] = {
        { 2.5, false }, { 2.5, true },
        { 9007199254740994.0, false }, { -9007199254740994.0, true }
    };
    for (size_t i = 0; i < COUNT(invalid); ++i) {
        store db = {0};
        pjv_param param = app_params[0];
        param.bounds = PJV_NO_BOUNDS;
        param.default_value.as.number = invalid[i].explicit ? 5 : invalid[i].value;
        pjv_file_config file = files[0];
        file.params = &param;
        file.param_count = 1;
        pjv_config cfg = config_for(&db, 1);
        cfg.file_list.ptr = &file;
        pjv *ctx = open_config(&cfg);
        if (invalid[i].explicit) {
            EXPECT(set_number(ctx, APP, VOLUME, "worker", invalid[i].value), PJV_OK);
        } else {
            EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
        }
        pjv_close(ctx);
        const size_t size = db.sizes[0];
        char *snapshot = malloc(size);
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

#if PJV_BINARY_SNAPSHOT
static void test_binary_snapshot_round_trip(void)
{
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    pjv *ctx = open_config(&cfg);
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
    EXPECT(pjv_get_number(ctx, (pjv_ref){ APP, DIAL }, &dial), PJV_OK);
    CHECK(dial == 0 && signbit(dial));
    EXPECT(pjv_revert(ctx, APP, PJV_REVERT_ALL, NULL, 0), PJV_OK);
    number_is(ctx, APP, VOLUME, 5);
    pjv_close(ctx);
    dispose(&db);
}

static void test_binary_snapshot_rejects_corruption(void)
{
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    pjv *ctx = open_config(&cfg);
    EXPECT(pjv_sync_defaults(ctx, APP), PJV_OK);
    pjv_close(ctx);
    const size_t size = db.sizes[0];
    char *good = malloc(size);
    CHECK(good);
    memcpy(good, db.data[0], size);

    char text[] = "not-a-snapshot";
    put_bytes(&db, 0, text, strlen(text));
    pjv *rejected = NULL;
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

    free(good);
    dispose(&db);
}

#if SIZE_MAX > UINT16_MAX
static void test_binary_limits(void)
{
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    const size_t limit = UINT16_MAX;
    char *text = malloc(limit + 2);
    CHECK(text);
    memset(text, 'x', limit + 1);
    text[limit] = '\0';
    pjv *ctx = open_config(&cfg);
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
    pjv_param *params = malloc(count * sizeof(*params));
    char (*keys)[6] = malloc(count * sizeof(*keys));
    CHECK(params && keys);
    for (uint32_t i = 0; i < count; ++i) {
        CHECK(snprintf(keys[i], sizeof(keys[i]), "%05" PRIu32, i) == 5);
        params[i] = (pjv_param){ .key = { "g", keys[i] }, .type = PJV_BOOL,
                                 .default_value = pjv_value_bool(true) };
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
    EXPECT(pjv_get_bool(ctx, (pjv_ref){ APP, params[limit - 1].key }, &flag), PJV_OK);
    CHECK(flag);
    pjv_close(ctx);
    file.param_count = count;
    ctx = open_config(&cfg);
    EXPECT(pjv_sync_defaults(ctx, APP), PJV_FORMAT_ERROR);
    CHECK(db.attempts[0] == 1);
    EXPECT(pjv_get_bool(ctx, (pjv_ref){ APP, params[limit].key }, &flag), PJV_NO_VALUE);
    pjv_close(ctx);
    dispose(&db);
    free(keys);
    free(params);
}
#endif

static void test_binary_cases(void)
{
    CHECK(!strcmp(PJV_SNAPSHOT_EXTENSION, "bin"));
    test_binary_snapshot_round_trip();
    test_binary_snapshot_rejects_corruption();
#if SIZE_MAX > UINT16_MAX
    test_binary_limits();
#endif
}
#endif

static void test_api_cases(void)
{
#if !PJV_BINARY_SNAPSHOT
    CHECK(!strcmp(PJV_SNAPSHOT_EXTENSION, "json"));
#endif
    test_business_api();
#if !PJV_BINARY_SNAPSHOT
    test_typed_reads_saved_values();
    test_source_levels();
#endif
    test_read_write_rules();
}

static const uint8_t default8[8] = { 0, 0xff, 0, 0x12 };
static const uint8_t default16[16] = { [15] = 0xfe };
static const uint8_t default45[45] = { [44] = 0x81 };

#define PJV_SCHEMA_EMIT PJV_SCHEMA_DEFINE
#define PJV_SCHEMA_SYMBOL PJV_SCHEMA_FILE(fixed_bytes)
PJV_SCHEMA(
    (.path = APP, .default_id = "fixed-bytes"),
    PJV_ROW_BYTES(device, blob16, 16, default16)
    PJV_ROW_BYTES(device, blob45, 45, default45)
    PJV_ROW_BYTES(device, blob8, 8, default8)
)
#undef PJV_SCHEMA_SYMBOL
#undef PJV_SCHEMA_EMIT

static void bytes_are(const pjv *ctx, pjv_ref ref, const uint8_t *expected, size_t length)
{
    pjv_bytes actual;
    EXPECT(pjv_get_bytes(ctx, ref, &actual), PJV_OK);
    CHECK(actual.length == length && !memcmp(actual.data, expected, length));
}

static void test_fixed_bytes(void)
{
    const pjv_file_config schema = PJV_SCHEMA_FILE(fixed_bytes);
    const pjv_ref ref8 = { APP, { "device", "blob8" } };
    const pjv_ref ref16 = { APP, { "device", "blob16" } };
    const pjv_ref ref45 = { APP, { "device", "blob45" } };
    store db = {0};
    pjv_config cfg = config_for(&db, 1);
    cfg.file_list.ptr = &schema;
    pjv *ctx = open_config(&cfg);
    bytes_are(ctx, ref8, default8, sizeof(default8));
    bytes_are(ctx, ref16, default16, sizeof(default16));
    bytes_are(ctx, ref45, default45, sizeof(default45));
    const char *text = NULL;
    EXPECT(pjv_get_string(ctx, ref8, &text), PJV_VALIDATION_FAILED);
    CHECK(!text);

    uint8_t data45[46] = { [1] = 0xff, [44] = 0xee };
    const uint8_t data8[8] = { [7] = 0xa1 };
    const pjv_bytes value45 = { data45, 45 };
    const pjv_bytes value8 = { data8, sizeof(data8) };
    pjv_entry batch[] = {
        { ref8, pjv_value_bytes(value8) },
        { ref45, pjv_value_bytes((pjv_bytes){ data45, 44 }) }
    };
    EXPECT(pjv_write_batch(ctx, "service", batch, COUNT(batch)), PJV_VALIDATION_FAILED);
    EXPECT(pjv_write_bytes(ctx, ref45, "service", (pjv_bytes){ data45, 46 }), PJV_VALIDATION_FAILED);
    EXPECT(pjv_write_bytes(ctx, ref45, "service", (pjv_bytes){ data45, 0 }), PJV_VALIDATION_FAILED);
    EXPECT(pjv_write_bytes(ctx, ref45, "service", (pjv_bytes){ NULL, 45 }), PJV_INVALID_ARGUMENT);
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

#if PJV_BINARY_SNAPSHOT
    CHECK((unsigned char)db.data[0][4] == 1 && (unsigned char)db.data[0][8] == 1);
#else
    CHECK(strstr(db.data[0], "\"format\":1") && strstr(db.data[0], "\"bytes\":\"00ff"));
#endif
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
    pjv_bytes saved;
    EXPECT(pjv_get_bytes(ctx, ref45, &saved), PJV_OK);
    CHECK(saved.length == value45.length && !memcmp(saved.data, value45.data, saved.length));
    data45[44] = 0x55;
    CHECK(saved.data[44] == 0xa2);
    const size_t writes = db.writes[0];
    EXPECT(pjv_write_bytes(ctx, ref45, "worker", saved), PJV_OK);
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
    const uint8_t new_default45[45] = { [44] = 0x82 };
    params[1].default_value = pjv_value_bytes((pjv_bytes){ new_default45, sizeof(new_default45) });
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

static void test_validation_cases(void)
{
    test_bounds_config();
    test_integer_constraints();
    test_integer_precision_range();
    test_integer_constraint_batch();
    test_fixed_bytes();
}

static void test_update_cases(void)
{
    test_revert_and_reset_threshold();
#if !PJV_BINARY_SNAPSHOT
    test_reset_threshold_only_rows();
#endif
    test_batch_writes(false);
    test_batch_writes(true);
    test_large_batch();
    test_restricted_maintenance_and_recovery();
}

static void test_snapshot_cases(void)
{
    test_defaults_changed();
    test_snapshot_layers();
    test_snapshot_integer_schema_change();
    test_signed_zero_round_trip();
#if !PJV_BINARY_SNAPSHOT
    test_default_replacement();
    test_integer_constraint_snapshots();
    test_snapshot_numbers();
    test_invalid_snapshots_and_config();
#endif
}

int main(int argc, char **argv)
{
    const struct { const char *name; void (*run)(void); } groups[] = {
        { "api", test_api_cases },
        { "validation", test_validation_cases },
        { "updates", test_update_cases },
        { "snapshots", test_snapshot_cases },
#if PJV_BINARY_SNAPSHOT
        { "binary", test_binary_cases },
#endif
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
#if PJV_BINARY_SNAPSHOT
        fprintf(stderr, "Usage: %s [api|validation|updates|snapshots|binary]\n", argv[0]);
#else
        fprintf(stderr, "Usage: %s [api|validation|updates|snapshots]\n", argv[0]);
#endif
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
