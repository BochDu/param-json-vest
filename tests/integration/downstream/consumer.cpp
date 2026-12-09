/**
 * @file consumer.cpp
 * @brief Verify that a standalone C++ consumer can link and use the public PJV C API.
 */
#include <cstddef>

#include "pjv.h"
#include "pjv_schema.h"

#if PJV_HOST_CONVERTER
#include "pjv_snapshot_convert.h"
#endif

static_assert(PJV_ENABLE_LOCKING == PJV_EXPECT_FEATURES, "locking configuration not propagated");
static_assert(PJV_HOST_CONVERTER == PJV_EXPECT_FEATURES, "conversion configuration not propagated");

int main() {
  const pjv_value value = pjv_value_bool(true);
  if (value.type != PJV_BOOL || !value.as.boolean) {
    return 1;
  }
#if PJV_HOST_CONVERTER
  constexpr char kJson[] = R"({"format":1,"default_id":"c","groups":{"g":{"x":{"default":true}}}})";
  char* output = nullptr;
  constexpr std::size_t kInputSize = sizeof(kJson) - 1;
  std::size_t size = 0;
  const auto source = PJV_SNAPSHOT_JSON;
  const auto target = PJV_SNAPSHOT_BIN;
  const auto status = pjv_snapshot_convert(source, target, kJson, kInputSize, &output, &size);
  if (status != PJV_OK) {
    return 1;
  }
  pjv_snapshot_convert_free(output);
  return size == 0;
#else
  return 0;
#endif
}
