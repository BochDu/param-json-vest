/**
 * @file pjv_codec.h
 * @brief Declare binary snapshot encoding, decoding, and output buffer cleanup.
 */
#ifndef PJV_CODEC_H
#define PJV_CODEC_H

#include "pjv_state.h"

enum { PJV_FORMAT_V1 = 1 };

typedef struct {
  size_t defaults;
  size_t overrides;
  bool defaults_match;
} load_counts;

/* Decode into empty tables. Strict mode checks every saved row against the schema.
   With strict off, a NULL config preserves all saved layers without a schema.
   The caller owns the input and must release any partially decoded state on failure. */
pjv_status pjv_binary_decode(pjv_file_state* file, const char* data, size_t size, bool strict);

/* Encode compiled defaults or the saved layer; overrides may be a staged table.
   Optional replacements are sorted and borrow the key pointers of existing override rows.
   Release a successful output with pjv_binary_free. */
pjv_status pjv_binary_encode(const pjv_file_state* file, const pjv_table* overrides,
                             bool builtin_defaults, const pjv_table* replacements, char** data,
                             size_t* size);
void pjv_binary_free(char* data);

#endif
