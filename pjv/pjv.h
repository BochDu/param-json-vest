/**
 * @file pjv.h
 * @brief Parameter configuration, typed access, and BIN snapshot persistence.
 * @note Handle operations may lock or call application callbacks; do not use them from an ISR.
 */
#ifndef PJV_INCLUDE_PJV_H_
#define PJV_INCLUDE_PJV_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pjv_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Opaque parameter instance owned by the caller after a successful open. */
typedef struct pjv pjv;

/** @brief Result of a parameter, snapshot, or storage operation. */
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
  PJV_BUFFER_TOO_SMALL /* Copy did not fit. */
} pjv_status;

/** @brief Value tag; PJV_NONE represents an absent default, not a writable value. */
typedef enum { PJV_NONE = 0, PJV_BOOL, PJV_NUMBER, PJV_STRING, PJV_BYTES } pjv_type;

/** @brief Maximum length of a byte value in a BIN snapshot. */
#define PJV_MAX_BYTES_LENGTH UINT16_MAX

/** @brief Non-owning view of a byte sequence. */
typedef struct {
  const uint8_t* data;
  size_t length;
} pjv_bytes;

/** @brief Tagged parameter value; select the union member using type. */
typedef struct {
  pjv_type type;
  union {
    bool boolean;
    double number;
    const char* string;
    pjv_bytes bytes;
  } as;
} pjv_value;

/** @brief Non-owning group and key names within one file. */
typedef struct {
  const char* group;
  const char* key;
} pjv_key;

/** @brief Parameter reference; file is the logical name, or the path if unnamed. */
typedef struct {
  const char* file;
  pjv_key key;
} pjv_ref;

/** @brief A single parameter update in a write batch. */
typedef struct {
  pjv_ref ref;
  pjv_value value;
} pjv_entry;

/** @brief Inclusive minimum and maximum for a numeric parameter. */
typedef struct {
  double min, max;
} pjv_bounds;

/** @brief Parameter declaration with built-in default and optional constraints. */
typedef struct {
  pjv_key key;
  pjv_type type;
  pjv_value default_value;
  /* Inclusive bounds on built-in defaults, writes, and saved numbers checked on open. */
  const pjv_bounds* bounds;
  /* Optional for PJV_NUMBER; require an integral double in [-2^53, 2^53]. */
  bool integer_only;
  size_t bytes_length; /* Required for PJV_BYTES: 1..PJV_MAX_BYTES_LENGTH; otherwise 0. */
} pjv_param;

/** @brief Snapshot location, parameter table, and write authorization policy for one file. */
typedef struct {
  const char* path;
  const char* default_id;
  const pjv_param* params;
  size_t param_count;
  const char* name;      /* Optional logical name for all calls; storage uses path. */
  bool restricted_write; /* Require authorization for explicit parameter writes. */
} pjv_file_config;

/** @brief Registered write source with an application-defined permission level. */
typedef struct {
  const char* name; /* Nonempty and unique within source_list. */
  uint32_t level;   /* Application-defined write level (write_level). */
} pjv_source;

/** @brief Application-provided BIN snapshot backend. */
typedef struct {
  void* user;
  /**
   * @brief Read a complete snapshot. Required.
   * @param[in] user Backend context.
   * @param[in] path Configured storage path.
   * @param[out] data Buffer lent to PJV on success; no trailing NUL is needed.
   * @param[out] size Buffer length in bytes.
   * @retval PJV_OK The buffer is available until release_read.
   * @retval PJV_NOT_FOUND The snapshot is missing.
   * @return Other backend errors are propagated; the backend retains ownership on failure.
   */
  pjv_status (*read_all)(void* user, const char* path, char** data, size_t* size);
  /**
   * @brief Replace the entire snapshot atomically. Required.
   * @param[in] user Backend context.
   * @param[in] path Configured storage path.
   * @param[in] data BIN bytes, borrowed only for the duration of the call.
   * @param[in] size Number of bytes to store; embedded NULs are allowed.
   * @return PJV_OK on success; a backend error otherwise.
   * @note A failed replacement must leave the previous snapshot intact.
   */
  pjv_status (*replace_atomic)(void* user, const char* path, const char* data, size_t size);
  /**
   * @brief Release one successful read, even if decoding failed.
   * @param[in] user Backend context.
   * @param[in] data Buffer previously returned by read_all.
   * @param[in] size Original buffer length in bytes.
   * @note When omitted, PJV uses standard free(), not its custom allocator.
   *       Set this to pjv_release_read_default() to opt in to PJV's allocator.
   */
  void (*release_read)(void* user, char* data, size_t size);
} pjv_storage;

