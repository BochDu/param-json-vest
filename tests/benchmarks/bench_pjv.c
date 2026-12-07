#include "pjv_schema.h"
#include "test_check.h"
#include "../core/test_allocator.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char file_name[] = "parameters";
static const pjv_source source = PJV_SOURCE_INIT(benchmark, 5);

static size_t live_bytes, peak_bytes, allocation_count;

typedef union {
    max_align_t align;
    size_t size;
} allocation_header;

void *pjv_test_alloc(size_t size)
{
    if (size > SIZE_MAX - sizeof(allocation_header) || size > SIZE_MAX - live_bytes) {
        return NULL;
    }
    allocation_header *header = malloc(sizeof(*header) + size);
    if (!header) {
        return NULL;
    }
    header->size = size;
    live_bytes += size;
    if (live_bytes > peak_bytes) {
        peak_bytes = live_bytes;
    }
    ++allocation_count;
    return header + 1;
}

void pjv_test_free(void *ptr)
{
    allocation_header *header = (allocation_header *)ptr - 1;
    CHECK(live_bytes >= header->size);
    live_bytes -= header->size;
    free(header);
}

typedef struct {
    char *data;
    size_t size, capacity, commits;
} ram_store;

static pjv_status read_ram(void *user, const char *path, char **data, size_t *size)
{
    ram_store *store = user;
    (void)path;
    if (!store->data) {
        return PJV_NOT_FOUND;
    }
    *data = store->data;
    *size = store->size;
    return PJV_OK;
}

static void release_ram(void *user, char *data, size_t size)
{
    (void)user;
    (void)data;
    (void)size;
}

static pjv_status replace_ram(void *user, const char *path, const char *data, size_t size)
{
    ram_store *store = user;
    (void)path;
    if (size == SIZE_MAX) {
        return PJV_STORAGE_ERROR;
    }
    if (size + 1 > store->capacity) {
        char *buffer = realloc(store->data, size + 1);
        if (!buffer) {
            return PJV_STORAGE_ERROR;
        }
        store->data = buffer;
        store->capacity = size + 1;
    }
    memcpy(store->data, data, size);
    store->data[size] = '\0';
    store->size = size;
    ++store->commits;
    return PJV_OK;
}

static pjv_status record_commit(void *user, const char *path, const char *data, size_t size)
{
    ram_store *store = user;
    (void)path;
    CHECK(data && size);
    store->size = size;
    ++store->commits;
    return PJV_OK;
}

typedef enum { MIXED, NUMERIC, LONG_STRINGS } value_mix;

typedef struct {
    const char *name;
    size_t count, group_width;
    value_mix mix;
    bool reverse;
} scenario;

#define LONG_TEXT "Setting / \"name\" \\ line\n\t" \
    "UTF-8: \xe4\xb8\xad\xe6\x96\x87, \xf0\x9f\x8c\x8d; " \
    "The quick brown fox jumps over the lazy dog. " \
    "The same text is used for each key to isolate encoding cost. "

static pjv_value value_for(pjv_type type, size_t index, unsigned version, value_mix mix)
{
    static const char *const short_values[] = { "default", "alternate", "new/value" };
    static const char *const long_values[] = {
        LONG_TEXT LONG_TEXT "default", LONG_TEXT LONG_TEXT "variant A", LONG_TEXT LONG_TEXT "variant B"
    };
    pjv_value value = { .type = type };
    switch (type) {
    case PJV_BOOL:
        value.as.boolean = version == 2;
        break;
    case PJV_NUMBER:
        value.as.number = (double)index + (double)(version + 1) / 8.0;
        break;
    case PJV_STRING:
        value.as.string = mix == LONG_STRINGS ? long_values[version] : short_values[version];
        break;
    default:
        break;
    }
    return value;
}

typedef struct {
    char key[16], query_group[16], query_key[16];
} names;

typedef struct {
    ram_store store;
    pjv_config config;
    pjv *ctx;
    pjv_key *queries;
    pjv_entry *updates[2];
    unsigned variant;
    bool smoke;
} fixture;

