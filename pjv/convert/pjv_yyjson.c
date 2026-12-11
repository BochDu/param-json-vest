#include "pjv_yyjson.h"

#include <string.h>

#include "pjv_mem.h"

static void* json_alloc(void* ctx, size_t size) {
  (void)ctx;
  return pjv_mem_alloc(size);
}

static void* json_resize(void* ctx, void* ptr, size_t old_size, size_t size) {
  (void)ctx;
  if (ptr && size <= old_size) {
    return ptr;
  }
  void* next = pjv_mem_alloc(size);
  if (next && ptr) {
    memcpy(next, ptr, old_size);
    pjv_mem_free(ptr);
  }
  return next;
}

static void json_free(void* ctx, void* ptr) {
  (void)ctx;
  pjv_mem_free(ptr);
}

const yyjson_alc pjv_yyjson_allocator = {json_alloc, json_resize, json_free, NULL};
