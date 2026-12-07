# 参数库使用说明

本文说明接入配置、参数读写、存储提交和快照转换的行为；构建与快速开始见 [`README.md`](README.md)。

## 接入配置

[`pjv_config`](include/pjv.h) 由调用方持有，配置及其引用的数据在整个句柄生命周期内须保持有效且不变。

| 配置项 | 用途 |
| --- | --- |
| `file_list` | 至少配置一个文件。每个文件包含 `.path`、`default_id` 和参数表；`.name` 可选，未配置时用 `.path` 作为逻辑名。文件之间实际传入的路径字符串不得重复，逻辑名也不得重复；库不会识别路径别名。键在各自文件内唯一，由组名和键名共同标识。 |
| `source_list` | 登记显式写入的来源及其 `uint32_t` 等级，可为空；来源名称非空且唯一。 |
| `storage` | 提供[存储回调](#存储回调与提交)；读写快照使用 `.path`，不使用逻辑名。 |
| `auth` | 文件配置 `.restricted_write` 时用于显式写入鉴权；没有鉴权回调时，受限文件的显式写入会被拒绝。 |

## 参数清单

`.def` 清单同时生成参数表和编译期键索引。清单至少包含一行，按组名、键名排序，行间不加逗号；`.params` 和 `.param_count` 由宏填充。下面是 `machine.def` 的最小示例：

```c
#define PJV_SCHEMA_SYMBOL PJV_SCHEMA_FILE(machine)
PJV_SCHEMA(
    (.path = "machine." PJV_SNAPSHOT_EXTENSION, .default_id = "machine-v1"),
    PJV_ROW_INTEGER(client, connect_timeout_ms, 3000, PJV_BOUNDS(100, 60000))
)
#undef PJV_SCHEMA_SYMBOL
```

在使用清单的源文件中声明它：

```c
#include "pjv_schema.h"
#define PJV_SCHEMA_EMIT PJV_SCHEMA_DECLARE
#include "machine.def"
#undef PJV_SCHEMA_EMIT
```

再在恰好一个 `.c` 文件中定义它（声明和定义可放在同一个 `.c`）：

```c
#include "pjv_schema.h"
#define PJV_SCHEMA_EMIT PJV_SCHEMA_DEFINE
#include "machine.def"
#undef PJV_SCHEMA_EMIT
```

将 `PJV_SCHEMA_FILE(machine)` 加入应用的文件配置表，在调用处用 `PJV_KEY(machine, client, connect_timeout_ms)` 获取 `pjv_ref`。`machine` 是 C 符号的短名，不是快照路径；键引用优先使用配置的 `.name`，未配置则使用 `.path`。若路径在运行时设置，请在清单中指定稳定的 `.name`，再为配置表中的副本设置 `.path`。完整接入方式见 [`examples/demo.c`](examples/demo.c)。

声明和定义必须展开完全相同的清单行与顺序：`PJV_KEY` 用声明时生成的索引引用定义中的参数表，不要按编译单元条件增删行。

### 参数类型与校验

| 类型 | 调用方传递的值 | 约束 |
| --- | --- | --- |
| `PJV_BOOL` | `bool` | 不接受用数值代替布尔值。 |
| `PJV_NUMBER` | `double` | 必须有限；可通过 `PJV_BOUNDS(min, max)` 设闭区间，`PJV_NO_BOUNDS` 表示不另设业务范围。 |
| `PJV_STRING` | NUL 结尾的 UTF-8 字符串 | 可为空串，不支持内嵌 NUL。 |
| `PJV_BYTES` | `pjv_bytes`（字节指针和长度） | 每个参数指定固定长度，范围为 1 到 `PJV_MAX_BYTES_LENGTH`（65,535）字节；实际可保存的大小受快照格式和平台资源限制。保留所有字节，包括 NUL 和前导零。 |

普通数值用 `PJV_ROW_NUMBER`，需要整数约束时用 `PJV_ROW_INTEGER`（手写表用 `PJV_PARAM_INTEGER`）。两者都是 `PJV_NUMBER`，用同一套数值读写接口；整数约束作用于 `double` 值。`3` 与 `3.0` 等价，`3.5` 会校验失败，不会被截断。这与 [JSON 快照元数据的精确整数校验](#快照与边界) 不同。

`PJV_ROW_INTEGER` 只接受从 −9,007,199,254,740,992 到 +9,007,199,254,740,992（即 −2⁵³ 到 +2⁵³，含端点）的整数。这个区间内的每个整数都能用 binary64 `double` 精确表示。内置默认值、新写入和快照中的默认值及显式值都要通过这项校验；`PJV_BOUNDS` 可以进一步缩小区间，`PJV_NO_BOUNDS` 不会取消这项限制。库校验的是转换后的 `double`，不能检测转换前已经发生的舍入。普通 `PJV_ROW_NUMBER` 不受此区间限制。

在 `.def` 中用 `PJV_ROW_BYTES(device, vendor_data, 45, vendor_default)` 声明固定 45 字节；在展开定义的文件中先定义 `static const uint8_t vendor_default[45] = {0};`。手写表可用 `PJV_PARAM_BYTES`，如无默认值则直接配置 `.type = PJV_BYTES` 和 `.bytes_length = 45`。长度单位是字节，不是位。默认数组和写入值必须刚好符合声明长度，不补零、不截断。

字节读写统一用 `pjv_bytes`：`pjv_get_bytes(ctx, ref, &value)` 填充结构体，`pjv_write_bytes(ctx, ref, source, value)` 按值接收结构体，批量写入用 `pjv_value_bytes(value)` 构造条目。实际字节可用 `0xNN` 初始化，例如 `const uint8_t data[] = {0x00, 0xff};`，再用 `pjv_bytes value = { .data = data, .length = sizeof(data) };`。这是两个原始字节，不是字符串 `"0x00ff"`。

部署时若在字节类型与其他类型之间切换，或更改固定长度，需要先迁移保存的默认值和显式值；不匹配的旧快照会被拒绝，不会自动改写。

手写参数表可省略 `.default_value`，此时为 `PJV_NONE`；它只表示无默认值，不是可写入的参数类型，也不等价于快照中的 JSON `null`。内置默认值若存在，须匹配参数的类型和约束，否则 `pjv_open` 在读取快照前返回 `PJV_INVALID_ARGUMENT`。

为已有字段启用整数约束前，先备份并验证旧快照中的默认值和显式值。不符合现有整数、类型或范围约束时，`pjv_open` 返回 `PJV_FORMAT_ERROR`，不改写快照；仅更新 `default_id` 不能修复。普通字段的旧值不统一按当前参数表重验；更改类型或收紧普通数值范围时，不要依赖打开快照自动迁移旧值。

## 读取与维护

`pjv_open` 加载配置中的快照，不写盘；失败且提供了输出指针时，将句柄输出置为 `NULL`。读取不需要来源或鉴权：先取显式值，没有显式值时才查当前默认值层。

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

UUID 在检测时计算，不需要构建脚本，不写入快照，也不作为接口结果返回。检测成功时，标准输出中的 `saved_uuid` 来自已保存的快照，`firmware_uuid` 来自当前固件；没有快照时不打印。UUID 不包含 `default_id`、显式值或门槛，也不用于安全校验；UUID 相同时仍以实际默认值比较为准。数值 UUID 需要二进制浮点；不支持时返回 `PJV_FORMAT_ERROR`。使用该接口的嵌入式应用应按需要重定向运行库的 `stdout`。

### 同步与其他维护操作

从参数表删键不会自动清掉快照中的旧显式值或门槛；旧显式值仍可读，但普通写入只接受当前参数表里的键。

| 操作 | 改动 |
| --- | --- |
| `pjv_write` / `pjv_write_batch` | 设置显式值，门槛更新为来源等级；显式值和门槛均未变化时不保存。 |
| `pjv_sync_defaults` | 创建缺失的快照，或同步 `default_id` 和整层默认值；保留显式值和门槛。已有快照的标签与默认值都一致时，不写盘。 |
| `pjv_revert` | 清除所选键的显式值和门槛，不改默认值。`PJV_REVERT_LIST` 的空清单不改变任何键；`PJV_REVERT_EXCEPT_LIST` 的空清单选择全部。`PJV_REVERT_ALL` 要求 `keys == NULL` 且 `count == 0`。 |
| `pjv_reset_threshold` | 仅清零指定键的门槛，不改值。 |

## 多线程与借用数据生命周期

- 同一 `ctx` 不支持并发调用，包括并发读取。库不为句柄加锁；多线程共享同一 `ctx` 时，由应用用同一把外部互斥锁包住读取、写入、维护和关闭。关闭前须确保其他线程不再使用该句柄；回调不得重入同一 `ctx`。
- `pjv_get_string`、`pjv_get_bytes` 和 `pjv_get` 返回的字符串或字节数据是借用值，有效期至所属文件下一次成功变更或句柄关闭。共享句柄时须在同一把锁内读取和使用数据；若要解锁后使用或交给其他线程，请先在锁内把数据复制到应用自有内存。只保存指针不会延长有效期。

## 写入与鉴权

- **批次与来源**：来源须已登记，名称非空且唯一。非空批次的所有键必须指向同一文件，键非空且不重复；空批次只校验来源，不鉴权、不提交。
- **受限文件**：基础检查后，每个非空批次做一次文件级鉴权。没有回调或鉴权未通过时拒绝整批。来源名不代表身份；受限文件不限制读取，也不加密快照。
- **逐键校验**：目标须在参数表内，来源等级不低于该键门槛。值须类型匹配；数值须有限，并符合已配置的闭区间和整数约束。
- **维护权限**：同步默认值、恢复参数与重置门槛不鉴权，由应用限制调用。

## 存储回调与提交

应用通过 [`pjv_storage`](include/pjv.h) 传入回调，库不直接访问文件系统。存储始终使用 `.path`，而不是逻辑名 `.name`。长度统一按字节计。

| 回调 | 接入契约 |
| --- | --- |
| `read_all`（必需） | `PJV_OK` 时交付缓冲区供库只读使用。JSON 必须额外提供可读的 `data[size] == '\0'`，不计入 `size`；BIN 可能包含 NUL，不要求结尾 NUL。`PJV_NOT_FOUND` 表示快照缺失；其他错误向上传递。非 `PJV_OK` 时缓冲区仍由后端负责。 |
| `release_read` | 每次 `read_all` 成功后释放一次，即使解码失败。省略时使用标准 `free()`，而不是库的 `PJV_FREE`；缓冲区须与标准 `free()` 兼容。启用 `PJV_REQUIRE_RELEASE_READ` 后，缺少此回调会使 `pjv_open` 在读快照前失败。 |
| `replace_atomic`（必需） | 只在回调期间借用 `size` 个字节，不接管缓冲区；需要留存时由后端复制。返回失败必须保留原快照。 |

有实际变更时，库先校验并在内存中准备新状态，再编码整份快照、调用 `replace_atomic`，仅在保存成功后更新句柄内的状态。单键变更也会重写整份快照；不支持跨文件事务。原子替换由后端提供，库不能替后端恢复被部分覆盖的快照。

**同一底层快照只允许一个写入者。** 对每份会被修改的快照，应用须在可写句柄从打开到关闭期间排除其他写入者，包括使用路径别名的句柄和外部写入者。库只在打开时加载快照，不会在保存前重读；即使单线程调用或给每次写入单独加锁，两个可写句柄仍可能用旧状态覆盖较新的快照。

## 状态码与失败处理

| 状态 | 常见原因 |
| --- | --- |
| `PJV_OK` | 操作成功；若未发生实际变更，不一定调用保存回调。 |
| `PJV_INVALID_ARGUMENT` | 配置或调用参数无效，例如批次里有重复键。 |
| `PJV_NOT_FOUND` | 参数操作引用了未知文件或键；在 `read_all` 回调中则表示快照缺失，库可继续打开并使用内置默认值。 |
| `PJV_NO_VALUE` | 读取时：已知键既无显式值，也无当前默认值。检测默认值变化时：该文件没有已保存的快照可比。 |
| `PJV_DENIED` | 写入来源未知、文件鉴权未通过，或来源等级低于写入门槛。 |
| `PJV_VALIDATION_FAILED` | 读出的值和类型化接口不匹配，或写入值不符合参数类型、闭区间、整数或固定字节长度约束。 |
| `PJV_FORMAT_ERROR` | 快照损坏、格式或版本不受支持、保存的整数或固定长度字节字段不合规，或数据超出目标编码范围。该状态不定位具体损坏位置。 |
| `PJV_STORAGE_ERROR` | 存储后端报告读写失败。 |
| `PJV_NO_MEMORY` | 分配失败，包括 JSON 解析时的内存不足；不能据此推断快照损坏。 |

参数读取失败不修改值输出。校验、编码或保存失败不会提交新状态；转换失败不修改输出指针和长度。打开失败的句柄输出规则见[读取与维护](#读取与维护)。

## 快照与边界

快照保存 `default_id`、默认值、显式值和写入门槛。日常读写格式由构建选项决定，不根据文件名选择。

- **BIN**：小端格式，校验版本、CRC32 和内部记录边界；CRC32 用于检测常见损坏，不用于身份验证或防篡改。任何包含 BIN 编解码器的构建都要求 `double` 为 binary64，浮点与整数采用相同的字节序。每份快照最多编码 65,535 个组，每组最多 65,535 个条目；`default_id`、组名、键名和字符串值各最多 65,535 字节。字符串值可以为空，标识符不可为空。
- **JSON**：读写或转换要求 `LC_NUMERIC` 使用 `.` 作为小数点。`format` 和 `threshold` 按 JSON 数字文本精确校验为整数，接受 `1`、`1.0`、`1e0` 等等价写法；门槛范围为 0 到 4,294,967,295。普通参数数值先解析为 `double`，再按适用规则校验。JSON 没有快照校验和：如果内容损坏后仍是另一份合法快照，结构校验无法识别。

BIN 和 JSON 都只读写版本 `1`，有无 `PJV_BYTES` 不影响版本。BIN 中字节值由独立类型标记、16 位小端长度和原始字节组成。JSON 中使用 `{"bytes":"00ff"}` 这样的十六进制对象，区别于普通字符串；如果整个 JSON 编码结果超过平台的 `INT_MAX` 字节，保存或转换会返回 `PJV_FORMAT_ERROR`。

长文本和大块二进制对象宜放在库外，参数只存放路径、资源 ID 或其他元数据。

### 快照格式怎么选

- **BIN**：默认格式，适合需要紧凑快照的设备，特别是以数值、布尔值和短字符串为主的参数表。启动耗时、保存耗时和峰值内存以目标设备实测为准。
- **JSON**：适合需要直接查看快照、用通用文本工具排查问题的场景。CMake 配置使用 `-DPJV_BINARY_SNAPSHOT=OFF`；直接编译时，库和应用均定义 `PJV_BINARY_SNAPSHOT=0`。

格式只影响快照加载和保存，不改变参数读写接口；相关选项见[构建选项与快照格式](README.md#构建选项与快照格式)。

## 快照转换

[`pjv_snapshot_convert`](include/pjv_snapshot_convert.h) 转换一份完整快照，源格式和目标格式必须不同。主机和设备共用转换实现，使用方式分别见[主机端迁移快照](README.md#主机端迁移快照)和[设备端转换快照](README.md#设备端转换快照)。

- **输入**：调用方提供原始快照字节和准确长度，转换器不修改输入。与 `read_all` 不同，给转换 API 的 JSON 不需要尾部 NUL，长度也不包含 NUL。输入不是整块 Flash、固件镜像或带外层存储头的缓冲区。
- **输出**：只在 `PJV_OK` 时交付结果。JSON 输出带 NUL，但 `output_size` 不计它；BIN 输出按长度使用。用 `pjv_snapshot_convert_free` 释放结果，不直接调用 `free()`。失败时输出指针和长度均不变。
- **保留内容**：保留 `default_id`、默认值、显式值和有效写入门槛，包括只有非零门槛的记录。不保留 JSON 的原始排版或数字写法；例如，结果可省略零门槛。
- **校验范围**：转换器检查源快照格式以及数据能否用目标格式表示，不按设备参数表校验。合法 JSON 也可能超出 BIN 上限；转换成功也不保证目标固件能加载，例如目标参数表可能新增了整数约束。切换前用目标配置调用 `pjv_open` 验证结果。

转换不负责替换线上快照、切换路径或编排启动、OTA 和回滚，也不能代替带校验与鉴权的参数写入接口。

## 运行性能基准

[`pjv_bench`](tests/benchmarks/bench_pjv.c) 使用合成参数和内存存储回调，输出各项操作的耗时中位数，不包含真实存储 I/O。用同一生成器和场景分别运行两种格式（以下为单配置生成器）：

```sh
cmake -S . -B build-bench-json -DCMAKE_BUILD_TYPE=Release -DPJV_BUILD_TESTS=OFF -DPJV_BUILD_BENCHMARKS=ON -DPJV_BINARY_SNAPSHOT=OFF
cmake -S . -B build-bench-bin -DCMAKE_BUILD_TYPE=Release -DPJV_BUILD_TESTS=OFF -DPJV_BUILD_BENCHMARKS=ON -DPJV_BINARY_SNAPSHOT=ON
cmake --build build-bench-json --target pjv_bench
cmake --build build-bench-bin --target pjv_bench
./build-bench-json/tests/pjv_bench large-numeric
./build-bench-bin/tests/pjv_bench large-numeric
```

不传场景名时运行全部场景；长字符串可单独运行 `long-utf8`。Windows 可执行文件名为 `pjv_bench.exe`；多配置生成器在构建命令中加 `--config Release`，在 `tests/Release/` 下运行。对设备启动或写入延迟有预算时，请用实际参数和目标设备的存储回调测量。
