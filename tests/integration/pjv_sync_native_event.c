/**
 * @file pjv_sync_native_event.c
 * @brief Implement resettable test events with Win32 events or POSIX condition variables.
 */
#include "pjv_sync_native_event.h"

#if defined(_WIN32)

bool pjv_sync_native_event_init(pjv_sync_native_event* event) {
  *event = CreateEventW(NULL, TRUE, FALSE, NULL);
  return *event != NULL;
}

bool pjv_sync_native_event_set(pjv_sync_native_event* event) { return SetEvent(*event) != 0; }

bool pjv_sync_native_event_reset(pjv_sync_native_event* event) { return ResetEvent(*event) != 0; }

bool pjv_sync_native_event_wait(pjv_sync_native_event* event) {
  return WaitForSingleObject(*event, INFINITE) == WAIT_OBJECT_0;
}

bool pjv_sync_native_event_destroy(pjv_sync_native_event* event) {
  return CloseHandle(*event) != 0;
}

#else

#include <stddef.h>

bool pjv_sync_native_event_init(pjv_sync_native_event* event) {
  event->ready = false;
  if (pthread_mutex_init(&event->mutex, NULL)) {
    return false;
  }
  if (pthread_cond_init(&event->cond, NULL)) {
    pthread_mutex_destroy(&event->mutex);
    return false;
  }
  return true;
}

bool pjv_sync_native_event_set(pjv_sync_native_event* event) {
  if (pthread_mutex_lock(&event->mutex)) {
    return false;
  }
  event->ready = true;
  int status = pthread_cond_broadcast(&event->cond);
  return pthread_mutex_unlock(&event->mutex) == 0 && status == 0;
}

bool pjv_sync_native_event_reset(pjv_sync_native_event* event) {
  if (pthread_mutex_lock(&event->mutex)) {
    return false;
  }
  event->ready = false;
  return pthread_mutex_unlock(&event->mutex) == 0;
}

bool pjv_sync_native_event_wait(pjv_sync_native_event* event) {
  if (pthread_mutex_lock(&event->mutex)) {
    return false;
  }
  int status = 0;
  while (!event->ready && status == 0) {
    status = pthread_cond_wait(&event->cond, &event->mutex);
  }
  return pthread_mutex_unlock(&event->mutex) == 0 && status == 0;
}

bool pjv_sync_native_event_destroy(pjv_sync_native_event* event) {
  return pthread_cond_destroy(&event->cond) == 0 && pthread_mutex_destroy(&event->mutex) == 0;
}

#endif
