# PJV TOML 规则

生成器读取 TOML，输出 C11 静态参数表（`.h` / `.c`）。

## 从 TOML 到 C：完整示例

下面是一份完整的 TOML，展示文件说明、schema 和紧贴参数表头的双语说明。`indicator` 组内的参数按键名排列：`enabled` 在 `level` 前。文件名、schema 名和路径都是示例，可按项目需要选用。

```toml
# 中文: 本文件定义面板指示灯的开关和亮度档位。
# English: This file defines whether the panel indicator is enabled and its brightness level.
[schemas.panel]
name = "panel"
path_stem = "panel"
default_id = "v1"

# 中文: 控制面板指示灯是否启用；true 为启用，false 为关闭，默认启用。
# English: Enables the panel indicator when true and disables it when false. Defaults to true.
[schemas.panel.groups.indicator.enabled]
type = "bool"
default = true

# 中文: 设置指示灯启用时的亮度档位；允许 1 到 5 的整数，默认 2 档。
# English: Sets the brightness level when the indicator is enabled. Accepts integer levels 1 through 5 and defaults to level 2.
[schemas.panel.groups.indicator.level]
type = "number"
integer_only = true
default = 2
minimum = 1
maximum = 5
```

例如，将上述内容保存为 PJV 仓库根目录下的 `panel.toml`，再从该目录用 Python 3.11+ 运行：

```sh
python -B pjv_tool/toml/pjv-toml-generate/scripts/pjv_toml_generate.py --output panel_params panel.toml
python -B pjv_tool/toml/pjv-toml-check/scripts/pjv_toml_check.py --sync --output panel_params panel.toml
```

第一条命令生成 `panel_params.h` 和 `panel_params.c`，第二条只检查生成物是否同步。业务代码可通过头文件中的 `PJV_PARAM_REF_PANEL_INDICATOR_LEVEL` 引用亮度参数。若同一生成目标包含多份 TOML，两条命令都要列出全部输入文件。

## 文件结构

顶层只允许 `schemas`。`[schemas.<id>]` 定义一个 schema。每个参数必须单独写成 `[schemas.<id>.groups.<group>.<key>]`，不得重复定义，不使用内联表或点号字段声明参数。

