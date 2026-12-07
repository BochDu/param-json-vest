#include "pjv_schema.h"
#include "storage/posix_storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PJV_SCHEMA_EMIT PJV_SCHEMA_DECLARE
#include "params/machine.def"
#include "params/user.def"
#include "params/display.def"
#include "params/factory.def"
#include "params/private.def"
#undef PJV_SCHEMA_EMIT

#define PJV_SCHEMA_EMIT PJV_SCHEMA_DEFINE
#include "params/machine.def"
#include "params/user.def"
#include "params/display.def"
#include "params/factory.def"
#include "params/private.def"
#undef PJV_SCHEMA_EMIT

typedef enum {
    DEMO_INVALID,
    DEMO_RUN,
    DEMO_BOOT_ONLY,
    DEMO_SYNC,
    DEMO_FACTORY_SESSION,
    DEMO_PRIVATE_SESSION
} demo_mode;

enum { RUNTIME, FACTORY_LINE, SERVICE };

static const pjv_source sources[] = {
    [RUNTIME] = PJV_SOURCE_INIT(runtime, 5),
    [FACTORY_LINE] = PJV_SOURCE_INIT(factory_line, 9),
    [SERVICE] = PJV_SOURCE_INIT(service, 9)
};

/* The command only simulates a session whose identity was already verified. */
static bool authorize_write(void *user, const char *file, const char *source)
{
    const demo_mode mode = *(const demo_mode *)user;
    return (mode == DEMO_FACTORY_SESSION && !strcmp(file, "factory") &&
            !strcmp(source, sources[FACTORY_LINE].name)) ||
           (mode == DEMO_PRIVATE_SESSION && !strcmp(file, "private") &&
            !strcmp(source, sources[SERVICE].name));
}

static void print_label(pjv_ref ref, const char *when)
{
    printf("[run] %s/%s/%s %s: ", ref.file, ref.key.group, ref.key.key, when);
}

static pjv_status print_values(const pjv *ctx, const pjv_entry *entries, size_t count, const char *when)
{
    for (size_t i = 0; i < count; ++i) {
        pjv_value value;
        pjv_status status = pjv_get(ctx, entries[i].ref, &value);
        if (status != PJV_OK) {
            return status;
        }
        print_label(entries[i].ref, when);
        switch (value.type) {
            case PJV_NUMBER: printf("%g\n", value.as.number); break;
            case PJV_STRING: puts(value.as.string); break;
            case PJV_BOOL: puts(value.as.boolean ? "true" : "false"); break;
            default: puts("<no value>"); break;
        }
    }
    return PJV_OK;
}

static void report_commit(const char *path)
{
    printf("[store] committed %s\n", path);
}

