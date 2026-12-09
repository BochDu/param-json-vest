/**
 * @file pjv_sync_native.h
 * @brief Declare the platform mutex type and its PJV lock adapter interface.
 */
#ifndef PJV_SYNC_NATIVE_H
#define PJV_SYNC_NATIVE_H

#include "pjv.h"

#if defined(_WIN32)
#include <windows.h>
typedef SRWLOCK pjv_sync_native_mutex;
#else
#include <pthread.h>
typedef pthread_mutex_t pjv_sync_native_mutex;
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize before pjv_open, keep the mutex at a stable address and destroy
   it after pjv_close returns. Do not pre-acquire it before calling the library. */
bool pjv_sync_native_init(pjv_sync_native_mutex* mutex);
void pjv_sync_native_destroy(pjv_sync_native_mutex* mutex);

/* Bind an initialized mutex for pjv_config.mutex without acquiring it. */
pjv_lock pjv_sync_native_lock(pjv_sync_native_mutex* mutex);

#ifdef __cplusplus
}
#endif
#endif