| 表字段 | 要求 |
| --- | --- |
| `default_id` | 必填，非空字符串；标识内置默认值。 |
| `path` / `path_stem` | 二选一。前者是完整快照路径；后者追加 `.` 和 `PJV_SNAPSHOT_EXTENSION`。 |
| `groups` | 必填；至少一个组，每组至少一个参数。 |
| `name` | 可选，非空字符串；省略时键引用使用 `path`。 |
| `restricted_write` | 可选布尔值，默认 `false`。 |
| `retired` | 可选；永久登记废弃字段。见[废弃字段](#废弃字段)。 |

`<id>`、`<group>`、`<key>` 和输出文件名主体须匹配 `[A-Za-z][A-Za-z0-9]*(?:_[A-Za-z0-9]+)*`；生成的 C 符号重名会失败。

## TOML 注释

全文的 `#` 注释都要中英成对、意思一致：第一行 `# 中文:`，第二行 `# English:`，两行都不能留空。不写行尾注释。

- **文件说明**写在文件最上面，说明这份文件定义什么、用于什么。
- **参数说明**必填，两行注释紧贴参数表头，不留空行。说明参数用途、影响的行为，以及适用的单位、取值含义、默认值和约束。
- **其他说明**按需写在对应的表头或字段上方。

参数说明缺失或过时（包括新增参数）时，先向用户索取中英文原文；不代写、不翻译、不填占位文字。仍然准确的说明保持原样。

工具只自动检查参数表头的注释格式，不合格就停止生成；其他位置的格式和注释内容由人工核对。只有参数表头的双语注释会复制到生成的 `.c` 参数项和 `.h` 引用函数前。可选字段 `description` 会另写入 `.h`，不能代替参数说明。

## TOML 参数顺序

每个 TOML 文件中的参数表头按 **schema ID → 组名 → 键名** 升序排列。同一 schema 的同一组必须连续，不要在其他组之后再回头添加参数。新增参数放到对应组的排序位置；移动时将表头前的两行说明与整张参数表一起移动。检查和生成工具发现乱序会报告文件和行号，不自动重排；多个 TOML 的命令行传入顺序不受此限制。

## 参数字段

公共字段：`type` 必填；`description` 可选、非空，写入生成的头文件注释。`default` 除 `bytes` 外必填。

| `type` | 字段 | 约束 |
| --- | --- | --- |
| `bool` | `default` | `true` 或 `false`。 |
| `number` | `default` | 有限数值且可表示为 C `double`。可选 `integer_only`（布尔）和成对的 `minimum` / `maximum`；默认值须落在闭区间内，`integer_only = true` 时还须是 ±2⁵³ 内的整数。 |
| `string` | `default` | UTF-8 字符串，可为空，不可含 NUL；BIN 最多保存 65,535 字节。 |
| `bytes` | `length` | 1～65535 的整数。`default` 可选；给出时须是恰好 `length` 个 0～255 的整数。 |

`bytes` 省略 `default` 即无默认值；`false`、`0`、`""` 都是有效默认值，`PJV_NONE` 不是可声明的 `type`。生成器拒绝未知字段、重复定义、非法标识符、非法默认值和符号冲突。

### 常见写法对照

下表只展示参数表内的字段写法，不包含实际定义必需的表头和双语说明。

| 场景 | TOML 表内字段 |
| --- | --- |
| 布尔开关，默认关闭 | `type = "bool"`、`default = false` |
| 有上下限的整数档位 | `type = "number"`、`integer_only = true`、`default = 2`、`minimum = 1`、`maximum = 5` |
| 有上下限的小数 | `type = "number"`、`default = 0.75`、`minimum = 0.0`、`maximum = 1.0` |
| 不限定区间的数值 | `type = "number"`、`default = -0.125`；不填写 `minimum` 和 `maximum` |
| 有内容的 UTF-8 字符串 | `type = "string"`、`default = "客厅净化器"` |
| 空字符串默认值 | `type = "string"`、`default = ""`；这是有默认值，不是缺省 |
| 带默认值的定长字节 | `type = "bytes"`、`length = 4`、`default = [0x00, 0x7f, 0x80, 0xff]`；这是四个原始字节 |
| 无默认值的定长字节 | `type = "bytes"`、`length = 4`；不填写 `default`，也不要写成 `default = []` |

例如，`path = "state/device.bin"` 指定完整快照路径，或用 `path_stem = "state/device"` 让生成代码拼接标准扩展名。二者只能选一项。显式 `name` 独立于快照路径，路径变更不要求改逻辑名。

## 废弃字段

字段按 **`name` → 组名 → 键名** 识别。废弃时从 `groups` 移到 `retired`，保留原组名和键名。发布基准校验比较 schema ID 和显式 `name`，不比较 TOML 文件名或存放位置。

例如，在 v2 废弃 `fan.legacy_boost`（节选）：

```toml
[schemas.settings]
name = "settings"

[schemas.settings.retired.fan.legacy_boost]
since = "v2"
reason = "旧增压模式已移除"
```

- `since` 和 `reason` 都是必填的非空白字符串，无须双语注释。后续版本保留登记和首次废弃的 `since`，可修订 `reason`，但不得把废弃键放回 `groups`。
- 发布前用 `--baseline <上一发布版 TOML>` 对比发布标签或归档中的原始清单；多个文件重复传入 `--baseline`。基准中每个 `name` 在当前输入中必须有且仅有一份同 schema ID、同 `name` 的定义。工具检查漏登记、删除登记、修改 `since` 及复用废弃键。未传基准时只能检查当前定义，无法发现已删掉的历史登记。
- 基准和 `retired` 记录都不生成 C 代码，也不清理设备快照。

## 多文件合并与 C 输出规范

### 输入与命名

- 每个生成目标必须明确列出完整的 TOML 输入，合并为同名的一对 `<output>.h` 和 `<output>.c`。不得只传本次修改的文件，也不得用通配符替代清单。输出路径主体不含后缀。
- schema ID 在同一目标的所有输入中必须唯一，重复定义不合并也不覆盖。生成器按 schema、组、键名排序；仅调整输入文件的传入顺序不改变产物。
- 每个 schema 的公开配置命名为 `pjv_schema_file_<id>`，参数引用函数为 `pjv_param_ref_<id>_<group>_<key>()`，私有参数数组为 `pjv_params_<id>`。符号冲突直接报错。schema ID 不等于逻辑名或快照路径；共享同一逻辑名或快照路径的 schema 不得注册到同一个句柄。

- 参数引用宏命名为 `PJV_PARAM_REF_<SCHEMA>_<GROUP>_<KEY>`，各段统一转为大写。宏直接展开为对应引用函数的调用，不定义额外对象；转大写后重名也报错。业务代码不得重复定义同用途的引用宏。

### C11 布局与注释

- `.h` 和 `.c` 顶部标明文件由生成器产生，并用 `/* ===== Schema: <id> ===== */` 和 `/* Group: <group> */` 分隔。`.h` 声明公开文件配置，按组提供引用函数；`.c` 定义静态参数表，再以 `/* File configuration. */` 单独标出对应的文件配置。
- 每条参数统一使用具名成员初始化。类型、默认值与约束放在同一参数项；数值范围通过具名的 `min` / `max` 初始化，字节默认值和长度就地表达，不在表外散放同名辅助对象。
- 分区注释由生成器统一产生，不是业务说明；每个参数的双语业务说明统一来自 TOML 表头前的注释。不要手改生成文件；参数或说明回到 TOML 改，输出风格在生成器里统一改。

### 生成与验收

操作方法见[检查工具](pjv-toml-check/SKILL.md)和[生成工具](pjv-toml-generate/SKILL.md)。校验失败时先修正输入，不绕过检查。

同步检查只确认生成物匹配输入，不代替 C11 编译验证。
