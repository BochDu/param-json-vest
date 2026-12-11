/*
 * 空气净化器的 PJV 接入示例：从首次启动开始，依次演示产线写入、UI 设置、
 * OTA 默认值同步、逐键写入门槛以及选择性恢复出厂。
 * 宿主提供参数定义、写入来源、鉴权策略和存储回调；PJV 负责参数校验及 BIN 快照管理。
 * 两份 BIN 快照保存在 main 的 RAM 缓冲区中：关闭并重开 PJV 句柄不会清空它们，
 * 但退出进程或断电后不会保留数据。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "params/demo_params.h"

/* 仅在启用原生互斥的构建中引入平台锁适配；否则示例仍按单线程运行。 */
#ifdef PJV_DEMO_NATIVE_MUTEX
#include "pjv_sync_native.h"
#endif

#define ARRAY_COUNT(array) (sizeof(array) / sizeof((array)[0]))

/* RAM 存储适配：回调只处理整份 BIN 的字节，不解析参数内容。 */

enum { SETTINGS_SLOT, FACTORY_SLOT, FILE_COUNT };

typedef struct {
  const char* path; /* PJV 传给存储回调的路径，用来匹配槽位。 */
  char data[512];   /* 每个槽位的固定容量，仅用于本示例。 */
  size_t size;      /* 有效字节数；为 0 表示尚未保存快照。 */
} memory_snapshot;

/* 设置和工厂各有一个槽位；存储回调按路径查找，不使用逻辑文件名。 */
static memory_snapshot* find_snapshot(memory_snapshot* snapshots, const char* path) {
  for (size_t i = 0; i < FILE_COUNT; ++i) {
    if (strcmp(path, snapshots[i].path) == 0) {
      return &snapshots[i];
    }
  }
  return NULL;
}

/* read_all：返回整份 BIN 的缓冲区地址和有效长度，不分配新内存。 */
static pjv_status read_snapshot(void* user, const char* path, char** data, size_t* size) {
  memory_snapshot* snapshot = find_snapshot(user, path);
  if (!snapshot || !snapshot->size) {
    return PJV_NOT_FOUND;
  }
  *data = snapshot->data;
  *size = snapshot->size;
  return PJV_OK;
}

/* release_read：PJV 读取完成后调用；缓冲区由宿主管理，无须释放。 */
static void release_snapshot(void* user, char* data, size_t size) {
  (void)user;
  (void)data;
  (void)size;
}

/*
 * replace_atomic：先检查目标和容量，失败时不修改旧快照。
 * 在本示例的单线程 RAM 后端中，一次复制整份 BIN 后再更新长度；
 * 这不是磁盘或 Flash 的原子写入方案，也不提供断电保护。
 */
static pjv_status replace_snapshot(void* user, const char* path, const char* data, size_t size) {
  memory_snapshot* snapshot = find_snapshot(user, path);
  if (!snapshot || size > sizeof(snapshot->data)) {
    return PJV_STORAGE_ERROR;
  }
  memcpy(snapshot->data, data, size);
  snapshot->size = size;
  return PJV_OK;
}

/* 宿主身份和 PJV 写入来源是两回事，分别用枚举表达。 */
typedef enum { HOST_OWNER, HOST_FACTORY, HOST_UPDATER } host_role;
enum { SOURCE_UI, SOURCE_FACTORY };

static const pjv_source write_sources[] = {
    [SOURCE_UI] = {"ui", 2},
    [SOURCE_FACTORY] = {"factory", 10},
};

/* 只给已认证的产线会话安装此回调；回调还要限制目标文件和写入来源。 */
static bool authorize_factory_file(void* user, const char* file, const char* source) {
  (void)user;
  return strcmp(file, pjv_schema_file_factory.name) == 0 &&
         strcmp(source, write_sources[SOURCE_FACTORY].name) == 0;
}

/* 跨键业务规则：静音模式最多允许 2 档；单个速度值的范围仍由 PJV 校验。 */
static bool fan_settings_allowed(double speed, bool quiet) {
  return !quiet || speed <= 2;
}

/* 只有更新角色且镜像校验通过才允许同步；布尔值模拟宿主校验结果，不实际验证固件。 */
static bool ota_allowed(host_role actor, bool verified_image) {
  return actor == HOST_UPDATER && verified_image;
}

