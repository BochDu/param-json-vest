#include "pjv_snapshot_convert.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <wchar.h>
#include <windows.h>
typedef wchar_t path_char;
#define path_open _wfopen
#define path_remove _wremove
#define path_literal(text) L##text
#define convert_main wmain
#else
typedef char path_char;
#define path_open fopen
#define path_remove remove
#define path_literal(text) text
#define convert_main main
#endif

static void report_error(const char *message, const path_char *path, const char *detail)
{
#ifdef _WIN32
    const int size = WideCharToMultiByte(CP_UTF8, 0, path, -1, NULL, 0, NULL, NULL);
    char *utf8 = size > 0 ? malloc((size_t)size) : NULL;
    const char *label = utf8 && WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, size, NULL, NULL) ?
                        utf8 : "<path unavailable>";
#else
    const char *label = path;
#endif
    fprintf(stderr, "pjv_convert: %s '%s'%s%s\n", message, label, detail ? ": " : "", detail ? detail : "");
#ifdef _WIN32
    free(utf8);
#endif
}

static const path_char *path_suffix(const path_char *path)
{
    const path_char *suffix = NULL;
    const path_char *name = path;
    for (const path_char *p = path; *p; ++p) {
        if (*p == '/'
#ifdef _WIN32
            || *p == '\\' || *p == ':'
#endif
        ) {
            name = p + 1;
            suffix = NULL;
        } else if (*p == '.' && p != name) {
            suffix = p;
        }
    }
    return suffix;
}

static bool suffix_equals(const path_char *suffix, const char *expected)
{
    while (*suffix && *expected) {
        path_char c = *suffix++;
        if (c >= 'A' && c <= 'Z') {
            c = c - 'A' + 'a';
        }
        if (c != *expected++) {
            return false;
        }
    }
    return !*suffix && !*expected;
}

static path_char *output_path(const path_char *input, const path_char *suffix, bool to_bin)
{
    const size_t prefix = (size_t)(suffix - input);
    const path_char bin[] = path_literal(".bin"), json[] = path_literal(".json");
    const size_t tail = to_bin ? sizeof(bin) : sizeof(json);
    if (prefix > (SIZE_MAX - tail) / sizeof(path_char)) {
        return NULL;
    }
    path_char *output = malloc(prefix * sizeof(path_char) + tail);
    if (output) {
        memcpy(output, input, prefix * sizeof(path_char));
        memcpy(output + prefix, to_bin ? bin : json, tail);
    }
    return output;
}

static char *read_snapshot(const path_char *path, size_t *size)
{
    FILE *input = path_open(path, path_literal("rb"));
    if (!input) {
        return NULL;
    }
    size_t capacity = 4096, length = 0;
    char *data = malloc(capacity);
    bool complete = false;
    while (data) {
        const size_t room = capacity - length;
        const size_t count = fread(data + length, 1, room, input);
        length += count;
        if (count < room) {
            complete = feof(input) && !ferror(input);
            break;
        }
        const size_t limit = (size_t)PTRDIFF_MAX;
        if (capacity == limit) {
            break;
        }
        const size_t next_capacity = capacity > limit / 2 ? limit : capacity * 2;
        char *next = realloc(data, next_capacity);
        if (!next) {
            break;
        }
        data = next;
        capacity = next_capacity;
    }
    if (fclose(input) != 0 || !complete) {
        free(data);
        return NULL;
    }
    *size = length;
    return data;
}

static bool write_snapshot(const path_char *path, const char *data, size_t size)
{
    FILE *output = path_open(path, path_literal("wbx"));
    if (!output) {
        report_error("cannot create output", path, strerror(errno));
        return false;
    }
    const bool written = fwrite(data, 1, size, output) == size;
    if (fclose(output) != 0 || !written) {
        report_error("cannot write output", path, NULL);
        if (path_remove(path) != 0) {
            report_error("cannot remove incomplete output", path, strerror(errno));
        }
        return false;
    }
    return true;
}

int convert_main(int argc, path_char **argv)
{
    if (argc < 2 || argc > 3) {
        fputs("Usage: pjv_convert INPUT.{json,bin} [OUTPUT]\n", stderr);
        return EXIT_FAILURE;
    }
    const path_char *suffix = path_suffix(argv[1]);
    const bool to_bin = suffix && suffix_equals(suffix, ".json");
    if (!to_bin && !(suffix && suffix_equals(suffix, ".bin"))) {
        report_error("input must have a .json or .bin extension", argv[1], NULL);
        return EXIT_FAILURE;
    }
    size_t input_size;
    char *input = read_snapshot(argv[1], &input_size);
    if (!input) {
        report_error("cannot read input", argv[1], NULL);
        return EXIT_FAILURE;
    }

    const pjv_snapshot_format source = to_bin ? PJV_SNAPSHOT_JSON : PJV_SNAPSHOT_BIN;
    const pjv_snapshot_format target = to_bin ? PJV_SNAPSHOT_BIN : PJV_SNAPSHOT_JSON;
    char *result;
    size_t result_size;
    pjv_status status = pjv_snapshot_convert(source, target, input, input_size, &result, &result_size);
    free(input);
    if (status != PJV_OK) {
        char detail[32];
        snprintf(detail, sizeof(detail), "status %d", (int)status);
        report_error("cannot convert input", argv[1], detail);
        return EXIT_FAILURE;
    }

    path_char *derived = argc == 2 ? output_path(argv[1], suffix, to_bin) : NULL;
    const path_char *destination = argc == 3 ? argv[2] : derived;
    bool saved = false;
    if (destination) {
        saved = write_snapshot(destination, result, result_size);
    } else {
        report_error("cannot allocate output path", argv[1], NULL);
    }
    free(derived);
    pjv_snapshot_convert_free(result);
    return saved ? EXIT_SUCCESS : EXIT_FAILURE;
}
