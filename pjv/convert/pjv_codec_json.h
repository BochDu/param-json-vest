/**
 * @file pjv_codec_json.h
 * @brief Declare the internal JSON snapshot encoder and decoder.
 */
#ifndef PJV_CODEC_JSON_H
#define PJV_CODEC_JSON_H

#include "pjv_state.h"

#if PJV_HOST_CONVERTER || defined(PJV_BUILD_HOST_TOOL)
/* Decode into empty tables. Input has a trailing NUL outside size.
   The caller owns the input and releases partial file state on failure. */
pjv_status pjv_json_decode(pjv_file_state* file, const char* data, size_t size);
/* The output size excludes the NUL; release the output with pjv_mem_free. */
pjv_status pjv_json_encode(const pjv_file_state* file, char** data, size_t* size);
#endif

#endif