/**
 * @brief Release a read buffer with PJV_FREE, or standard free() without a custom allocator.
 * @param[in] user Backend context; ignored.
 * @param[in] data Buffer allocated with the allocator used by this PJV build
 *                 (PJV_MALLOC, or standard malloc() without a custom allocator).
 * @param[in] size Original buffer length in bytes; ignored.
 * @note Use this explicitly as pjv_storage::release_read only for matching allocations.
 */
void pjv_release_read_default(void* user, char* data, size_t size);

/**
 * @brief Authorize a batch for a restricted file before normal write checks.
 * @param[in] user Application authorization context.
 * @param[in] file Logical file name, or its path if unnamed.
 * @param[in] source Registered source name; the name is not proof of identity.
 * @return True to continue checking the batch, false to deny it.
 * @note The callback must not re-enter the same handle.
 */
typedef bool (*pjv_authorize)(void* user, const char* file, const char* source);

/** @brief Application-provided mutex; both callbacks must succeed and provide memory ordering. */
typedef struct {
  void* user;
  /** @brief Block until the mutex is acquired. @param[in] user Mutex context. */
  void (*lock)(void* user);
  /** @brief Release the mutex. @param[in] user Mutex context. */
  void (*unlock)(void* user);
} pjv_lock;

/**
 * @brief File declarations and application callbacks for an instance.
 * @note PJV borrows this configuration and everything it references until pjv_close() returns.
 */
typedef struct {
  struct {
    const pjv_file_config* ptr;
    size_t count;
  } file_list;
  struct {
    const pjv_source* ptr;
    size_t count;
  } source_list;
  pjv_storage storage;
  struct {
    /* Shared by restricted files. Without cb, their explicit writes are denied. */
    pjv_authorize cb;
    void* user_ctx;
  } auth;
  /* Optional initialized exclusive mutex. With PJV_ENABLE_LOCKING=1,
     provide both callbacks or neither. With 0, this field is ignored. */
  pjv_lock mutex;
} pjv_config;

/**
 * @brief Open an instance and load its BIN snapshots without writing to storage.
 * @param[in] config Borrowed configuration; keep it and its referenced data unchanged until close.
 * @param[out] out Caller-owned handle on success; set to NULL on failure if provided.
 * @retval PJV_OK The instance is ready to use. Missing snapshots use built-in defaults.
 * @retval PJV_INVALID_ARGUMENT Invalid configuration or built-in default.
 * @retval PJV_FORMAT_ERROR Invalid snapshot, including saved integer or fixed-length byte
 * violations for known keys.
 * @return Other failures include backend errors and allocation failure.
 * @note Legacy loading permits unknown saved keys and may accept other saved type or range
 *       mismatches. Use pjv_open_strict() to require schema conformance.
 * @note A writable handle must be the sole writer of each snapshot from open through close,
 *       including path aliases and external writers; PJV does not reload before saving.
 * @note With locking enabled and callbacks set, operations serialize on the configured mutex,
 *       including authorization and storage. Otherwise serialize shared access externally.
 *       Do not pre-acquire the mutex or re-enter the same handle from a callback.
 */
pjv_status pjv_open(const pjv_config* config, pjv** out);

