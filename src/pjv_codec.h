#ifndef PJV_CODEC_H
#define PJV_CODEC_H

#include "pjv_state.h"

enum { PJV_FORMAT_V1 = 1 };

static inline bool pjv_saved_value_matches(const pjv_param *param, const pjv_value *value)
{
    return !param ||
           (!param->integer_only && param->type != PJV_BYTES && value->type != PJV_BYTES) ||
           pjv_param_value_matches(param, value);
}

typedef struct {
    size_t defaults;
    size_t overrides;
    bool defaults_match;
} load_counts;

static inline size_t builtin_default_count(const pjv_file_state *file)
{
    size_t count = 0;
    for (size_t i = 0; i < file->config->param_count; ++i) {
        count += pjv_state_param_at(file, i)->default_value.type != PJV_NONE;
    }
    return count;
}

/* Decode into empty tables. A NULL config preserves all saved layers without a schema.
   The caller owns the input and must release any partially decoded state on failure. */
pjv_status pjv_binary_decode(pjv_file_state *file, const char *data, size_t size);

/* Encode compiled defaults or the saved layer; overrides may be a staged table.
   Optional replacements are sorted and borrow the key pointers of existing override rows.
   Release a successful output with pjv_binary_free. */
pjv_status pjv_binary_encode(const pjv_file_state *file, const pjv_table *overrides,
                             bool builtin_defaults, const pjv_table *replacements,
                             char **data, size_t *size);
void pjv_binary_free(char *data);

#endif