typedef enum {
    OPEN_CLOSE, GET_DEFAULT, GET_OVERRIDE, GET_MISSING, WRITE_SAME, WRITE_CHANGED,
    SYNC_MATCH, REVERT_KEEP
} operation;

static pjv *open_config(const pjv_config *config)
{
    pjv *ctx;
    CHECK(pjv_open(config, &ctx) == PJV_OK);
    return ctx;
}

static double sample(fixture *f, operation op, size_t items, size_t iterations)
{
    const size_t commits = f->store.commits;
    clock_t start = f->smoke ? 0 : clock();
    switch (op) {
    case OPEN_CLOSE:
        for (size_t i = 0; i < iterations; ++i) {
            pjv_close(open_config(&f->config));
        }
        break;
    case GET_DEFAULT:
    case GET_OVERRIDE: {
        size_t key = 0;
        size_t count = f->config.file_list.ptr->param_count;
        size_t unavailable = op == GET_DEFAULT ? count - 1 : count;
        for (size_t i = 0; i < iterations; ++i) {
            pjv_value value;
            const pjv_ref ref = { file_name, f->queries[key == unavailable ? 0 : key] };
            CHECK(pjv_get(f->ctx, ref, &value) == PJV_OK);
            key += 13;
            if (key >= count) {
                key -= count;
            }
        }
        break;
    }
    case GET_MISSING:
        for (size_t i = 0; i < iterations; ++i) {
            pjv_value value;
            const pjv_ref ref = { file_name, { "group0000", "missing" } };
            CHECK(pjv_get(f->ctx, ref, &value) == PJV_NOT_FOUND);
        }
        break;
    case WRITE_SAME:
    case WRITE_CHANGED: {
        unsigned variant = f->variant;
        for (size_t i = 0; i < iterations; ++i) {
            variant ^= op == WRITE_CHANGED;
            const pjv_entry *updates = f->updates[variant];
            pjv_status status = items == 1 ? pjv_write(f->ctx, updates->ref, source.name, updates->value)
                                           : pjv_write_batch(f->ctx, source.name, updates, items);
            CHECK(status == PJV_OK);
        }
        f->variant = variant;
        break;
    }
    case SYNC_MATCH:
        for (size_t i = 0; i < iterations; ++i) {
            CHECK(pjv_sync_defaults(f->ctx, file_name) == PJV_OK);
        }
        break;
    case REVERT_KEEP:
        for (size_t i = 0; i < iterations; ++i) {
            CHECK(pjv_revert(f->ctx, file_name, PJV_REVERT_EXCEPT_LIST, f->queries, items) == PJV_OK);
        }
        break;
    }
    const clock_t end = f->smoke ? 0 : clock();
    CHECK(start != (clock_t)-1 && end != (clock_t)-1 && end >= start);
    CHECK(f->store.commits - commits == (op == WRITE_CHANGED ? iterations : 0));
    return (double)(end - start) * (1e9 / CLOCKS_PER_SEC);
}

static int compare_times(const void *lhs, const void *rhs)
{
    double a = *(const double *)lhs, b = *(const double *)rhs;
    return (a > b) - (a < b);
}

static void benchmark(const scenario *spec, fixture *f, const char *name, operation op, size_t items)
{
    if (f->smoke) {
        (void)sample(f, op, items, 1);
        return;
    }
    size_t iterations = 1;
    while (sample(f, op, items, iterations) < 15e6 && iterations < (1u << 20)) {
        iterations *= 2;
    }
    double elapsed[7];
    for (size_t i = 0; i < PJV_ARRAY_COUNT(elapsed); ++i) {
        elapsed[i] = sample(f, op, items, iterations) / (double)iterations;
    }
    qsort(elapsed, PJV_ARRAY_COUNT(elapsed), sizeof(*elapsed), compare_times);
    printf("%s,%zu,%s,%zu,%zu,%.2f\n", spec->name, spec->count, name, items, iterations,
           elapsed[PJV_ARRAY_COUNT(elapsed) / 2]);
}

static void seed(fixture *f, size_t count)
{
    CHECK(pjv_write_batch(f->ctx, source.name, f->updates[0], count) == PJV_OK);
    f->variant = 0;
}

