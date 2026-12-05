#include "generated_defaults.h"
#include "test_check.h"

#include <math.h>
#include <string.h>

static pjv_status read_missing(void *user, const char *path, char **json, size_t *size)
{
    (void)user;
    (void)json;
    (void)size;
    CHECK(!strcmp(path, "board.json") || !strcmp(path, "empty.json"));
    return PJV_NOT_FOUND;
}

static void release_unexpected(void *user, char *json, size_t size)
{
    (void)user;
    (void)json;
    (void)size;
    CHECK(false);
}

static pjv_status record_commit(void *user, const char *path, const char *json, size_t size)
{
    size_t *commits = user;
    CHECK(!strcmp(path, "board.json") && size && json[0] == '{');
    ++*commits;
    return PJV_OK;
}

int main(void)
{
    const pjv_file_config files[] = {
        { .path = "board.json", PJV_FILE_FIELDS_board },
        { .path = "empty.json", PJV_FILE_FIELDS_empty }
    };
    const pjv_source source = { .name = "app", .level = 0 };
    size_t commits = 0;
    const pjv_config config = {
        .file_list = { .ptr = files, .count = sizeof(files) / sizeof(files[0]) },
        .source_list = { .ptr = &source, .count = 1 },
        .storage = { .user = &commits, .read_all = read_missing,
                     .replace_atomic = record_commit, .release_read = release_unexpected }
    };

    CHECK(!strcmp(PJV_KEY_CAPTION.file, "board"));
    CHECK(!strcmp(PJV_KEY_CAPTION.key.group, "ui?"));
    CHECK(!strcmp(PJV_KEY_CAPTION.key.key, "caption\""));
    CHECK(files[0].param_count == 4 && files[1].param_count == 0 && !files[1].params);
    pjv *ctx;
    EXPECT(pjv_open(&config, &ctx), PJV_OK);
    bool enabled;
    EXPECT(pjv_get_bool(ctx, PJV_KEY_ENABLED, &enabled), PJV_OK);
    CHECK(enabled);
    EXPECT(pjv_get_bool(ctx, (pjv_ref){ "empty", PJV_KEY_ENABLED.key }, &enabled), PJV_NOT_FOUND);

    const char *caption;
    EXPECT(pjv_get_string(ctx, PJV_KEY_CAPTION, &caption), PJV_OK);
    const char expected[] = "\xe4\xb8\xad\xe6\x96\x87\t\"" "?" "?/\"\\\n";
    CHECK(!strcmp(caption, expected));
    const char *previous = caption;
    EXPECT(pjv_get_string(ctx, PJV_KEY_UNSET, &caption), PJV_NO_VALUE);
    CHECK(caption == previous);

    double scale;
    EXPECT(pjv_get_number(ctx, PJV_KEY_SCALE, &scale), PJV_OK);
    CHECK(scale == 0 && signbit(scale));
    EXPECT(pjv_write_number(ctx, PJV_KEY_SCALE, source.name, 0.5), PJV_VALIDATION_FAILED);
    EXPECT(pjv_write_number(ctx, PJV_KEY_SCALE, source.name, 2), PJV_VALIDATION_FAILED);
    CHECK(!commits);
    EXPECT(pjv_write_number(ctx, PJV_KEY_SCALE, source.name, 1), PJV_OK);
    EXPECT(pjv_get_number(ctx, PJV_KEY_SCALE, &scale), PJV_OK);
    CHECK(scale == 1 && commits == 1);
    pjv_close(ctx);
    return EXIT_SUCCESS;
}
