/**
 * @file pjv_mem.h
 * @brief Wrap the configured allocator for internal memory management.
 */
#ifndef PJV_MEM_H
#define PJV_MEM_H
#ifdef PJV_ALLOCATOR_HEADER
#include <stddef.h>
#include PJV_ALLOCATOR_HEADER
#if !defined(PJV_MALLOC) || !defined(PJV_FREE)
#error "The allocator header must define PJV_MALLOC and PJV_FREE"
#endif
static inline void* pjv_mem_alloc(size_t size) { return PJV_MALLOC(size); }
static inline void pjv_mem_free(void* ptr) {
  if (ptr) {
    PJV_FREE(ptr);
  }
}
#else
#include <stdlib.h>
#define pjv_mem_alloc malloc
#define pjv_mem_free free
#endif
#endif
