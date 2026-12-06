#ifndef PJV_SNAPSHOT_CONVERT_H
#define PJV_SNAPSHOT_CONVERT_H

#include "pjv.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PJV_SNAPSHOT_JSON = 1,
    PJV_SNAPSHOT_BIN
} pjv_snapshot_format;

/* Requires a build with snapshot conversion enabled. Convert one complete
   snapshot between distinct formats without I/O or a device parameter table.
   Pass the input byte length without a trailing NUL in either format. Input
   is borrowed and unmodified. On success, release *output with
   pjv_snapshot_convert_free; *output_size excludes the JSON terminator.
   On failure, both outputs are unchanged. Invalid, unsupported or
   unrepresentable snapshots can return PJV_FORMAT_ERROR; allocation failure
   returns PJV_NO_MEMORY. */
pjv_status pjv_snapshot_convert(pjv_snapshot_format source, pjv_snapshot_format target,
                                const char *input, size_t input_size,
                                char **output, size_t *output_size);

/* Release a conversion result. A NULL pointer is allowed. */
void pjv_snapshot_convert_free(char *output);

#ifdef __cplusplus
}
#endif
#endif
