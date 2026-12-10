/**
 * @file pjv_store.h
 * @brief Declare internal snapshot loading and persistence of edits, reverts, and defaults.
 */
#ifndef PJV_STORE_H
#define PJV_STORE_H

#include "pjv_state.h"

/* Load one prepared file. Partial state on failure is released by the caller. */
pjv_status pjv_store_load(const pjv_storage* storage, pjv_file_state* file, bool strict);

/* Stage disposable edits and publish changes only after saving. */
pjv_status pjv_store_apply(const pjv_storage* storage, pjv_file_state* file, pjv_record* edits,
                           size_t count);
pjv_status pjv_store_revert(const pjv_storage* storage, pjv_file_state* file, pjv_revert_mode mode,
                            const pjv_key* keys, size_t count);
pjv_status pjv_store_sync_defaults(const pjv_storage* storage, pjv_file_state* file);

#endif
