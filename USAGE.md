# 参数库使用说明

本文说明参数表、读写和存储的接入约定；快速开始见 [`README.md`](README.md)。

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

普通数值用 `PJV_ROW_NUMBER`，整数用 `PJV_ROW_INTEGER`（手写表用 `PJV_PARAM_INTEGER`）。`PJV_BOUNDS(min, max)` 指定闭区间，`PJV_NO_BOUNDS` 不限范围。整数字段仍是 `PJV_NUMBER`：`3` 与 `3.0` 等价，`3.5` 不会被截断。

**为已有字段启用整数约束前**，先备份快照，并检查已保存的默认值和显式值是否为范围内的整数。不合规时 `pjv_open` 返回 `PJV_FORMAT_ERROR`，不改写快照；仅更新 `default_id` 不能修复。

## 读取与维护

参数按**文件 → 组 → 键**组织。读取优先返回显式值，否则返回默认值。已存在的快照在同步前使用已保存的默认值；快照缺失时使用内置默认值。

未配置的文件或未知的键返回 `PJV_NOT_FOUND`，已知键无值时返回 `PJV_NO_VALUE`，类型化读取的结果类型不符时返回 `PJV_VALIDATION_FAILED`。失败不修改输出。

| 操作 | 改动 |
| --- | --- |
| `pjv_write` / `pjv_write_batch` | 设置显式值，并将门槛更新为来源等级；不改默认值。 |
| `pjv_sync_defaults` | 创建缺失的快照或替换已有默认值，保留显式值和门槛。默认值与 `default_id` 均匹配时不写入。 |
| `pjv_revert` | 清除所选键的显式值、清零门槛，不改默认值。可恢复全部键、仅指定的键，或除指定键外的所有键。 |
| `pjv_reset_threshold` | 仅清零指定键的门槛，不改值。 |

## 多线程与字符串生命周期

- 同一 `ctx` 不支持并发调用，包括并发读取。库不为句柄加锁；多线程共享同一 `ctx` 时，由应用用同一把外部互斥锁包住读取、写入、维护和关闭。关闭前须确保其他线程不再使用该句柄；回调不得重入同一 `ctx`。
- `pjv_get_string` 和 `pjv_get` 返回的字符串是借用值，有效期至所属文件下一次成功变更或句柄关闭。共享句柄时须在同一把锁内读取和使用字符串；若要解锁后使用或交给其他线程，请先在锁内把字符串内容复制到应用自有内存。只保存指针不会延长有效期。

## 写入与鉴权

- **批次与来源**：来源须已登记，名称非空且唯一。非空批次的所有键必须指向同一文件，键非空且不重复；空批次只校验来源，不鉴权、不提交。
- **受限文件**：基础检查后，每个非空批次做一次文件级鉴权。没有回调或鉴权未通过时拒绝整批。来源名不代表身份；受限文件不限制读取，也不加密快照。
- **逐键校验**：目标须在参数表内，来源等级不低于该键门槛。值须类型匹配；数值须有限，并符合已配置的闭区间和整数约束。
- **维护权限**：同步默认值、恢复参数与重置门槛不鉴权，由应用限制调用。

## 快照与边界

- 内置默认值可以省略。若设置，须匹配参数类型；数值须有限，并符合已配置的闭区间和整数约束。内置默认值不合规时，`pjv_open` 在读取快照前返回 `PJV_INVALID_ARGUMENT`。
- 快照保存 `default_id`、默认值、显式值与门槛。已启用整数约束的字段，其快照中的默认值和显式值也须符合类型、整数和范围约束。不合规的快照返回 `PJV_FORMAT_ERROR`；`pjv_open` 不写盘。
- 应用通过 [`pjv_storage`](pjv.h) 提供存储。`replace_atomic` 必须保证失败时原数据不变；库只在保存成功后更新内存状态。不支持跨文件事务，也不协调多个句柄对同一快照的写入。
- JSON 快照编解码要求 `LC_NUMERIC` 使用 `.` 作为小数点。定义 `PJV_BINARY_SNAPSHOT=1` 时改用带版本号和 CRC32 的小端二进制快照；库不编译 JSON 编解码与内置 Parson。存储回调按长度处理原始字节，二进制数据可能包含 NUL，不要求结尾 NUL。
- 二进制构建要求 `double` 为 binary64，浮点与整数采用相同的字节序。快照最多包含 65,535 个组，每组最多 65,535 个条目；`default_id`、组名、键名和字符串值各最多 65,535 字节。字符串值可以为空，标识符不可为空。快照超出可编码范围时返回 `PJV_FORMAT_ERROR`，不提交任何变更。长文本与二进制对象建议在库外保存。

### 快照格式怎么选

- **JSON**：默认格式，适合需要直接查看快照、用通用文本工具排查问题的场景。
- **BIN**：需要减小快照体积时优先评估；特别是以数值、布尔值和短字符串为主的参数表。启动耗时、保存耗时和峰值内存以目标设备实测为准。

格式影响快照加载和保存，不改变参数读写接口。单项变更也会重写所属文件的整个快照；显式值和门槛均未变化时不保存。切换格式见 [主机端迁移快照](README.md#主机端迁移快照)。

### 运行性能基准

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
