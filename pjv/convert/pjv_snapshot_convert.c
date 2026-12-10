/**
 * @file pjv_snapshot_convert.c
 * @brief Convert snapshots between the binary and JSON formats on the host.
 */
#include "pjv_snapshot_convert.h"

#if PJV_HOST_CONVERTER || defined(PJV_BUILD_HOST_TOOL)
#include "pjv_codec.h"
#include "pjv_codec_json.h"
#include "pjv_mem.h"

static bool valid_format(pjv_snapshot_format format) {
  return format == PJV_SNAPSHOT_JSON || format == PJV_SNAPSHOT_BIN;
}

pjv_status pjv_snapshot_convert(pjv_snapshot_format source, pjv_snapshot_format target,
                                const char* input, size_t input_size, char** output,
                                size_t* output_size) {
  if (!input || !output || !output_size || source == target || !valid_format(source) ||
      !valid_format(target)) {
    return PJV_INVALID_ARGUMENT;
  }
  if (!input_size || input_size == SIZE_MAX) {
    return PJV_FORMAT_ERROR;
  }

  pjv_file_state file = {0};
  pjv_status status;
  if (source == PJV_SNAPSHOT_JSON) {
    char* json = pjv_copy_string_n(input, input_size);
    if (!json) {
      return PJV_NO_MEMORY;
    }
    status = pjv_json_decode(&file, json, input_size);
    pjv_mem_free(json);
  } else {
    status = pjv_binary_decode(&file, input, input_size, false);
  }
  if (status == PJV_OK) {
    status = target == PJV_SNAPSHOT_BIN
                 ? pjv_binary_encode(&file, &file.overrides, false, NULL, output, output_size)
                 : pjv_json_encode(&file, output, output_size);
  }
  pjv_state_release(&file);
  return status;
}

void pjv_snapshot_convert_free(char* output) { pjv_mem_free(output); }
#endif