static void benchmark_commit(const scenario *spec, fixture *f, const char *name, size_t items)
{
    size_t peak = 0, allocations = 0, bytes = 0;
    for (unsigned i = 0; i < 2; ++i) {
        peak_bytes = live_bytes;
        allocation_count = 0;
        (void)sample(f, WRITE_CHANGED, items, 1);
        if (peak_bytes > peak) {
            peak = peak_bytes;
        }
        if (allocation_count > allocations) {
            allocations = allocation_count;
        }
        if (f->store.size > bytes) {
            bytes = f->store.size;
        }
    }
    if (!f->smoke) {
        size_t iterations = 2;
        while (sample(f, WRITE_CHANGED, items, iterations) < 20e6 && iterations < (1u << 20)) {
            iterations *= 2;
        }
        double elapsed[7];
        for (size_t i = 0; i < PJV_ARRAY_COUNT(elapsed); ++i) {
            elapsed[i] = sample(f, WRITE_CHANGED, items, iterations) / (double)iterations;
        }
        qsort(elapsed, PJV_ARRAY_COUNT(elapsed), sizeof(*elapsed), compare_times);
        printf("%s,%zu,%s,%zu,%zu,%.2f,%zu,%zu,%zu\n", spec->name, spec->count, name,
               items, iterations, elapsed[PJV_ARRAY_COUNT(elapsed) / 2], peak, allocations, bytes);
    }
}

static void run_scenario(const scenario *spec, bool smoke, bool commit_only)
{
    static const pjv_bounds bounds = { -10000.0, 10000.0 };
    size_t count = spec->count;
    size_t batch = count < 64 ? count / 2 : 64;
    pjv_param *params = malloc(count * sizeof(*params));
    names *keys = malloc(count * sizeof(*keys));
    char (*groups)[16] = malloc((count / spec->group_width) * sizeof(*groups));
    fixture f = {
        .queries = malloc(count * sizeof(*f.queries)),
        .updates = { malloc(count * sizeof(*f.updates[0])), malloc(count * sizeof(*f.updates[1])) },
        .smoke = smoke
    };
    CHECK(params && groups && keys && f.queries && f.updates[0] && f.updates[1]);
    for (size_t i = 0; i < count / spec->group_width; ++i) {
        snprintf(groups[i], sizeof(groups[i]), "group%04u", (unsigned)i);
    }
    static const pjv_type mixed_types[] = { PJV_NUMBER, PJV_BOOL, PJV_STRING };
    for (size_t i = 0; i < count; ++i) {
        size_t group = i / spec->group_width;
        snprintf(keys[i].key, sizeof(keys[i].key), "key%04u", (unsigned)(i % spec->group_width));
        strcpy(keys[i].query_group, groups[group]);
        strcpy(keys[i].query_key, keys[i].key);
        f.queries[i] = (pjv_key){ keys[i].query_group, keys[i].query_key };
        pjv_type type = spec->mix == MIXED ? mixed_types[i % PJV_ARRAY_COUNT(mixed_types)] :
                        spec->mix == NUMERIC ? PJV_NUMBER : PJV_STRING;
        params[spec->reverse ? count - 1 - i : i] = (pjv_param){
            .key = { groups[group], keys[i].key }, .type = type,
            .default_value = i + 1 == count ? (pjv_value){ .type = PJV_NONE } : value_for(type, i, 0, spec->mix),
            .bounds = type == PJV_NUMBER ? &bounds : NULL
        };
        size_t edit = spec->reverse && i ? count - i : i;
        for (unsigned v = 0; v < 2; ++v) {
            f.updates[v][edit] = (pjv_entry){ { file_name, f.queries[i] }, value_for(type, i, v + 1, spec->mix) };
        }
    }
    const pjv_file_config file = {
        .path = "ram:parameters", .name = file_name, .default_id = "benchmark-v1",
        .params = params, .param_count = count
    };
    f.config = (pjv_config){
        .file_list = { .ptr = &file, .count = 1 },
        .source_list = { .ptr = &source, .count = 1 },
        .storage = { .user = &f.store, .read_all = read_ram,
                     .replace_atomic = commit_only ? record_commit : replace_ram, .release_read = release_ram }
    };

    if (commit_only) {
        f.ctx = open_config(&f.config);
        seed(&f, count);
        benchmark_commit(spec, &f, "commit-changed-1", 1);
        benchmark_commit(spec, &f, "commit-changed-batch", batch);
        benchmark_commit(spec, &f, "commit-changed-all", count);
        pjv_close(f.ctx);
    } else {
        benchmark(spec, &f, "open-missing", OPEN_CLOSE, 0);
        pjv *main_ctx = f.ctx = open_config(&f.config);
        benchmark(spec, &f, "get-builtin", GET_DEFAULT, 1);
        CHECK(pjv_sync_defaults(main_ctx, file_name) == PJV_OK && f.store.commits == 1);
        benchmark(spec, &f, "sync-matching", SYNC_MATCH, 0);
        benchmark(spec, &f, "open-matching", OPEN_CLOSE, 0);
        pjv_file_config upgraded = file;
        upgraded.default_id = "benchmark-v2";
        pjv_config newer = f.config;
        newer.file_list.ptr = &upgraded;
        f.ctx = open_config(&newer);
        benchmark(spec, &f, "get-saved-default", GET_DEFAULT, 1);
        benchmark(spec, &f, "get-missing", GET_MISSING, 1);
        pjv_close(f.ctx);
        f.ctx = main_ctx;

        seed(&f, 1);
        benchmark(spec, &f, "write-same-1", WRITE_SAME, 1);
        benchmark(spec, &f, "write-changed-1", WRITE_CHANGED, 1);
        seed(&f, batch);
        benchmark(spec, &f, "write-changed-batch", WRITE_CHANGED, batch);
        seed(&f, count);
        benchmark(spec, &f, "write-same-all", WRITE_SAME, count);
        benchmark(spec, &f, "write-changed-all", WRITE_CHANGED, count);
        benchmark(spec, &f, "get-override", GET_OVERRIDE, 1);
        benchmark(spec, &f, "revert-keep-all", REVERT_KEEP, count);
        benchmark(spec, &f, "open-overrides", OPEN_CLOSE, 0);
        pjv_close(f.ctx);
    }
    CHECK(!live_bytes);
    free(f.store.data);
    free(f.updates[1]);
    free(f.updates[0]);
    free(f.queries);
    free(groups);
    free(keys);
    free(params);
}

