# 参数库使用说明

本文说明接入配置、参数读写、存储提交和快照转换的行为；构建与快速开始见 [`README.md`](README.md)。

## 移植契约速查

- 每次成功的 `read_all` 都必须有与缓冲区所有权匹配的释放方式。自定义库分配器时，显式配置 `release_read`；仅当读缓冲区也由同一分配器分配时，才使用 `pjv_release_read_default`。`replace_atomic` 返回失败必须保留旧快照；同一底层快照在可写句柄的整个生命周期内只允许一个写入者。见[存储回调与提交](#存储回调与提交)。
- 启用 `PJV_ENABLE_LOCKING=1` 时，`lock` 和 `unlock` 必须同时提供或同时省略。不要在调用前持有该互斥锁，回调不得重入同一句柄。`pjv_get` 返回的字符串和字节是借用数据；共享句柄优先用 `pjv_get_string` 或 `pjv_get_bytes`。见[多线程与借用数据生命周期](#多线程与借用数据生命周期)。
- JSON→BIN 转换不验证目标参数表；导入时可用 `pjv_open_strict` 验证实际读到的候选文件。快照缺少新增键时不会逐键回退到内置默认值，需要由应用决定何时同步。见[读取与维护](#读取与维护)和[快照转换](#快照转换)。

## 接入配置

[`pjv_config`](include/pjv.h) 由调用方持有，配置及其引用的数据在整个句柄生命周期内须保持有效且不变。

| 配置项 | 用途 |
| --- | --- |
| `file_list` | 至少配置一个文件。每个文件包含 `.path`、`default_id` 和参数表；`.name` 可选，未配置时用 `.path` 作为逻辑名。文件之间实际传入的路径字符串不得重复，逻辑名也不得重复；库不会识别路径别名。键在各自文件内唯一，由组名和键名共同标识。 |
| `source_list` | 登记显式写入的来源及其 `uint32_t` 等级，可为空；来源名称非空且唯一。 |
| `storage` | 提供[存储回调](#存储回调与提交)；读写快照使用 `.path`，不使用逻辑名。 |
| `auth` | 文件配置 `.restricted_write` 时用于显式写入鉴权；没有鉴权回调时，受限文件的显式写入会被拒绝。 |

## 参数清单

`.def` 清单同时生成参数表和编译期键索引。每个 `PJV_SCHEMA` 至少包含一行，按组名、键名排序，行间不加逗号；`.params` 和 `.param_count` 由宏填充。下面是 [`settings.def`](examples/params/settings.def) 的第一版：

```c
#define PJV_SCHEMA_SYMBOL PJV_SCHEMA_FILE(settings_v1)
PJV_SCHEMA(
    (.name = "settings", .path = "settings." PJV_SNAPSHOT_EXTENSION, .default_id = "air-v1"),
    PJV_ROW_BOOL(fan, quiet_mode, false)
    PJV_ROW_INTEGER(fan, speed, 2, PJV_BOUNDS(1, 5))
    PJV_ROW_INTEGER(sensor, offset, 0, PJV_BOUNDS(-20, 20))
)
#undef PJV_SCHEMA_SYMBOL
```

在使用清单的源文件中声明它：

```c
#include "pjv_schema.h"
#define PJV_SCHEMA_EMIT PJV_SCHEMA_DECLARE
#include "params/settings.def"
#undef PJV_SCHEMA_EMIT
```

再在恰好一个 `.c` 文件中定义它（声明和定义可放在同一个 `.c`）：

```c
#include "pjv_schema.h"
#define PJV_SCHEMA_EMIT PJV_SCHEMA_DEFINE
#include "params/settings.def"
#undef PJV_SCHEMA_EMIT
```

将 `PJV_SCHEMA_FILE(settings_v1)` 加入应用的文件配置表，在调用处用 `PJV_KEY(settings_v1, fan, speed)` 获取 `pjv_ref`。`settings_v1` 是 C 符号的短名，不是快照路径；键引用优先使用 `.name`，未配置则使用 `.path`。同一清单可以声明同一逻辑文件的多个版本，但一个句柄只能注册其中一版；示例关闭句柄后才切换到 `settings_v2`。若路径在运行时设置，请在清单中指定稳定的 `.name`，再为配置表中的副本设置 `.path`。完整接入见 [`examples/demo.c`](examples/demo.c)。

声明和定义必须展开完全相同的清单行与顺序：`PJV_KEY` 用声明时生成的索引引用定义中的参数表，不要按编译单元条件增删行。

### 参数类型与校验

| 类型 | 调用方传递的值 | 约束 |
| --- | --- | --- |
| `PJV_BOOL` | `bool` | 不接受用数值代替布尔值。 |
| `PJV_NUMBER` | `double` | 必须有限；可通过 `PJV_BOUNDS(min, max)` 设闭区间，`PJV_NO_BOUNDS` 表示不另设业务范围。 |
| `PJV_STRING` | NUL 结尾的 UTF-8 字符串 | 可为空串，不支持内嵌 NUL。 |
| `PJV_BYTES` | `pjv_bytes`（字节指针和长度） | 每个参数指定固定长度，范围为 1 到 `PJV_MAX_BYTES_LENGTH`（65,535）字节；实际可保存的大小受快照格式和平台资源限制。保留所有字节，包括 NUL 和前导零。 |

普通数值用 `PJV_ROW_NUMBER`，需要整数约束时用 `PJV_ROW_INTEGER`（手写表用 `PJV_PARAM_INTEGER`）。两者都是 `PJV_NUMBER`，用同一套数值读写接口；整数约束作用于 `double` 值。`3` 与 `3.0` 等价，`3.5` 会校验失败，不会被截断。

`PJV_ROW_INTEGER` 只接受从 −9,007,199,254,740,992 到 +9,007,199,254,740,992（即 −2⁵³ 到 +2⁵³，含端点）的整数。这个区间内的每个整数都能用 binary64 `double` 精确表示。内置默认值、新写入和快照中的默认值及显式值都要通过这项校验；`PJV_BOUNDS` 可以进一步缩小区间，`PJV_NO_BOUNDS` 不会取消这项限制。库校验的是转换后的 `double`，不能检测转换前已经发生的舍入。普通 `PJV_ROW_NUMBER` 不受此区间限制。

有默认值时，在 `.def` 中用 `PJV_ROW_BYTES(device, vendor_data, 45, vendor_default)` 声明固定 45 字节，并在展开定义前定义默认数组（例如 `static const uint8_t vendor_default[45] = {0};`）。无默认值时，用 `PJV_ROW_BYTES_NO_DEFAULT(identity, key_id, 4)`，见 [`factory.def`](examples/params/factory.def)；在没有保存值也没有默认值时，读取返回 `PJV_NO_VALUE`。手写表可分别用 `PJV_PARAM_BYTES` 和 `PJV_PARAM_BYTES_NO_DEFAULT`。长度单位是字节，不是位。默认数组和写入值必须刚好符合声明长度，不补零、不截断。

`pjv_get_bytes(ctx, ref, buffer, capacity, &size)` 把原始字节读入调用方的 `uint8_t` 缓冲区；可以按参数的固定长度准备容量。写入时用 `pjv_write_bytes(ctx, ref, source, value)` 按值传入 `pjv_bytes`，批量写入用 `pjv_value_bytes(value)` 构造条目。实际字节可用 `0xNN` 初始化，例如 `const uint8_t data[] = {0x00, 0xff};`，再用 `pjv_bytes value = { .data = data, .length = sizeof(data) };`。这是两个原始字节，不是字符串 `"0x00ff"`。

加载快照时，参数声明或保存的值涉及字节类型，就会按该键的参数声明校验类型和长度（若该键存在于参数表）。校验失败时，`pjv_open` 返回 `PJV_FORMAT_ERROR`，不改写快照。

手写参数表可省略 `.default_value`，此时为 `PJV_NONE`；它只表示无默认值，不是可写入的参数类型，不能作为参数值保存。内置默认值若存在，须匹配参数的类型和约束，否则 `pjv_open` 在读取快照前返回 `PJV_INVALID_ARGUMENT`。

快照中有整数约束的参数必须符合声明的类型、整数和范围约束，否则 `pjv_open` 返回 `PJV_FORMAT_ERROR`，不改写快照。对于不涉及字节类型、也没有整数约束的值，加载时检查快照格式，不按参数表重新校验类型和业务范围。

## 读取与维护

`pjv_open` 和 `pjv_open_strict` 都只加载快照，不写盘；失败且提供了输出指针时，将句柄输出置为 `NULL`。`pjv_open` 保持原有兼容行为；`pjv_open_strict` 拒绝未声明的键（包括只有门槛的记录），并按当前参数表校验所有已保存的默认值和显式值。违反声明返回 `PJV_FORMAT_ERROR`。缺失快照、新增键缺项或 `default_id` 不同都不算错误，也不会触发自动同步。删除键、改变类型或收紧约束时，请在启用严格加载前准备迁移或回滚策略。

读取不需要来源或鉴权，也不会读写存储。上层可以用同一个 `pjv_ref` 按需查询：

| 接口 | 读取内容 |
| --- | --- |
| `pjv_get` | 合并值：优先取显式值，否则取当前默认值。 |
| `pjv_get_default` | 只读当前默认值，忽略显式值。 |
| `pjv_get_explicit` | 只读显式值，不回退到默认值。仅记录门槛不算有显式值。 |
| `pjv_get_write_threshold` | 当前写入门槛（`uint32_t`）。已知键未记录门槛时返回 `0`；查询本身不判断写入是否获准。 |

未知文件或键返回 `PJV_NOT_FOUND`；已知键在所查值层没有值时返回 `PJV_NO_VALUE`。这两种情况都不改输出。分别查询是独立调用，不保证观察到同一次状态。

| 状态 | 当前默认值层 |
| --- | --- |
| 快照缺失 | 使用内置默认值。首次实际写入也可创建快照，无须预先同步。 |
| 已加载快照 | 使用快照里的整层默认值；缺少某个键时，不逐键回退到内置默认值。 |
| 同步成功 | 使用内置默认值整层，保留显式值和门槛。同步失败则保留原层。 |

### 检测默认值变化

打开后，应用可分别检测两类变化。`default_id` 是手写标签，不是快照格式版本；忘记改标签也不影响默认值内容检测。

| 接口 | 比较什么 |
| --- | --- |
| `pjv_default_id_changed(ctx, "display", &id_changed)` | 快照里的 `default_id` 与当前固件手写的标签。不计算 UUID。 |
| `pjv_default_uuid_changed(ctx, "display", &uuid_changed)` | 快照里的默认值与当前固件内置的默认值。只改 `default_id` 不算内容变化。 |

两个接口互不影响，都不写快照。返回 `PJV_OK` 时，输出为 `true` 表示检测到变化，为 `false` 表示一致；`PJV_NO_VALUE` 表示没有快照可比，不等于「没有变化」。非 `PJV_OK` 时不修改输出。

检测到变化后，应用可继续使用已保存的默认值，也可按自己的策略调用 `pjv_sync_defaults`，同步该文件的 `default_id` 和整层默认值。库不要求先调用检测接口，也不会因为检测到变化而自动同步。

UUID 在检测时内部计算，不写入快照；库只返回是否变化，日志由应用负责。UUID 不包含 `default_id`、显式值或门槛，也不用于安全校验；UUID 相同时仍以实际默认值比较为准。数值 UUID 需要二进制浮点；不支持时返回 `PJV_FORMAT_ERROR`。

### 同步与其他维护操作

使用 `pjv_open` 兼容加载时，快照中未在参数表声明的键仍保留其显式值和门槛，显式值可读；普通写入只接受参数表中声明的键。

| 操作 | 改动 |
| --- | --- |
| `pjv_write` / `pjv_write_batch` | 设置显式值，门槛更新为来源等级；显式值和门槛均未变化时不保存。 |
| `pjv_sync_defaults` | 创建缺失的快照，或同步 `default_id` 和整层默认值；保留显式值和门槛。已有快照的标签与默认值都一致时，不写盘。 |
| `pjv_revert` | 清除所选键的显式值和门槛，不改默认值。`PJV_REVERT_LIST` 的空清单不改变任何键；`PJV_REVERT_EXCEPT_LIST` 的空清单选择全部。`PJV_REVERT_ALL` 要求 `keys == NULL` 且 `count == 0`。 |
| `pjv_reset_threshold` | 仅清零指定键的门槛，不改值。 |

## 多线程与借用数据生命周期

`PJV_ENABLE_LOCKING` 只控制内部是否调用互斥回调。两种模式都使用 `pjv_open`、`pjv_close` 和同一套读写、维护接口。

- **`PJV_ENABLE_LOCKING=0`（默认）**：忽略 `pjv_config.mutex`，不执行任何互斥回调。多线程共享同一实例时，应用须自行串行化所有调用，包括读取；使用借用数据时也要持续保护它。
- **`PJV_ENABLE_LOCKING=1`**：在打开前初始化应用自己的互斥锁，在 `pjv_config.mutex` 中提供 `user`、`lock` 和 `unlock`。两个回调均为空时，该实例不加锁；只提供其中一个，`pjv_open` 返回 `PJV_INVALID_ARGUMENT`。`lock` 必须阻塞到拿到锁，两个回调都必须成功，并提供线程间内存同步。

Windows 和 POSIX 的接入示例见 [`examples/demo.c`](examples/demo.c)，构建命令见[快速开始](README.md#快速开始)。RTOS 应用可接入自己的互斥锁；设备库不依赖平台线程库。

- **锁的范围**：一次操作只持锁一次，覆盖鉴权、存储和成功后的状态更新。先读再写是两次独立调用，不是原子操作。不要在调用前预先持有配置中的互斥锁；回调不能重入同一实例，也不能等待其他线程调用该实例。跨多个实例共享的后端资源需要后端自行同步。
- **类型化读取**：`pjv_get_string` 和 `pjv_get_bytes` 始终复制到调用方提供的缓冲区；配置内部锁时在锁内完成。容量和返回大小均以字节计，字符串包含末尾 NUL。容量不足时返回 `PJV_BUFFER_TOO_SMALL`，报告所需大小且不修改缓冲区；其他错误既不修改大小也不修改缓冲区。可传 `NULL, 0` 探测容量，下一次读取时值可能已变。
- **通用读取**：`pjv_get`、`pjv_get_default` 和 `pjv_get_explicit` 返回的字符串或字节指针在所属文件下一次成功变更或句柄关闭时失效。内部锁在返回前已释放；共享句柄读取合并值时可用上述复制接口，使用借用数据则须保证整个借用期间没有相应文件的变更或关闭。
- **关闭**：成功打开后才能向其他线程发布句柄。关闭时先阻止新调用，并等待所有调用（包括正在等锁的线程）退出，再调用 `pjv_close`。关闭返回后才能销毁锁；不能再使用已释放的句柄。配置和回调上下文须保持有效直到关闭返回。

## 写入与鉴权

- **批次与来源**：来源须已登记，名称非空且唯一。非空批次的所有键必须指向同一文件，键非空且不重复；空批次只校验来源，不鉴权、不提交。
- **受限文件**：基础检查后，每个非空批次做一次文件级鉴权。没有回调或鉴权未通过时拒绝整批。来源名不代表身份；受限文件不限制读取，也不加密快照。
- **逐键校验**：目标须在参数表内，来源等级不低于该键门槛。值须匹配类型及[对应约束](#参数类型与校验)，包括数值范围、整数约束、UTF-8 和固定字节长度。
- **维护权限**：同步默认值、恢复参数与重置门槛不鉴权，由应用限制调用。

## 存储回调与提交

应用通过 [`pjv_storage`](include/pjv.h) 传入回调，库不直接访问文件系统。存储始终使用 `.path`，而不是逻辑名 `.name`。长度统一按字节计。

| 回调 | 接入契约 |
| --- | --- |
| `read_all`（必需） | `PJV_OK` 时交付 BIN 缓冲区供库只读使用，允许包含 NUL，不要求结尾 NUL。`PJV_NOT_FOUND` 表示快照缺失；其他错误向上传递。非 `PJV_OK` 时缓冲区仍由后端负责。 |
| `release_read` | 每次 `read_all` 成功后释放一次，即使解码或严格校验失败。省略时仍使用标准 `free()`，而不是库的 `PJV_FREE`。启用 `PJV_ALLOCATOR_HEADER` 时须显式设置此回调：缓冲区由与库相同的 `PJV_MALLOC` 分配时，可设为 `pjv_release_read_default`；否则提供与后端分配器或所有权匹配的回调。静态缓冲区和 Flash 映射区也需要自己的回调（若无需释放，可为空操作）。 |
| `replace_atomic`（必需） | 只在回调期间借用 `size` 个字节，不接管缓冲区；需要留存时由后端复制。返回失败必须保留原快照。 |

有实际变更时，库先校验并在内存中准备新状态，再编码整份快照、调用 `replace_atomic`，仅在保存成功后更新句柄内的状态。单键变更也会重写整份快照；不支持跨文件事务。原子替换由后端提供，库不能替后端恢复被部分覆盖的快照。

**同一底层快照只允许一个写入者。** 对每份会被修改的快照，应用须在可写句柄从打开到关闭期间排除其他写入者，包括使用路径别名的句柄和外部写入者。库只在打开时加载快照，不会在保存前重读；即使单线程调用或给每次写入单独加锁，两个可写句柄仍可能用旧状态覆盖较新的快照。

## 状态码与失败处理

| 状态 | 常见原因 |
| --- | --- |
| `PJV_OK` | 操作成功；若未发生实际变更，不一定调用保存回调。 |
| `PJV_INVALID_ARGUMENT` | 配置或调用参数无效，例如批次里有重复键。 |
| `PJV_NOT_FOUND` | 参数操作引用了未知文件或键；在 `read_all` 回调中则表示快照缺失，库可继续打开并使用内置默认值。 |
| `PJV_NO_VALUE` | 读取时：已知键在所查值层没有值；合并读取时表示既无显式值，也无当前默认值。检测默认值变化时：该文件没有已保存的快照可比。 |
| `PJV_DENIED` | 写入来源未知、文件鉴权未通过，或来源等级低于写入门槛。 |
| `PJV_VALIDATION_FAILED` | 读出的值和类型化接口不匹配，或写入值不符合参数类型、闭区间、整数或固定字节长度约束。 |
| `PJV_FORMAT_ERROR` | 快照损坏、格式或版本不受支持、保存的整数或固定长度字节字段不合规，或数据超出目标编码范围。该状态不定位具体损坏位置。 |
| `PJV_STORAGE_ERROR` | 存储后端报告读写失败。 |
| `PJV_NO_MEMORY` | 分配失败；不能据此推断快照损坏。 |
| `PJV_BUFFER_TOO_SMALL` | 复制读取的缓冲区过小；长度输出给出所需容量，缓冲区不变。 |

除 `PJV_BUFFER_TOO_SMALL` 会报告所需容量外，读取失败不修改输出。校验、编码或保存失败不会提交新状态。打开失败的句柄输出规则见[读取与维护](#读取与维护)。

## 快照与边界

设备持久化固定使用 BIN，不根据文件名选择格式。快照保存 `default_id`、默认值、显式值和写入门槛。

BIN 采用小端格式，校验版本、CRC32 和内部记录边界；CRC32 用于检测常见损坏，不用于身份验证或防篡改。任何包含 BIN 编解码器的构建都要求 `double` 为 binary64，浮点与整数采用相同的字节序。每份快照最多编码 65,535 个组，每组最多 65,535 个条目；`default_id`、组名、键名和字符串值各最多 65,535 字节。字符串值可以为空，标识符不可为空。字节值由独立类型标记、16 位小端长度和原始字节组成。

长文本和大块二进制对象宜放在库外，参数只存放路径、资源 ID 或其他元数据。

## 快照转换

### 设备端内存接口

1. 按[编译期配置](README.md#编译期配置)将 CMake 选项 `PJV_ENABLE_SNAPSHOT_CONVERSION` 设为 `ON` 并重新构建。链接 `pjv::pjv` 的 CMake 应用会继承 `include/convert/` 头文件搜索路径；手动构建见[移植说明](README.md#目录与移植)。
2. 包含 [`pjv_snapshot_convert.h`](include/convert/pjv_snapshot_convert.h)，调用 `pjv_snapshot_convert(source, target, input, input_size, &output, &output_size)`。源格式和目标格式分别用 `PJV_SNAPSHOT_JSON` 或 `PJV_SNAPSHOT_BIN` 指定；输入是一份完整快照的内存缓冲区。
3. 成功后用 `pjv_snapshot_convert_free(output)` 释放结果，不要直接调用 `free()`。失败时，`output` 和 `output_size` 保持不变。

JSON 输入不要求末尾 NUL；JSON 输出带末尾 NUL，长度不计终止符。转换不读写存储；`pjv_open` 仍只加载 BIN。转换需要临时状态和缓冲区，资源受限的设备可保持默认关闭。

### 主机命令行工具

`pjv_convert` 与设备内存接口共用 C 编解码实现。直接传入 `.json` 或 `.bin` 路径，可选传入输出路径，见[主机端快照转换](README.md#主机端快照转换)。输入文件必须是一份完整快照，不能是整块 Flash、固件镜像或带外层存储头的备份。输出路径必须不存在，以工具成功退出为准。

### 共用的格式和校验规则

- **保留内容**：保留 `default_id`、默认值、显式值和有效写入门槛，包括只有非零门槛的记录。不保留 JSON 的原始排版或数字写法；例如，结果可省略零门槛。
- **校验范围**：检查源快照格式以及数据能否用目标格式表示，不按设备参数表校验。合法 JSON 也可能超出 BIN 上限；转换成功也不保证目标固件能加载。安装前用目标参数表调用 `pjv_open_strict`，并让验证配置的 `.path` 或 `read_all` 指向待安装的 BIN。只有实际读到候选文件并加载成功才算通过；缺失后回退到内置默认值不算通过。
- **JSON 约束**：`format` 和 `threshold` 必须是整数，接受 `1`、`1.0`、`1e0` 等等价写法；门槛范围为 0 到 4,294,967,295。普通参数数值解析为 binary64，固定字节值使用 `{"bytes":"00ff"}`，不使用 `null` 表示无默认值。JSON 无校验和。
- **数值环境**：`LC_NUMERIC` 须使用 `.` 作为小数点；平台定义 `FE_TONEAREST` 时，舍入模式也须为 `FE_TONEAREST`。不符合要求时，转换返回 `PJV_FORMAT_ERROR`，不会改变这些设置。JSON 编码结果超过 `INT_MAX` 字节时转换失败。

转换不负责替换线上快照、切换路径或编排启动、OTA 和回滚，也不能代替带校验与鉴权的参数写入接口。

## 运行性能基准

[`pjv_bench`](tests/benchmarks/bench_pjv.c) 使用合成参数和内存存储回调，输出各项操作的耗时中位数，不包含真实存储 I/O。以下用单配置生成器运行 16 参数场景：

```sh
cmake -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DPJV_BUILD_TESTS=OFF -DPJV_BUILD_BENCHMARKS=ON
cmake --build build-bench --target pjv_bench
./build-bench/tests/pjv_bench small-mixed
```

不传场景名时运行全部场景；长字符串可单独运行 `long-utf8`。Windows 可执行文件名为 `pjv_bench.exe`；多配置生成器在构建命令中加 `--config Release`，在 `tests/Release/` 下运行。

只测库内提交成本时运行 `./build-bench/tests/pjv_bench --commit-only medium-mixed`。该模式预先填满覆盖表，再交替写入两组值，分别测单项、部分批次和整批变更。写回调只记录提交次数和字节数，不复制、不落盘。输出包含耗时中位数、两次交替提交中的最大库堆占用、最大成功分配次数和最大 BIN 字节数。堆统计包含已有库状态，不含测试数据、分配器开销或栈；计时包含测试分配器的计数开销。
