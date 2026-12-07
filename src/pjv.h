#ifndef PJV_H
#define PJV_H

#include "pjv_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pjv pjv;

typedef enum {
    PJV_OK = 0,
    PJV_INVALID_ARGUMENT,
    PJV_NOT_FOUND,
    PJV_NO_VALUE,
    PJV_DENIED,
    PJV_VALIDATION_FAILED,
    PJV_FORMAT_ERROR,
    PJV_STORAGE_ERROR,
    PJV_NO_MEMORY,
    PJV_BUFFER_TOO_SMALL  /* Copy did not fit. */
} pjv_status;

typedef enum {
    PJV_NONE = 0, /* An absent default; not a parameter type or writable value. */
    PJV_BOOL,
    PJV_NUMBER,
    PJV_STRING,
    PJV_BYTES
} pjv_type;

#define PJV_MAX_BYTES_LENGTH UINT16_MAX

typedef struct {
    const uint8_t *data;
    size_t length;
} pjv_bytes;

typedef struct {
    pjv_type type;
    union {
        bool boolean;
        double number;
        const char *string;
        pjv_bytes bytes;
    } as;
} pjv_value;

/* A key within one file, used in parameter tables and maintenance. */
typedef struct {
    const char *group;
    const char *key;
} pjv_key;

/* A complete parameter reference for reads and writes. */
typedef struct {
    const char *file;
    pjv_key key;
} pjv_ref;

typedef struct {
    pjv_ref ref;
    pjv_value value;
} pjv_entry;

/* Static parameter metadata. See pjv_schema.h for C11 configuration helpers. */

typedef struct {
    double min, max;
} pjv_bounds;

typedef struct {
    pjv_key key;
    pjv_type type;
    pjv_value default_value;
    /* Inclusive bounds on built-in defaults, writes, and saved integer-only values. */
    const pjv_bounds *bounds;
    /* Optional for PJV_NUMBER; require an integral double in [-2^53, 2^53]. */
    bool integer_only;
    size_t bytes_length; /* Required for PJV_BYTES: 1..PJV_MAX_BYTES_LENGTH; otherwise 0. */
} pjv_param;

typedef struct {
    const char *path;
    const char *default_id;
    const pjv_param *params;
    size_t param_count;
    const char *name; /* Optional logical name for all calls; storage uses path. */
    bool restricted_write; /* Require authorization for explicit parameter writes. */
} pjv_file_config;

/* Integration configuration */

typedef struct {
    const char *name; /* Nonempty and unique within source_list. */
    uint32_t level; /* Application-defined write level (write_level). */
} pjv_source;

typedef struct {
    void *user;
    /* On PJV_OK, return *size bytes of the BIN snapshot. No trailing NUL is
       required. The library only reads the buffer. On failure the backend
       keeps ownership; PJV_NOT_FOUND means missing. */
    pjv_status (*read_all)(void *user, const char *path, char **data, size_t *size);
    /* Required. Borrow size bytes (possibly including embedded NULs)
       only during the call. On failure the previous data must be intact. */
    pjv_status (*replace_atomic)(void *user, const char *path, const char *data, size_t size);
    /* Called once after each PJV_OK read, even on decode failure. If omitted,
       the library releases the buffer with standard free(). */
    void (*release_read)(void *user, char *data, size_t size);
} pjv_storage;

/* Application authorization for writing to a restricted file. Return true
   to let the entire batch proceed to the normal write checks. A source name
   is not proof of identity. */
typedef bool (*pjv_authorize)(void *user, const char *file, const char *source);

typedef struct {
    void *user;
    /* Both callbacks must succeed and provide mutex memory ordering.
       lock must block until the mutex is acquired. */
    void (*lock)(void *user);
    void (*unlock)(void *user);
} pjv_lock;

typedef struct {
    struct {
        const pjv_file_config *ptr;
        size_t count;
    } file_list;
    struct {
        const pjv_source *ptr;
        size_t count;
    } source_list;
    pjv_storage storage;
    struct {
        /* Shared by restricted files. Without cb, their explicit writes are denied. */
        pjv_authorize cb;
        void *user_ctx;
    } auth;
    /* Optional initialized exclusive mutex. With PJV_ENABLE_LOCKING=1,
       provide both callbacks or neither. With 0, this field is ignored. */
    pjv_lock mutex;
} pjv_config;

/* Loads BIN snapshots without writing them. A saved value violating an
   integer-only or fixed-length bytes constraint returns PJV_FORMAT_ERROR.
   An invalid built-in default returns PJV_INVALID_ARGUMENT.
   Keep the configuration alive and unchanged until close.
   For each snapshot a handle may modify, the application must ensure that
   handle is the only writer from open through close, including through path
   aliases or external writers. The library does not reload before saving.
   With PJV_ENABLE_LOCKING=1 and configured mutex callbacks, the library
   serializes operations on the handle, including authorization and storage.
   Otherwise the caller must serialize all calls on a shared handle.
   Publish the handle only after open succeeds. Before close, stop new calls
   and wait for all in-flight calls (including mutex waiters) to return. The
   configuration and mutex must remain valid until close returns. Do not use
   a handle after close. Do not pre-acquire the configured mutex before
   calling the library. Callbacks must not re-enter the same handle. */
