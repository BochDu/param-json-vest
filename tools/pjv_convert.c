#include "pjv_snapshot_convert.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *read_snapshot(const char *path, size_t *size)
{
    FILE *input = fopen(path, "rb");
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
        const size_t max_capacity = (size_t)PTRDIFF_MAX;
        if (capacity == max_capacity) {
            break;
        }
        const size_t next_capacity = capacity > max_capacity / 2 ? max_capacity : capacity * 2;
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

static bool write_snapshot(const char *path, const char *data, size_t size)
{
    FILE *output = fopen(path, "wbx");
    if (!output) {
        fprintf(stderr, "pjv_convert: cannot create output '%s': %s\n", path, strerror(errno));
        return false;
    }
    const bool written = fwrite(data, 1, size, output) == size;
    if (fclose(output) != 0 || !written) {
        fprintf(stderr, "pjv_convert: cannot write output '%s'\n", path);
        if (remove(path) != 0) {
            fprintf(stderr, "pjv_convert: cannot remove incomplete output '%s': %s\n", path, strerror(errno));
        }
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc != 4 || (strcmp(argv[1], "json-to-bin") && strcmp(argv[1], "bin-to-json"))) {
        fprintf(stderr, "Usage: pjv_convert {json-to-bin|bin-to-json} INPUT OUTPUT\n");
        return EXIT_FAILURE;
    }
    const bool to_binary = !strcmp(argv[1], "json-to-bin");
    size_t input_size;
    char *input = read_snapshot(argv[2], &input_size);
    if (!input) {
        fprintf(stderr, "pjv_convert: cannot read input '%s'\n", argv[2]);
        return EXIT_FAILURE;
    }

    const pjv_snapshot_format source = to_binary ? PJV_SNAPSHOT_JSON : PJV_SNAPSHOT_BIN;
    const pjv_snapshot_format target = to_binary ? PJV_SNAPSHOT_BIN : PJV_SNAPSHOT_JSON;
    char *output;
    size_t output_size;
    pjv_status status = pjv_snapshot_convert(source, target, input, input_size, &output, &output_size);
    free(input);
    if (status != PJV_OK) {
        fprintf(stderr, "pjv_convert: cannot convert input '%s' (status %d)\n", argv[2], (int)status);
        return EXIT_FAILURE;
    }
    const bool saved = write_snapshot(argv[3], output, output_size);
    pjv_snapshot_convert_free(output);
    return saved ? EXIT_SUCCESS : EXIT_FAILURE;
}
