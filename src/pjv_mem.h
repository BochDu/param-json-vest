#ifndef PJV_MEM_H
#define PJV_MEM_H

#include <stddef.h>

#ifdef PJV_ALLOCATOR_HEADER
#include PJV_ALLOCATOR_HEADER
#if !defined(PJV_MALLOC) || !defined(PJV_FREE)
#error "PJV_ALLOCATOR_HEADER must define both PJV_MALLOC and PJV_FREE"
#endif
#else
#include <stdlib.h>
#define PJV_MALLOC malloc
#define PJV_FREE free
#endif

static inline void *pjv_mem_alloc(size_t size)
{
    return PJV_MALLOC(size);
}

static inline void pjv_mem_free(void *ptr)
{
    if (ptr) {
        PJV_FREE(ptr);
    }
}

#endif
