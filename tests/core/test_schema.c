/**
 * @file test_schema.c
 * @brief Test schema declarations, generated parameter references, and file configuration.
 */
#include <string.h>

#include "pjv_schema.h"
#include "test_check.h"

#define PJV_SCHEMA_EMIT PJV_SCHEMA_DECLARE
#include "fixtures/schema.def"
#undef PJV_SCHEMA_EMIT

static void check_ref(pjv_ref ref, const char* file, const char* key) {
  CHECK(ref.file && !strcmp(ref.file, file));
  CHECK(ref.key.group && !strcmp(ref.key.group, "control"));
  CHECK(ref.key.key && !strcmp(ref.key.key, key));
}

int main(void) {
  const pjv_file_config* named = &PJV_SCHEMA_FILE(test_schema);
  const pjv_file_config* unnamed = &pjv_test_path_schema;
  CHECK(named->param_count == 3 && unnamed->param_count == 2);
  check_ref(PJV_KEY(test_schema, control, enabled), "settings", "enabled");
  check_ref(PJV_KEY(test_schema, control, level), "settings", "level");
  check_ref(PJV_KEY(test_schema, control, payload), "settings", "payload");
  check_ref(PJV_SCHEMA_KEY(pjv_test_path_schema, control, level), "unnamed." PJV_SNAPSHOT_EXTENSION,
            "level");
  check_ref(PJV_SCHEMA_KEY(pjv_test_path_schema, control, title), "unnamed." PJV_SNAPSHOT_EXTENSION,
            "title");
#ifdef PJV_TEST_UNKNOWN_KEY
  (void)PJV_KEY(test_schema, control, no_such_schema_row);
#endif

  CHECK(named->params[0].default_value.type == PJV_BOOL &&
        named->params[0].default_value.as.boolean);
  const pjv_param* level = &named->params[1];
  CHECK(level->default_value.type == PJV_NUMBER && level->default_value.as.number == 3);
  CHECK(level->integer_only && level->bounds && level->bounds->min == 1 && level->bounds->max == 5);
  const pjv_param* payload = &named->params[2];
  CHECK(payload->type == PJV_BYTES && payload->bytes_length == 4);
  CHECK(payload->default_value.type == PJV_NONE);
  CHECK(!unnamed->params[0].integer_only && !unnamed->params[0].bounds);
  CHECK(unnamed->params[1].default_value.type == PJV_STRING);
  CHECK(!strcmp(unnamed->params[1].default_value.as.string, "fallback"));
  return EXIT_SUCCESS;
}
