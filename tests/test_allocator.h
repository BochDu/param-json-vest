#ifndef PJV_TEST_ALLOCATOR_H
#define PJV_TEST_ALLOCATOR_H

#include <stddef.h>

void *pjv_test_alloc(size_t size);
void pjv_test_free(void *ptr);

#define PJV_MALLOC pjv_test_alloc
#define PJV_FREE pjv_test_free

#endif