pjv_status pjv_open(const pjv_config *config, pjv **out);
void pjv_close(pjv *ctx);

/* File names in references and maintenance calls use the configured name,
   or the path when no name is set. */

/* Read the explicit value if present, otherwise the current default. Loaded
   snapshots use their saved defaults, without per-key fallback. A missing
   snapshot or a successful pjv_sync_defaults selects the compiled defaults.
   A known key with neither an explicit nor a current default value returns
   PJV_NO_VALUE. Typed reads return PJV_VALIDATION_FAILED if the effective
   value has a different type. On failure, out is unchanged. */
pjv_status pjv_get_bool(const pjv *ctx, pjv_ref ref, bool *out);
pjv_status pjv_get_number(const pjv *ctx, pjv_ref ref, double *out);

/* Use for dynamic reads; inspect out->type before accessing its payload.
   String and byte data are borrowed until the next successful mutation of
   that file or close. The internal mutex is released before return. Use typed
   reads for shared handles unless external coordination excludes mutation and
   close throughout use of the borrowed data. */
pjv_status pjv_get(const pjv *ctx, pjv_ref ref, pjv_value *out);

/* Copy to caller-owned memory while the configured mutex is held, if enabled.
   On PJV_OK, *size is the number of bytes copied (including the string NUL).
   On PJV_BUFFER_TOO_SMALL, set *size to the required capacity and leave buffer
   unchanged. Other errors leave both unchanged. A NULL buffer with zero
   capacity probes the current size; a concurrent write can change it. */
pjv_status pjv_get_string(const pjv *ctx, pjv_ref ref, char *buffer, size_t capacity, size_t *size);
pjv_status pjv_get_bytes(const pjv *ctx, pjv_ref ref, uint8_t *buffer, size_t capacity, size_t *size);

/* Write one explicit value. Single writes follow the same validation,
   authorization and persistence rules as a batch of one. */
pjv_status pjv_write_bool(pjv *ctx, pjv_ref ref, const char *source, bool value);
pjv_status pjv_write_number(pjv *ctx, pjv_ref ref, const char *source, double value);
pjv_status pjv_write_string(pjv *ctx, pjv_ref ref, const char *source, const char *value);
pjv_status pjv_write_bytes(pjv *ctx, pjv_ref ref, const char *source, pjv_bytes value);
pjv_status pjv_write(pjv *ctx, pjv_ref ref, const char *source, pjv_value value);

/* Build tagged values for generic writes and batch entries. String and byte
   constructors borrow their inputs; keep them valid through the write. */
pjv_value pjv_value_bool(bool value);
pjv_value pjv_value_number(double value);
pjv_value pjv_value_string(const char *value);
pjv_value pjv_value_bytes(pjv_bytes value);

/* Atomically write entries to the file named by the first entry. After
   resolving that file, references to another file or empty or duplicate keys
   return PJV_INVALID_ARGUMENT. Keep inputs unchanged during the call. A NULL
   or empty source or a missing array with nonzero count is invalid.
   After basic request checks, a restricted file's nonempty batch calls auth.cb
   once before parameter lookup, threshold checks, and value validation.
   An unknown source, missing required callback, denied file write, or write
   level below a key's threshold returns PJV_DENIED. A type mismatch or a
   violation of numeric bounds, integer-only, or fixed byte length constraints
   returns PJV_VALIDATION_FAILED. Byte data must not be NULL.
   With count == 0 and a valid ctx, validate only source, ignoring entries.
   No authorization or storage commit occurs. */
pjv_status pjv_write_batch(pjv *ctx, const char *source, const pjv_entry *entries, size_t count);

/* These queries do not write snapshots. Both return PJV_NO_VALUE if there is
   no saved snapshot, and set *changed only on PJV_OK. */
/* Compare only the saved and configured default_id strings. */
pjv_status pjv_default_id_changed(const pjv *ctx, const char *file, bool *changed);
/* Compare default value contents, ignoring default_id, overrides and thresholds.
   Numeric UUIDs require binary floating point; otherwise returns PJV_FORMAT_ERROR. */
pjv_status pjv_default_uuid_changed(const pjv *ctx, const char *file, bool *changed);

/* Direct maintenance does not take a source or call auth.cb.
   Callers must control access. */

/* Creates a missing snapshot or replaces its defaults, preserving explicit
   values and thresholds. Skips saving when the default ID and values match. */
pjv_status pjv_sync_defaults(pjv *ctx, const char *file);

typedef enum {
    PJV_REVERT_LIST,
    PJV_REVERT_EXCEPT_LIST,
    PJV_REVERT_ALL
} pjv_revert_mode;

/* Revert selected keys in one commit: clear explicit values and reset write
   thresholds to zero, without changing defaults.
   PJV_REVERT_LIST selects the listed keys; an empty list changes nothing.
   PJV_REVERT_EXCEPT_LIST selects all unlisted keys; an empty list selects all.
   PJV_REVERT_ALL selects all keys and requires keys == NULL and count == 0. */
pjv_status pjv_revert(pjv *ctx, const char *file, pjv_revert_mode mode,
                      const pjv_key *keys, size_t count);

/* Resets only the write threshold to zero; the value is unchanged. */
pjv_status pjv_reset_threshold(pjv *ctx, const char *file, pjv_key key);

#ifdef __cplusplus
}
#endif
#endif
