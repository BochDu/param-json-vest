/**
 * @file pjv_sync_native.c
 * @brief Adapt Windows SRW locks and POSIX mutexes to PJV locking callbacks.
 */
#include "pjv_sync_native.h"

#if !defined(_WIN32)
#include <stdlib.h>
#endif

bool pjv_sync_native_init(pjv_sync_native_mutex* mutex) {
  if (!mutex) {
    return false;
  }
#if defined(_WIN32)
  InitializeSRWLock(mutex);
  return true;
#else
  return pthread_mutex_init(mutex, NULL) == 0;
#endif
}

void pjv_sync_native_destroy(pjv_sync_native_mutex* mutex) {
#if defined(_WIN32)
  (void)mutex;
#else
  if (pthread_mutex_destroy(mutex)) {
    abort();
  }
#endif
}

static void lock_mutex(void* user) {
#if defined(_WIN32)
  AcquireSRWLockExclusive(user);
#else
  if (pthread_mutex_lock(user)) {
    abort();
  }
#endif
}

static void unlock_mutex(void* user) {
#if defined(_WIN32)
  ReleaseSRWLockExclusive(user);
#else
  if (pthread_mutex_unlock(user)) {
    abort();
  }
#endif
}

pjv_lock pjv_sync_native_lock(pjv_sync_native_mutex* mutex) {
  if (!mutex) {
    return (pjv_lock){0};
  }
  return (pjv_lock){.user = mutex, .lock = lock_mutex, .unlock = unlock_mutex};
}