/**
 * @brief Open an instance and validate saved BIN records against the configured schema.
 * @param[in] config Borrowed configuration; keep it and its referenced data unchanged until close.
 * @param[out] out Caller-owned handle on success; set to NULL on failure if provided.
 * @retval PJV_OK All saved records are compatible. Missing snapshots use built-in defaults.
 * @retval PJV_FORMAT_ERROR Invalid snapshot, unknown saved key (including threshold-only records),
 *         or a saved default or explicit value that violates its declared type, numeric bounds,
 *         integer constraint, or fixed byte length.
 * @return Other results, locking, and ownership rules are the same as for pjv_open().
 * @note Does not write to storage. Configured keys may be absent from an existing snapshot;
 *       the saved default layer is still used without per-key fallback (see pjv_get()).
 */
pjv_status pjv_open_strict(const pjv_config* config, pjv** out);

/**
 * @brief Close an instance and release its resources without saving.
 * @param[in] ctx Instance to release; NULL is a no-op.
 * @note Stop new calls and wait for in-flight calls and mutex waiters before closing.
 *       Keep the configuration and mutex valid until this call returns.
 */
void pjv_close(pjv* ctx);

/**
 * @brief Read the effective Boolean value using the same selection rules as pjv_get().
 * @param[in] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[out] out Effective Boolean; unchanged on failure.
 * @retval PJV_VALIDATION_FAILED The effective value is not a Boolean.
 * @return PJV_OK on success; otherwise see pjv_get() for lookup errors.
 */
pjv_status pjv_get_bool(const pjv* ctx, pjv_ref ref, bool* out);

/**
 * @brief Read the effective numeric value using the same selection rules as pjv_get().
 * @param[in] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[out] out Effective number; unchanged on failure.
 * @retval PJV_VALIDATION_FAILED The effective value is not numeric.
 * @return PJV_OK on success; otherwise see pjv_get() for lookup errors.
 */
pjv_status pjv_get_number(const pjv* ctx, pjv_ref ref, double* out);

/**
 * @brief Read an explicit value if present, otherwise the current default.
 * @param[in] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[out] out Tagged result; unchanged on failure.
 * @retval PJV_OK A value was found. Inspect its tag before accessing the payload.
 * @retval PJV_NO_VALUE A known key has neither an explicit value nor a current default.
 * @retval PJV_NOT_FOUND Unknown file or key.
 * @retval PJV_INVALID_ARGUMENT Invalid handle, reference, or output pointer.
 * @note Loaded snapshots select saved defaults without per-key fallback. A missing snapshot or
 *       successful pjv_sync_defaults() selects built-in defaults.
 * @note String and byte data are borrowed until the next successful mutation of that file or
 *       close. The mutex is released before return; use copy reads on shared handles unless
 *       the caller can exclude mutation and close throughout use of the data.
 */
pjv_status pjv_get(const pjv* ctx, pjv_ref ref, pjv_value* out);

/**
 * @brief Read only the current default, ignoring any explicit value.
 * @param[in] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[out] out Tagged result; unchanged on failure.
 * @retval PJV_NO_VALUE A known key has no current default.
 * @return Otherwise the status, default selection, and borrowed data rules match pjv_get().
 */
pjv_status pjv_get_default(const pjv* ctx, pjv_ref ref, pjv_value* out);

/**
 * @brief Read only the explicit value, without falling back to a default.
 * @param[in] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[out] out Tagged result; unchanged on failure.
 * @retval PJV_NO_VALUE A known key has no explicit value, even if it has a write threshold.
 * @return Other status and borrowed data rules match pjv_get().
 */
pjv_status pjv_get_explicit(const pjv* ctx, pjv_ref ref, pjv_value* out);

/**
 * @brief Read the current write threshold without authorizing a write.
 * @param[in] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[out] out Current threshold, or zero if none is recorded; unchanged on failure.
 * @retval PJV_OK The key is known, regardless of whether it has a value.
 * @retval PJV_NOT_FOUND Unknown file or key.
 * @retval PJV_INVALID_ARGUMENT Invalid handle, reference, or output pointer.
 */
pjv_status pjv_get_write_threshold(const pjv* ctx, pjv_ref ref, uint32_t* out);

