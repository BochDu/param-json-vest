#include "pjv_codec.h"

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
        /* Leave one byte for the JSON decoder's NUL terminator. */
        const size_t room = capacity - length - 1;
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
    data[length] = '\0';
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

    /* No device schema: preserve all stored default and override layers. */
    pjv_file_state file = {0};
    pjv_status status = to_binary ? pjv_json_decode(&file, input, input_size)
                                  : pjv_binary_decode(&file, input, input_size);
    free(input);
    if (status != PJV_OK) {
        fprintf(stderr, "pjv_convert: cannot decode input '%s' (status %d)\n", argv[2], (int)status);
        pjv_state_release(&file);
        return EXIT_FAILURE;
    }

    char *output = NULL;
    size_t output_size = 0;
    status = to_binary ? pjv_binary_encode(&file, &file.overrides, false, &output, &output_size)
                       : pjv_json_encode(&file, &file.overrides, false, &output, &output_size);
    pjv_state_release(&file);
    if (status != PJV_OK) {
        fprintf(stderr, "pjv_convert: cannot encode output '%s' (status %d)\n", argv[3], (int)status);
        return EXIT_FAILURE;
    }
    const bool saved = write_snapshot(argv[3], output, output_size);
    if (to_binary) {
        pjv_binary_free(output);
    } else {
        pjv_json_free(output);
    }
    return saved ? EXIT_SUCCESS : EXIT_FAILURE;
}
