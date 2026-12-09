/**
 * @file test_check.h
 * @brief Provide test assertions for conditions and expected PJV status codes.
 */
#ifndef PJV_TEST_CHECK_H
#define PJV_TEST_CHECK_H

#include <stdio.h>
#include <stdlib.h>

#include "pjv.h"

#define CHECK(expr)                                                            \
  do {                                                                         \
    if (!(expr)) {                                                             \
      fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #expr); \
      exit(EXIT_FAILURE);                                                      \
    }                                                                          \
  } while (0)

#define EXPECT(expr, expected)                                                                \
  do {                                                                                        \
    const pjv_status result_ = (expr);                                                        \
    const pjv_status expected_ = (expected);                                                  \
    if (result_ != expected_) {                                                               \
      fprintf(stderr, "%s:%d: %s returned %d, expected %s (%d)\n", __FILE__, __LINE__, #expr, \
              (int)result_, #expected, (int)expected_);                                       \
      exit(EXIT_FAILURE);                                                                     \
    }                                                                                         \
  } while (0)

#endif