/**
 * @brief Copy the effective string, including its terminating NUL.
 * @param[in] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[out] buffer Destination, or NULL with zero capacity to probe the required size.
 * @param[in] capacity Destination size in bytes.
 * @param[out] size Bytes copied or required, including the terminating NUL.
 * @retval PJV_OK The string was copied.
 * @retval PJV_BUFFER_TOO_SMALL Only size is updated.
 * @return Other errors leave both outputs unchanged, including a type mismatch.
 * @note Copying is done under the configured mutex if enabled; a later copy can need more
 *       space than a previous size probe reported.
 */
pjv_status pjv_get_string(const pjv* ctx, pjv_ref ref, char* buffer, size_t capacity, size_t* size);

/**
 * @brief Copy the effective byte value without a terminator.
 * @param[in] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[out] buffer Destination, or NULL with zero capacity to probe the required size.
 * @param[in] capacity Destination size in bytes.
 * @param[out] size Bytes copied or required.
 * @return PJV_OK on success; other results and synchronization match pjv_get_string().
 */
pjv_status pjv_get_bytes(const pjv* ctx, pjv_ref ref, uint8_t* buffer, size_t capacity,
                         size_t* size);

/**
 * @brief Set one explicit Boolean value.
 * @param[in,out] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[in] source Registered write source.
 * @param[in] value New Boolean value.
 * @return Result of a one-entry pjv_write_batch() call.
 */
pjv_status pjv_write_bool(pjv* ctx, pjv_ref ref, const char* source, bool value);

/**
 * @brief Set one explicit numeric value.
 * @param[in,out] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[in] source Registered write source.
 * @param[in] value New numeric value.
 * @return Result of a one-entry pjv_write_batch() call.
 */
pjv_status pjv_write_number(pjv* ctx, pjv_ref ref, const char* source, double value);

/**
 * @brief Set one explicit string value.
 * @param[in,out] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[in] source Registered write source.
 * @param[in] value NUL-terminated UTF-8 string, borrowed for the call.
 * @return Result of a one-entry pjv_write_batch() call.
 */
pjv_status pjv_write_string(pjv* ctx, pjv_ref ref, const char* source, const char* value);

/**
 * @brief Set one explicit byte value.
 * @param[in,out] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[in] source Registered write source.
 * @param[in] value Byte view with a non-NULL buffer, borrowed for the call.
 * @return Result of a one-entry pjv_write_batch() call.
 */
pjv_status pjv_write_bytes(pjv* ctx, pjv_ref ref, const char* source, pjv_bytes value);

/**
 * @brief Set one explicit value supplied as a tagged value.
 * @param[in,out] ctx Open instance.
 * @param[in] ref Parameter reference.
 * @param[in] source Registered write source.
 * @param[in] value New value; any referenced data is borrowed for the call.
 * @return Result of a one-entry pjv_write_batch() call.
 */
pjv_status pjv_write(pjv* ctx, pjv_ref ref, const char* source, pjv_value value);

/**
 * @brief Construct a tagged Boolean for generic writes.
 * @param[in] value Boolean payload.
 * @return A value tagged PJV_BOOL.
 */
pjv_value pjv_value_bool(bool value);

/**
 * @brief Construct a tagged number for generic writes.
 * @param[in] value Numeric payload; constraints are checked on write.
 * @return A value tagged PJV_NUMBER.
 */
pjv_value pjv_value_number(double value);

/**
 * @brief Construct a tagged string for generic writes.
 * @param[in] value String payload.
 * @return A value tagged PJV_STRING that borrows the payload; keep it valid through the write.
 */
pjv_value pjv_value_string(const char* value);

/**
 * @brief Construct a tagged byte view for generic writes.
 * @param[in] value Byte view.
 * @return A value tagged PJV_BYTES that borrows the buffer; keep it valid through the write.
 */
pjv_value pjv_value_bytes(pjv_bytes value);