int main(int argc, char **argv)
{
    static const scenario scenarios[] = {
        { "small-mixed", 16, 4, MIXED, false },
        { "medium-mixed", 256, 16, MIXED, false },
        { "large-numeric", 4096, 64, NUMERIC, false },
        { "large-mixed-unsorted", 4096, 32, MIXED, true },
        { "long-utf8", 1024, 64, LONG_STRINGS, false }
    };
    const bool commit_only = argc > 1 && !strcmp(argv[1], "--commit-only");
    const int first = commit_only ? 2 : 1;
    if (argc > first + 1) {
        fprintf(stderr, "Usage: %s [--commit-only] [scenario | --smoke]\n", argv[0]);
        return EXIT_FAILURE;
    }
    const bool smoke = argc > first && !strcmp(argv[first], "--smoke");
    const char *selected = argc > first && !smoke ? argv[first] : NULL;
    if (!smoke) {
        puts(commit_only ? "scenario,parameters,operation,items,iterations,median_ns_per_call,"
                           "peak_library_heap_bytes,allocation_count,snapshot_bytes_max" :
                           "scenario,parameters,operation,items,iterations,median_ns_per_call");
    }
    for (size_t i = 0; i < PJV_ARRAY_COUNT(scenarios); ++i) {
        if (!selected || !strcmp(selected, scenarios[i].name)) {
            run_scenario(&scenarios[i], smoke, commit_only);
            if (selected) {
                return EXIT_SUCCESS;
            }
        }
    }
    if (selected) {
        fprintf(stderr, "Unknown scenario: %s\n", selected);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