/* 恢复出厂必须由设备所有者发起并在设备上确认。 */
static bool reset_allowed(host_role actor, bool confirmed_on_device) {
  return actor == HOST_OWNER && confirmed_on_device;
}

/* 场景断言：任一结果不符合预期时，打印出错步骤并以失败状态退出。 */

/* 四个演示字节是非秘密标识；实际密钥应由宿主的安全存储保管。 */
static const uint8_t demo_key_id[] = {0x50, 0x4a, 0x56, 0x01};

static void expect(const char* step, pjv_status actual, pjv_status expected) {
  if (actual != expected) {
    fprintf(stderr, "%s: expected %d, got %d\n", step, (int)expected, (int)actual);
    exit(EXIT_FAILURE);
  }
}

/* EXPECT 比较实际状态码；CHECK 用于检查业务条件和读回值。两者都保留表达式文本。 */
#define EXPECT(call, expected) expect(#call, (call), (expected))
#define CHECK(condition) expect(#condition, (condition) ? PJV_OK : PJV_VALIDATION_FAILED, PJV_OK)

static pjv_param demo_param(pjv_ref ref) {
  const pjv_file_config* settings = &pjv_schema_file_settings;
  for (size_t i = 0; i < settings->param_count; ++i) {
    const pjv_param* param = &settings->params[i];
    if (strcmp(param->key.group, ref.key.group) == 0 && strcmp(param->key.key, ref.key.key) == 0) {
      return *param;
    }
  }
  CHECK(false);
  return (pjv_param){0};
}

