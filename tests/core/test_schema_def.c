/**
 * @file test_schema_def.c
 * @brief Emit definitions from the shared schema fixture for the schema tests.
 */
#include "pjv_schema.h"

#define PJV_SCHEMA_EMIT PJV_SCHEMA_DEFINE
#include "fixtures/schema.def"
#undef PJV_SCHEMA_EMIT
