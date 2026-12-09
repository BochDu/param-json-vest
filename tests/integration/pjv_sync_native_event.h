/**
 * @file pjv_sync_native_event.h
 * @brief Declare a cross-platform resettable event for coordinating test threads.
 */
#ifndef PJV_SYNC_NATIVE_EVENT_H
#define PJV_SYNC_NATIVE_EVENT_H

#include <stdbool.h>

#if defined(_WIN32)
#include <windows.h>
typedef HANDLE pjv_sync_native_event;
#else
#include <pthread.h>
typedef struct {
  pthread_mutex_t mutex;
  pthread_cond_t cond;
  bool ready;
} pjv_sync_native_event;
#endif

/* A manual-reset event, initially unsignaled. Destroy it after all users exit. */
bool pjv_sync_native_event_init(pjv_sync_native_event* event);
bool pjv_sync_native_event_set(pjv_sync_native_event* event);
bool pjv_sync_native_event_reset(pjv_sync_native_event* event);
bool pjv_sync_native_event_wait(pjv_sync_native_event* event);
bool pjv_sync_native_event_destroy(pjv_sync_native_event* event);

#endif
