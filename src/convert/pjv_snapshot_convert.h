#ifndef PJV_SNAPSHOT_CONVERT_H
#define PJV_SNAPSHOT_CONVERT_H

#include "pjv.h"

#if PJV_HOST_CONVERTER || defined(PJV_BUILD_HOST_TOOL)
#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PJV_SNAPSHOT_JSON = 1,
    PJV_SNAPSHOT_BIN
} pjv_snapshot_format;

/* Convert a complete JSON or BIN snapshot without file I/O or parameter-table validation.
   JSON input does not require a NUL terminator. JSON output is NUL-terminated.
   Lengths exclude the terminator. On failure both outputs are unchanged.
   JSON requires a '.' decimal point and, where supported, FE_TONEAREST.
   Incompatible settings return PJV_FORMAT_ERROR without changing them. */
pjv_status pjv_snapshot_convert(pjv_snapshot_format source, pjv_snapshot_format target,
                                const char *input, size_t input_size,
                                char **output, size_t *output_size);
/* Release a successful result with the allocator that created it. */
void pjv_snapshot_convert_free(char *output);

#ifdef __cplusplus
}
#endif
#endif

#endif
