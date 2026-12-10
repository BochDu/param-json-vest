/**
 * @file pjv_snapshot_convert.h
 * @brief Optional in-memory conversion between BIN and JSON snapshots.
 */
#ifndef PJV_INCLUDE_CONVERT_PJV_SNAPSHOT_CONVERT_H_
#define PJV_INCLUDE_CONVERT_PJV_SNAPSHOT_CONVERT_H_

#include "pjv.h"

#if PJV_HOST_CONVERTER || defined(PJV_BUILD_HOST_TOOL)
#ifdef __cplusplus
extern "C" {
#endif

/** @brief Supported formats for in-memory conversion. */
typedef enum { PJV_SNAPSHOT_JSON = 1, PJV_SNAPSHOT_BIN } pjv_snapshot_format;

/**
 * @brief Convert a complete snapshot without file I/O or parameter-table validation.
 * @param[in] source Input snapshot format.
 * @param[in] target Output snapshot format, different from source.
 * @param[in] input Borrowed input bytes; JSON input does not require a terminating NUL.
 * @param[in] input_size Input length in bytes, excluding any terminating NUL.
 * @param[out] output Allocated result; JSON output is NUL-terminated.
 * @param[out] output_size Output length in bytes, excluding any terminating NUL.
 * @retval PJV_OK Conversion succeeded; release output with pjv_snapshot_convert_free().
 * @retval PJV_INVALID_ARGUMENT Invalid format or pointer argument.
 * @retval PJV_FORMAT_ERROR Invalid snapshot or unsupported encoding or numeric environment.
 * @retval PJV_NO_MEMORY Allocation failed.
 * @note On failure both outputs are unchanged. JSON requires a '.' decimal point and, where
 *       supported, FE_TONEAREST. Conversion does not change these settings. Not for ISR use.
 */
pjv_status pjv_snapshot_convert(pjv_snapshot_format source, pjv_snapshot_format target,
                                const char* input, size_t input_size, char** output,
                                size_t* output_size);

/**
 * @brief Release a conversion result with the allocator that created it.
 * @param[in] output Buffer returned on success by pjv_snapshot_convert().
 */
void pjv_snapshot_convert_free(char* output);

#ifdef __cplusplus
}
#endif
#endif

#endif
