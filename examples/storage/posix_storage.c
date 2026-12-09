/**
 * @file posix_storage.c
 * @brief Read snapshots and atomically replace files using POSIX storage callbacks.
 */
#define _POSIX_C_SOURCE 200809L
#include "posix_storage.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static pjv_status posix_read_all(void* user, const char* path, char** out, size_t* size) {
  (void)user;
  FILE* in = fopen(path, "rb");
  if (!in) {
    return errno == ENOENT ? PJV_NOT_FOUND : PJV_STORAGE_ERROR;
  }
  long length = fseek(in, 0, SEEK_END) == 0 ? ftell(in) : -1;
  if (length < 0 || (uintmax_t)length >= SIZE_MAX || fseek(in, 0, SEEK_SET) != 0) {
    fclose(in);
    return PJV_STORAGE_ERROR;
  }
  size_t bytes = (size_t)length;
  char* data = malloc(bytes + 1);
  if (!data) {
    fclose(in);
    return PJV_NO_MEMORY;
  }
  bool read_ok = fread(data, 1, bytes, in) == bytes;
  if (fclose(in) != 0 || !read_ok) {
    free(data);
    return PJV_STORAGE_ERROR;
  }
  data[bytes] = '\0';
  *out = data;
  *size = bytes;
  return PJV_OK;
}

static void posix_release_read(void* user, char* data, size_t size) {
  (void)user;
  (void)size;
  free(data);
}

static pjv_status posix_replace_atomic(void* user, const char* path, const char* data,
                                       size_t size) {
  const demo_posix_options* options = user;
  const char* slash = strrchr(path, '/');
  const char* name = slash ? slash + 1 : path;
  const size_t directory = (size_t)(name - path);
  if (!*name) {
    return PJV_STORAGE_ERROR;
  }
  char pattern[] = ".pjv-XXXXXX";
  if (*name == pattern[0]) {
    pattern[0] = '~';
  }
  if (directory > SIZE_MAX - sizeof(pattern)) {
    return PJV_NO_MEMORY;
  }
  char* temp = malloc(directory + sizeof(pattern));
  if (!temp) {
    return PJV_NO_MEMORY;
  }
  memcpy(temp, path, directory);
  memcpy(temp + directory, pattern, sizeof(pattern));
  int fd = mkstemp(temp);
  if (fd < 0) {
    free(temp);
    return PJV_STORAGE_ERROR;
  }
  FILE* out = fdopen(fd, "wb");
  bool done = false;
  if (out) {
    bool written = fwrite(data, 1, size, out) == size && fflush(out) == 0 && fsync(fd) == 0;
    done = fclose(out) == 0 && written && rename(temp, path) == 0;
  } else {
    close(fd);
  }
  if (!done) {
    unlink(temp);
  }
  free(temp);
  if (done && options && options->on_commit) {
    options->on_commit(path);
  }
  return done ? PJV_OK : PJV_STORAGE_ERROR;
}

pjv_storage demo_posix_storage(demo_posix_options* options) {
  return (pjv_storage){.user = options,
                       .read_all = posix_read_all,
                       .replace_atomic = posix_replace_atomic,
                       .release_read = posix_release_read};
}