/**
 * @brief Atomically write entries to the file named by the first entry.
 * @param[in,out] ctx Open instance.
 * @param[in] source Nonempty registered write source.
 * @param[in] entries Borrowed array; keep it and its payloads unchanged through the call.
 * @param[in] count Number of entries; zero checks only source, with no authorization or commit.
 * @retval PJV_OK Success; unchanged values and thresholds need not be saved again.
 * @retval PJV_INVALID_ARGUMENT Malformed request, including duplicate keys or mixed files.
 * @retval PJV_DENIED Unknown source, failed file authorization, or insufficient write level.
 * @retval PJV_VALIDATION_FAILED Type, range, integer, or fixed-length constraint violation.
 * @return Other failures include lookup, allocation, encoding, and storage errors.
 * @note A restricted file authorizes a nonempty batch once after basic request checks and
 *       before parameter lookup, threshold checks, and value validation. Byte data cannot be NULL.
 *       The snapshot must be saved successfully before the new values take effect.
 */
pjv_status pjv_write_batch(pjv* ctx, const char* source, const pjv_entry* entries, size_t count);

/**
 * @brief Compare the saved and configured default_id strings without writing to storage.
 * @param[in] ctx Open instance.
 * @param[in] file Logical file name, or path if unnamed.
 * @param[out] changed Whether the labels differ; updated only on PJV_OK.
 * @retval PJV_NO_VALUE There is no saved snapshot.
 * @return PJV_OK on comparison success; otherwise an argument or lookup error.
 */
pjv_status pjv_default_id_changed(const pjv* ctx, const char* file, bool* changed);

/**
 * @brief Compare default contents without writing; ignore the label, overrides, and thresholds.
 * @param[in] ctx Open instance.
 * @param[in] file Logical file name, or path if unnamed.
 * @param[out] changed Whether the default contents differ; updated only on PJV_OK.
 * @retval PJV_NO_VALUE There is no saved snapshot.
 * @retval PJV_FORMAT_ERROR Numeric UUIDs are unsupported on the current floating-point platform.
 * @return PJV_OK on comparison success; otherwise an argument or lookup error.
 */
pjv_status pjv_default_uuid_changed(const pjv* ctx, const char* file, bool* changed);

/**
 * @brief Create a missing snapshot or replace its defaults with the built-in defaults.
 * @param[in,out] ctx Open instance.
 * @param[in] file Logical file name, or path if unnamed.
 * @return PJV_OK on success, including when both ID and values already match.
 * @note Preserves explicit values and thresholds. The caller must authorize this maintenance
 *       operation; it bypasses the explicit-write authorization callback.
 */
pjv_status pjv_sync_defaults(pjv* ctx, const char* file);

/** @brief Selection strategy for pjv_revert(). */
typedef enum {
  PJV_REVERT_LIST,        /**< Select only listed keys; an empty list changes nothing. */
  PJV_REVERT_EXCEPT_LIST, /**< Select unlisted keys; an empty list selects all. */
  PJV_REVERT_ALL          /**< Select all keys; requires a NULL list and zero count. */
} pjv_revert_mode;

/**
 * @brief Clear selected explicit values and thresholds in one commit, preserving defaults.
 * @param[in,out] ctx Open instance.
 * @param[in] file Logical file name, or path if unnamed.
 * @param[in] mode Key selection strategy.
 * @param[in] keys Borrowed key list; see pjv_revert_mode for selection rules.
 * @param[in] count Number of keys in the list.
 * @return PJV_OK on success; otherwise an argument, lookup, allocation, or commit error.
 * @note The caller must authorize this operation; it bypasses explicit-write authorization.
 */
pjv_status pjv_revert(pjv* ctx, const char* file, pjv_revert_mode mode, const pjv_key* keys,
                      size_t count);

/**
 * @brief Reset one write threshold to zero without changing the value.
 * @param[in,out] ctx Open instance.
 * @param[in] file Logical file name, or path if unnamed.
 * @param[in] key Key whose threshold is reset.
 * @return PJV_OK on success; otherwise an argument, lookup, allocation, or commit error.
 * @note The caller must authorize this operation; it bypasses explicit-write authorization.
 */
pjv_status pjv_reset_threshold(pjv* ctx, const char* file, pjv_key key);

#ifdef __cplusplus
}
#endif
#endif