int main(void) {
  /* 1. 模拟旧固件首次启动：只用演示夹具写出旧快照，不维护第二份 TOML。 */
  pjv_param old_defaults[] = {
      demo_param(PJV_PARAM_REF_SETTINGS_FAN_QUIET_MODE),
      demo_param(PJV_PARAM_REF_SETTINGS_FAN_SPEED),
      demo_param(PJV_PARAM_REF_SETTINGS_SENSOR_OFFSET),
  };
  old_defaults[1].default_value = pjv_value_number(2);
  old_defaults[2].default_value = pjv_value_number(0);
  pjv_file_config files[FILE_COUNT] = {
      [SETTINGS_SLOT] = pjv_schema_file_settings,
      [FACTORY_SLOT] = pjv_schema_file_factory,
  };
  files[SETTINGS_SLOT].default_id = "air-v1";
  files[SETTINGS_SLOT].params = old_defaults;
  files[SETTINGS_SLOT].param_count = ARRAY_COUNT(old_defaults);
  /* 只初始化路径，长度初始为 0；这两个槽位会跨多次关闭和重开复用。 */
  memory_snapshot snapshots[FILE_COUNT] = {
      [SETTINGS_SLOT] = {.path = files[SETTINGS_SLOT].path},
      [FACTORY_SLOT] = {.path = files[FACTORY_SLOT].path},
  };
  /* 普通会话不安装鉴权回调，默认不能写受限工厂文件。 */
  pjv_config options = {.file_list = {files, FILE_COUNT},
                        .source_list = {write_sources, ARRAY_COUNT(write_sources)},
                        .storage = {.user = snapshots,
                                    .read_all = read_snapshot,
                                    .replace_atomic = replace_snapshot,
                                    .release_read = release_snapshot}};
#ifdef PJV_DEMO_NATIVE_MUTEX
  /* 将原生锁包装为 PJV 的互斥回调；同一把锁在本流程的多次重开中复用。 */
  pjv_sync_native_mutex mutex;
  CHECK(pjv_sync_native_init(&mutex));
  options.mutex = pjv_sync_native_lock(&mutex);
#endif
  /* 严格打开仍允许快照不存在；没有 BIN 时从 v1 参数表读取内建默认值。 */
  pjv* ctx;
  EXPECT(pjv_open_strict(&options, &ctx), PJV_OK);
  double speed;
  bool quiet;
  EXPECT(pjv_get_number(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &speed), PJV_OK);
  EXPECT(pjv_get_bool(ctx, PJV_PARAM_REF_SETTINGS_FAN_QUIET_MODE, &quiet), PJV_OK);
  CHECK(speed == 2 && !quiet);

  /* 2. 产线配置：向受限工厂文件写入密钥引用，再将传感器校准值写入设置文件。 */
  const pjv_bytes key_id = {demo_key_id, sizeof(demo_key_id)};
  const pjv_bytes short_id = {demo_key_id, sizeof(demo_key_id) - 1};
  pjv_value value;

  /* 普通会话：仅传入产线来源名，不能获得工厂文件的写权限。 */
  EXPECT(pjv_write_bytes(ctx, PJV_PARAM_REF_FACTORY_IDENTITY_KEY_ID, write_sources[SOURCE_FACTORY].name, key_id),
         PJV_DENIED);

  /* 模拟宿主已认证产线身份：为这个会话安装鉴权回调，再打开同一份 RAM 存储。 */
  pjv_close(ctx);
  options.auth.cb = authorize_factory_file;
  EXPECT(pjv_open_strict(&options, &ctx), PJV_OK);

  /* 即使在产线会话中，写入来源也必须是 factory；通过鉴权后仍须校验字节长度。 */
  EXPECT(pjv_write_bytes(ctx, PJV_PARAM_REF_FACTORY_IDENTITY_KEY_ID, write_sources[SOURCE_UI].name, key_id), PJV_DENIED);
  EXPECT(pjv_write_bytes(ctx, PJV_PARAM_REF_FACTORY_IDENTITY_KEY_ID, write_sources[SOURCE_FACTORY].name, short_id),
         PJV_VALIDATION_FAILED);
  EXPECT(pjv_get(ctx, PJV_PARAM_REF_FACTORY_IDENTITY_KEY_ID, &value), PJV_NO_VALUE);
  EXPECT(pjv_write_bytes(ctx, PJV_PARAM_REF_FACTORY_IDENTITY_KEY_ID, write_sources[SOURCE_FACTORY].name, key_id), PJV_OK);

  /* 校准写入普通设置文件，PJV 不调用工厂鉴权回调；本例把它安排在产线会话内。 */
  EXPECT(pjv_write_number(ctx, PJV_PARAM_REF_SETTINGS_SENSOR_OFFSET, write_sources[SOURCE_FACTORY].name, 7), PJV_OK);

  /* 结束产线会话，重开普通会话。产线权限随句柄结束，不能靠来源名复用。 */
  pjv_close(ctx);
  options.auth.cb = NULL;
  EXPECT(pjv_open_strict(&options, &ctx), PJV_OK);
  EXPECT(pjv_write_bytes(ctx, PJV_PARAM_REF_FACTORY_IDENTITY_KEY_ID, write_sources[SOURCE_FACTORY].name, key_id),
         PJV_DENIED);
  puts("Factory: unauthorized provisioning denied; key reference and calibration saved");

  /* 3. UI 设置：同一文件的风速和静音开关作为一批提交，避免只保存其中一项。 */
  /* 4 档本身合法，但和静音组合不合法，因此宿主拒绝该组合，不调用写接口。 */
  CHECK(!fan_settings_allowed(4, true));
  CHECK(fan_settings_allowed(1, true));
  const pjv_entry fan_settings[] = {
      {PJV_PARAM_REF_SETTINGS_FAN_SPEED, pjv_value_number(1)},
      {PJV_PARAM_REF_SETTINGS_FAN_QUIET_MODE, pjv_value_bool(true)},
  };
  EXPECT(pjv_write_batch(ctx, write_sources[SOURCE_UI].name, fan_settings,
                         ARRAY_COUNT(fan_settings)),
         PJV_OK);

  /* 关闭静音不触发组合限制，但 6 档超出参数表的 1～5 档范围，PJV 拒绝整批。 */
  const pjv_entry invalid_settings[] = {
      {PJV_PARAM_REF_SETTINGS_FAN_SPEED, pjv_value_number(6)},
      {PJV_PARAM_REF_SETTINGS_FAN_QUIET_MODE, pjv_value_bool(false)},
  };
  CHECK(fan_settings_allowed(6, false));
  EXPECT(pjv_write_batch(ctx, write_sources[SOURCE_UI].name, invalid_settings,
                         ARRAY_COUNT(invalid_settings)),
         PJV_VALIDATION_FAILED);
  /* 类型化读取返回当前生效值；另读风速门槛，确认成功的 UI 写入将它设为 2。 */
  uint32_t threshold;
  EXPECT(pjv_get_number(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &speed), PJV_OK);
  EXPECT(pjv_get_bool(ctx, PJV_PARAM_REF_SETTINGS_FAN_QUIET_MODE, &quiet), PJV_OK);
  EXPECT(pjv_get_write_threshold(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &threshold), PJV_OK);
  CHECK(speed == 1 && quiet && threshold == 2);
  puts("UI: speed=1, quiet=on; invalid settings rejected");

  /* 4. OTA：关闭旧句柄，换成 settings.toml 生成的现行配置，再打开同一份 BIN。 */
  pjv_close(ctx);
  files[SETTINGS_SLOT] = pjv_schema_file_settings;
  EXPECT(pjv_open_strict(&options, &ctx), PJV_OK);
  const char* settings_file = files[SETTINGS_SLOT].name;
  const pjv_ref auto_resume = PJV_PARAM_REF_SETTINGS_FAN_AUTO_RESUME;
  /* 逻辑文件名和已有键名保持不变，因此原有引用仍可用。 */
  /* 此时默认层仍来自旧 BIN：风速默认 2 档，v2 新增键没有保存过的默认值。 */
  EXPECT(pjv_get_default(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &value), PJV_OK);
  CHECK(value.type == PJV_NUMBER && value.as.number == 2);
  EXPECT(pjv_get_default(ctx, auto_resume, &value), PJV_NO_VALUE);

  /* 所有者不是更新角色；更新角色也必须通过镜像校验，才执行下方的同步流程。 */
  CHECK(!ota_allowed(HOST_OWNER, true));
  CHECK(!ota_allowed(HOST_UPDATER, false));
  CHECK(ota_allowed(HOST_UPDATER, true));
  /* ID 比较版本标签，UUID 比较默认值内容。两者只检查，任一变化时才同步。 */
  bool id_changed, values_changed;
  EXPECT(pjv_default_id_changed(ctx, settings_file, &id_changed), PJV_OK);
  EXPECT(pjv_default_uuid_changed(ctx, settings_file, &values_changed), PJV_OK);
  if (id_changed || values_changed) {
    EXPECT(pjv_sync_defaults(ctx, settings_file), PJV_OK);
  }
  /* 分别看默认层和显式层：新默认风速是 3 档，用户显式设置的 1 档仍优先生效。 */
  EXPECT(pjv_get_default(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &value), PJV_OK);
  CHECK(value.type == PJV_NUMBER && value.as.number == 3);
  EXPECT(pjv_get_explicit(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &value), PJV_OK);
  CHECK(value.type == PJV_NUMBER && value.as.number == 1);
  /* 新增的自动恢复取 v2 默认值；原有静音设置和风速门槛保持不变。 */
  bool resume;
  EXPECT(pjv_get_bool(ctx, auto_resume, &resume), PJV_OK);
  EXPECT(pjv_get_number(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &speed), PJV_OK);
  EXPECT(pjv_get_bool(ctx, PJV_PARAM_REF_SETTINGS_FAN_QUIET_MODE, &quiet), PJV_OK);
  EXPECT(pjv_get_write_threshold(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &threshold), PJV_OK);
  CHECK(resume && speed == 1 && quiet && threshold == 2);
  puts("OTA: default speed 2 -> 3; UI override, quiet mode, and threshold preserved");

  /* 5. 写入门槛：用等级 10 的产线来源写回原值 1 档，数值不变，风速门槛从 2 提到 10。 */
  EXPECT(pjv_write_number(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, write_sources[SOURCE_FACTORY].name, 1), PJV_OK);
  EXPECT(pjv_get_write_threshold(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &threshold), PJV_OK);
  CHECK(threshold == 10);

  /* 2 档和关闭静音都合法，但 UI 来源等级 2 低于风速门槛 10，整批写入被拒绝。 */
  CHECK(fan_settings_allowed(2, false));
  const pjv_entry blocked_settings[] = {
      {PJV_PARAM_REF_SETTINGS_FAN_SPEED, pjv_value_number(2)},
      {PJV_PARAM_REF_SETTINGS_FAN_QUIET_MODE, pjv_value_bool(false)},
  };
  EXPECT(pjv_write_batch(ctx, write_sources[SOURCE_UI].name, blocked_settings,
                         ARRAY_COUNT(blocked_settings)),
         PJV_DENIED);
  /* 两个值都没变，特别是同批提交的静音开关也没有被单独更新。 */
  EXPECT(pjv_get_number(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &speed), PJV_OK);
  EXPECT(pjv_get_bool(ctx, PJV_PARAM_REF_SETTINGS_FAN_QUIET_MODE, &quiet), PJV_OK);
  CHECK(speed == 1 && quiet);
  puts("Write policy: factory write raised speed threshold; UI write denied");

  /* 6. 选择性恢复出厂：先验证仅允许已在设备上确认的所有者执行。 */
  CHECK(!reset_allowed(HOST_FACTORY, true));
  CHECK(!reset_allowed(HOST_OWNER, false));
  CHECK(reset_allowed(HOST_OWNER, true));
  /* EXCEPT_LIST 表示只保留清单里的校准键，清除设置文件其余键的显式值和门槛。 */
  const pjv_key keep[] = {(PJV_PARAM_REF_SETTINGS_SENSOR_OFFSET).key};
  EXPECT(pjv_revert(ctx, settings_file, PJV_REVERT_EXCEPT_LIST, keep, ARRAY_COUNT(keep)), PJV_OK);
  /* 关闭再打开，确认恢复结果已写入 BIN，而不是只修改了当前句柄中的状态。 */
  pjv_close(ctx);
  EXPECT(pjv_open_strict(&options, &ctx), PJV_OK);

  /* 恢复目标回退到当前 v2 默认值，不是初始 v1 默认值；风速显式值已清除，门槛归零。 */
  EXPECT(pjv_get_number(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &speed), PJV_OK);
  EXPECT(pjv_get_bool(ctx, PJV_PARAM_REF_SETTINGS_FAN_QUIET_MODE, &quiet), PJV_OK);
  EXPECT(pjv_get_explicit(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &value), PJV_NO_VALUE);
  EXPECT(pjv_get_write_threshold(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &threshold), PJV_OK);
  CHECK(speed == 3 && !quiet && threshold == 0);

  /* 保留清单中的校准键不仅保留显式值 7，也保留产线写入留下的门槛 10。 */
  EXPECT(pjv_get_explicit(ctx, PJV_PARAM_REF_SETTINGS_SENSOR_OFFSET, &value), PJV_OK);
  EXPECT(pjv_get_write_threshold(ctx, PJV_PARAM_REF_SETTINGS_SENSOR_OFFSET, &threshold), PJV_OK);
  CHECK(value.type == PJV_NUMBER && value.as.number == 7 && threshold == 10);
  /* 工厂文件不是恢复目标；将密钥引用读入调用方缓冲区，同时核对长度、内容和门槛。 */
  uint8_t saved_key_id[sizeof(demo_key_id)];
  size_t size;
  EXPECT(pjv_get_bytes(ctx, PJV_PARAM_REF_FACTORY_IDENTITY_KEY_ID, saved_key_id, sizeof(saved_key_id), &size), PJV_OK);
  EXPECT(pjv_get_write_threshold(ctx, PJV_PARAM_REF_FACTORY_IDENTITY_KEY_ID, &threshold), PJV_OK);
  CHECK(size == sizeof(demo_key_id) && memcmp(saved_key_id, demo_key_id, size) == 0 &&
        threshold == 10);
  puts("Reset: speed=3, quiet=off; calibration and factory key reference preserved");

  /* 风速门槛已归零，UI 可再次用等级 2 原子提交风速和静音设置。 */
  CHECK(fan_settings_allowed(2, true));
  const pjv_entry reset_fan_settings[] = {
      {PJV_PARAM_REF_SETTINGS_FAN_SPEED, pjv_value_number(2)},
      {PJV_PARAM_REF_SETTINGS_FAN_QUIET_MODE, pjv_value_bool(true)},
  };
  EXPECT(pjv_write_batch(ctx, write_sources[SOURCE_UI].name, reset_fan_settings,
                         ARRAY_COUNT(reset_fan_settings)),
         PJV_OK);
  EXPECT(pjv_get_number(ctx, PJV_PARAM_REF_SETTINGS_FAN_SPEED, &speed), PJV_OK);
  EXPECT(pjv_get_bool(ctx, PJV_PARAM_REF_SETTINGS_FAN_QUIET_MODE, &quiet), PJV_OK);
  CHECK(speed == 2 && quiet);
  puts("UI: settings writable again after reset");
  /* 先关闭最后一个 PJV 句柄，再销毁宿主提供的原生锁。 */
  pjv_close(ctx);
#ifdef PJV_DEMO_NATIVE_MUTEX
  pjv_sync_native_destroy(&mutex);
#endif
  return EXIT_SUCCESS;
}