int main(int argc, char **argv)
{
    const char *command = argc == 3 ? argv[2] : "run";
    demo_mode mode = DEMO_INVALID;
    if (!strcmp(command, "run")) {
        mode = DEMO_RUN;
    } else if (!strcmp(command, "boot")) {
        mode = DEMO_BOOT_ONLY;
    } else if (!strcmp(command, "sync")) {
        mode = DEMO_SYNC;
    } else if (!strcmp(command, "factory")) {
        mode = DEMO_FACTORY_SESSION;
    } else if (!strcmp(command, "private")) {
        mode = DEMO_PRIVATE_SESSION;
    }
    if (argc < 2 || argc > 3 || mode == DEMO_INVALID) {
        fprintf(stderr, "Usage: %s DIR [boot|sync|run|factory|private]\n", argv[0]);
        return EXIT_FAILURE;
    }

    pjv_file_config files[] = {
        PJV_SCHEMA_FILE(machine), PJV_SCHEMA_FILE(user), PJV_SCHEMA_FILE(display),
        PJV_SCHEMA_FILE(factory), PJV_SCHEMA_FILE(private)
    };
    const size_t file_count = PJV_ARRAY_COUNT(files);
    char paths[PJV_ARRAY_COUNT(files)][1024];
    for (size_t i = 0; i < file_count; ++i) {
        int length = snprintf(paths[i], sizeof(paths[i]), "%s/%s.%s",
                              argv[1], files[i].name, PJV_SNAPSHOT_EXTENSION);
        if (length < 0 || (size_t)length >= sizeof(paths[i])) {
            fputs("Directory path is too long\n", stderr);
            return EXIT_FAILURE;
        }
        files[i].path = paths[i];
    }
    demo_posix_options options = { .on_commit = report_commit };
    const pjv_config config = {
        .file_list = { .ptr = files, .count = file_count },
        .source_list = { .ptr = sources, .count = PJV_ARRAY_COUNT(sources) },
        .storage = demo_posix_storage(&options),
        .auth = { .cb = authorize_write, .user_ctx = &mode }
    };

    puts("[boot] Load saved snapshots and check compiled defaults");
    pjv *ctx = NULL;
    pjv_status status = pjv_open(&config, &ctx);
    if (status != PJV_OK) {
        fputs("[boot] Could not load snapshots\n", stderr);
        goto done;
    }
    for (size_t i = 0; i < file_count; ++i) {
        bool id_changed = false, uuid_changed = false;
        status = pjv_default_id_changed(ctx, files[i].name, &id_changed);
        const bool missing = status == PJV_NO_VALUE;
        if (status == PJV_OK) {
            status = pjv_default_uuid_changed(ctx, files[i].name, &uuid_changed);
        }
        if (!missing && status != PJV_OK) {
            fprintf(stderr, "[boot] Could not check defaults for %s\n", files[i].path);
            goto done;
        }
        const bool changed = id_changed || uuid_changed;
        if (changed) {
            printf("[boot] %s changed: default_id=%s, default_uuid=%s\n", files[i].name,
                   id_changed ? "yes" : "no", uuid_changed ? "yes" : "no");
        }
        if (missing || (mode == DEMO_SYNC && changed)) {
            status = pjv_sync_defaults(ctx, files[i].name);
            if (status != PJV_OK) {
                fprintf(stderr, "[boot] Could not sync %s\n", files[i].path);
                goto done;
            }
        } else if (changed) {
            printf("[boot] %s kept saved defaults; run sync to apply\n", files[i].name);
        }
        printf("[boot] %s ready (default_id=%s)\n", files[i].name, files[i].default_id);
    }

    if (mode == DEMO_RUN) {
        const char *runtime = sources[RUNTIME].name;
        const pjv_ref timeout = PJV_KEY(machine, client, connect_timeout_ms);
        double timeout_ms;
        status = pjv_get_number(ctx, timeout, &timeout_ms);
        if (status != PJV_OK) {
            goto done;
        }
        print_label(timeout, "before");
        printf("%g\n", timeout_ms);
        status = pjv_write_number(ctx, timeout, runtime, 1500);
        if (status != PJV_OK) {
            goto done;
        }
        status = pjv_get_number(ctx, timeout, &timeout_ms);
        if (status != PJV_OK) {
            goto done;
        }
        print_label(timeout, "after");
        printf("%g\n", timeout_ms);

        const pjv_ref profile = PJV_KEY(user, startup, profile);
        const char *profile_name;
        status = pjv_get_string(ctx, profile, &profile_name);
        if (status != PJV_OK) {
            goto done;
        }
        print_label(profile, "before");
        puts(profile_name);
        status = pjv_write_string(ctx, profile, runtime, "shift-a");
        if (status != PJV_OK) {
            goto done;
        }
        status = pjv_get_string(ctx, profile, &profile_name);
        if (status != PJV_OK) {
            goto done;
        }
        print_label(profile, "after");
        puts(profile_name);

        const pjv_entry display[] = {
            { PJV_KEY(display, display, brightness), pjv_value_number(8) },
            { PJV_KEY(display, display, dark_mode), pjv_value_bool(true) }
        };
        const size_t display_count = PJV_ARRAY_COUNT(display);
        status = print_values(ctx, display, display_count, "before");
        if (status != PJV_OK) {
            goto done;
        }
        status = pjv_write_batch(ctx, runtime, display, display_count);
        if (status != PJV_OK) {
            goto done;
        }
        status = print_values(ctx, display, display_count, "after");
        if (status != PJV_OK) {
            goto done;
        }
    }

    if (mode != DEMO_BOOT_ONLY && mode != DEMO_SYNC) {
        const pjv_status factory_expected = mode == DEMO_FACTORY_SESSION ? PJV_OK : PJV_DENIED;
        status = pjv_write_string(ctx, PJV_KEY(factory, metadata, serial),
                                  sources[FACTORY_LINE].name, "demo-0001");
        if (status != factory_expected) {
            status = status == PJV_OK ? PJV_VALIDATION_FAILED : status;
            goto done;
        }
        printf("[access] %s -> factory: %s\n", sources[FACTORY_LINE].name,
               status == PJV_OK ? "allowed" : "denied");

        const pjv_status private_expected = mode == DEMO_PRIVATE_SESSION ? PJV_OK : PJV_DENIED;
        status = pjv_write_string(ctx, PJV_KEY(private, service, work_order_prefix),
                                  sources[SERVICE].name, "DEMO-SERVICE");
        if (status != private_expected) {
            status = status == PJV_OK ? PJV_VALIDATION_FAILED : status;
            goto done;
        }
        printf("[access] %s -> private: %s\n", sources[SERVICE].name,
               status == PJV_OK ? "allowed" : "denied");
        status = PJV_OK;
    }

done:
    pjv_close(ctx);
    if (status != PJV_OK) {
        fprintf(stderr, "Parameter operation failed: %d\n", (int)status);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
