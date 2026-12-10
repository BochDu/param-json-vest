/**
 * @file pjv_config.h
 * @brief Compile-time capabilities shared by the PJV library and its consumers.
 */
#ifndef PJV_INCLUDE_PJV_CONFIG_H_
#define PJV_INCLUDE_PJV_CONFIG_H_

#ifndef PJV_HOST_CONVERTER
#if defined(PJV_CONFIGURED_HOST_CONVERTER)
/** @brief Whether in-memory JSON/BIN conversion is available in the library. */
#define PJV_HOST_CONVERTER PJV_CONFIGURED_HOST_CONVERTER
#else
/** @brief Whether in-memory JSON/BIN conversion is available in the library. */
#define PJV_HOST_CONVERTER 0
#endif
#endif

#if PJV_HOST_CONVERTER != 0 && PJV_HOST_CONVERTER != 1
#error "PJV_HOST_CONVERTER must be 0 or 1"
#endif
#if defined(PJV_CONFIGURED_HOST_CONVERTER) && PJV_HOST_CONVERTER != PJV_CONFIGURED_HOST_CONVERTER
#error "Set PJV_HOST_CONVERTER consistently in pjv_config.h or in global C compiler flags"
#endif

#ifndef PJV_ENABLE_LOCKING
/** @brief Whether optional per-instance mutex callbacks are enabled. */
#define PJV_ENABLE_LOCKING 0
#endif
#if PJV_ENABLE_LOCKING != 0 && PJV_ENABLE_LOCKING != 1
#error "PJV_ENABLE_LOCKING must be 0 or 1"
#endif

/** @brief File extension for device snapshots, without a leading dot. */
#define PJV_SNAPSHOT_EXTENSION "bin"

#endif
