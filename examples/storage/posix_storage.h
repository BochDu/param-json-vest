/**
 * @file posix_storage.h
 * @brief Declare the example POSIX storage adapter and its optional commit callback.
 */
#ifndef PJV_EXAMPLE_POSIX_STORAGE_H
#define PJV_EXAMPLE_POSIX_STORAGE_H

#include "pjv.h"

typedef struct {
  void (*on_commit)(const char* path);
} demo_posix_options;

/* Options are optional; keep them alive while the backend is in use. */
pjv_storage demo_posix_storage(demo_posix_options* options);

#endif
