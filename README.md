# param-json-vest

可嵌入的 C11 参数库，适合设备配置和小型元数据。库按文件管理 JSON 或二进制快照，支持默认值同步、写入校验和同文件原子批写；存储由应用提供，核心库不依赖文件系统。

## 核心设计与功能总览

**按文件组织参数、划分写入权限和批量提交。默认值与显式值分开保存，升级默认配置不覆盖现场设置。**

```text
按文件管理参数：文件 → 参数组 → 参数键
每份快照保存：default_id、默认值、显式值、写入门槛
│
├─ 参数管理
│  ├─ 配置与读取
│  │  ├─ 手写参数表或 .def 清单
│  │  ├─ 布尔、数值（可约束为整数）、字符串、固定长度字节
│  │  └─ 有显式值就读显式值，否则读当前默认值
│  └─ 写入与维护
│     ├─ 单项写入或同文件批写
│     ├─ 检查来源等级、受限文件鉴权和参数约束
│     ├─ 分别检测默认值标识和内容变化，由应用决定是否同步
│     └─ 同步默认值、恢复参数、重置门槛
│
└─ 快照管理
   ├─ 日常加载与保存
   │  ├─ BIN（默认）或 JSON，构建时二选一
   │  ├─ 加载不写盘，快照缺失时用内置默认值
   │  └─ 后端原子替换整份快照，保存成功后生效
   └─ 可选格式转换
      ├─ JSON ↔ BIN：主机 CLI 或设备内存 API
      └─ 由应用验证并切换，不是自动加载步骤
```

库负责参数规则和快照编解码；应用提供[参数表、写入来源和鉴权策略](USAGE.md#接入配置)，并通过[存储回调](USAGE.md#存储回调与提交)接入文件、Flash 等后端。`pjv_open` 只读取构建时选定的格式，不自动识别或迁移。需要切换格式时，由应用在日常打开前使用[主机工具](#主机端迁移快照)或[设备内存接口](#设备端转换快照)，并用目标配置验证结果。

## 代码导航

| 位置 | 职责 |
| --- | --- |
| [`include/`](include/) | [`pjv.h`](include/pjv.h) 是参数与存储接口；[`pjv_schema.h`](include/pjv_schema.h) 提供配置宏；[`pjv_snapshot_convert.h`](include/pjv_snapshot_convert.h) 是可选的内存转换接口 |
| [`src/pjv.c`](src/pjv.c)、[`src/pjv_state.c`](src/pjv_state.c)、[`src/pjv_store.c`](src/pjv_store.c) | 请求校验与鉴权、参数状态及默认值层、快照加载与提交 |
| [`src/pjv_codec_bin.c`](src/pjv_codec_bin.c)、[`src/pjv_codec_json.c`](src/pjv_codec_json.c)、[`src/pjv_snapshot_convert.c`](src/pjv_snapshot_convert.c) | BIN/JSON 编解码与共用的内存转换入口 |
| [`examples/`](examples/)、[`tools/`](tools/) | POSIX 接入示例与主机转换工具 |
| [`tests/`](tests/)、[`third_party/`](third_party/) | 回归测试、性能基准与随附的 Parson |

参数类型、默认值、回调和错误处理见 [`USAGE.md`](USAGE.md)，项目目标与设计边界见 [`PROJECT_SCOPE.md`](PROJECT_SCOPE.md)。

## 快速开始

需要 CMake 3.16+ 和 C11 编译器。JSON 构建使用随附的 Parson，无需联网。以下 POSIX 示例在 Linux / WSL 的项目根目录运行：

```sh
cmake -S . -B build -DPJV_BUILD_EXAMPLE=ON -DPJV_BUILD_TESTS=ON
cmake --build build
mkdir -p build/device-run
./build/pjv_demo build/device-run boot
./build/pjv_demo build/device-run run
(cd build && ctest --output-on-failure)
```

**Demo 的启动策略（不是库的默认行为）：** `boot` 按文件检查快照。没有快照就创建；已有快照时打印新旧内容 UUID，并在 `default_id` 或默认值内容任一变化时同步该文件。两者都没变则不写盘。`sync` 是 `boot` 的别名，不需要另执行一次。

`run`、`factory` 和 `private` 都会先执行上述启动检查，再分别演示日常读写或受限文件的模拟会话鉴权。`run` 还会展示 [`display.def`](examples/params/display.def) 中的固定长度参数：单独读写 8 字节面板 ID、拒绝 7 字节写入，以及批量写入 16 字节配置 ID 和 45 字节校正表。字节值用 `0xNN` 初始化，通过 `pjv_bytes` 读写，输出显示长度和带 `0x` 前缀的十六进制内容。非 POSIX 环境请保持 `PJV_BUILD_EXAMPLE=OFF`。

## 接入

将库放在应用的 `vendor/param-json-vest` 目录，在定义应用目标 `my_app` 后添加：

```cmake
add_subdirectory(vendor/param-json-vest)
target_link_libraries(my_app PRIVATE pjv::pjv)
```

应用包含 [`pjv.h`](include/pjv.h) 即可使用 API；如需手写参数表的辅助宏或 `.def` 清单，再使用 [`pjv_schema.h`](include/pjv_schema.h)。接入步骤：

1. 配置参数表、[存储回调](USAGE.md#存储回调与提交)和写入来源；受限文件还需提供鉴权回调才能显式写入。
2. 调用 `pjv_open` 加载快照。应用可用 `pjv_default_id_changed` 和 `pjv_default_uuid_changed` 分别检查手写标签和实际默认值；确认采用新版默认值时，再调用 `pjv_sync_defaults`。快照缺失时可直接读取内置默认值。详见[读取与维护](USAGE.md#读取与维护)。
3. 用 `pjv_ref` 指定文件、组和键来读写；用完调用 `pjv_close`。配置及其引用的数据须保持有效且不变，直到关闭句柄。

同一底层快照只允许一个写入者；多个线程共享一个句柄时还需要外部锁。详见[存储回调与提交](USAGE.md#存储回调与提交)及[多线程与字符串生命周期](USAGE.md#多线程与字符串生命周期)。

### 不使用 CMake 的移植

- 将 `include/` 加入应用和库的头文件搜索路径，将 `src/` 加入库的私有头文件搜索路径。核心库始终编译 `src/pjv.c`、`src/pjv_state.c`、`src/pjv_store.c`。
- 默认 BIN 构建再编译 `src/pjv_codec_bin.c`，不编译 JSON 或 Parson，无需定义格式宏。
- 如需 JSON，库和应用均定义 `PJV_BINARY_SNAPSHOT=0`，改为编译 `src/pjv_codec_json.c` 和 `third_party/parson_pjv/pjv_parson.c`，并为库添加 `third_party/parson_pjv/` 头文件搜索路径。
- 应用提供存储回调；`examples/`、`tools/` 和 `tests/` 不属于设备构建。编译器使用 C11，平台需要单独链接数学库时加上对应库（例如 `-lm`）。

### 日常读写

以 [`machine.def`](examples/params/machine.def) 的整型连接超时为例。先[声明参数清单](USAGE.md#参数清单)，再通过 `PJV_KEY` 引用键；类型化接口仍使用 `double`：

```c
const pjv_ref timeout = PJV_KEY(machine, client, connect_timeout_ms);
double timeout_ms;
pjv_status status = pjv_get_number(ctx, timeout, &timeout_ms);
if (status == PJV_OK && timeout_ms > 1500) {
    status = pjv_write_number(ctx, timeout, "runtime", 1500);
}
```

也可直接构造 `pjv_ref`，文件填配置的 `.name`，未设置时填 `.path`。类型在运行时确定时，用 `pjv_get` / `pjv_write`；同文件的多个值用 `pjv_write_batch` 原子提交，参见 [`demo.c`](examples/demo.c)。读取规则、状态码和写入鉴权见 [`USAGE.md`](USAGE.md)。

### 构建选项与快照格式

| CMake 选项 | 默认值 | 作用 |
| --- | --- | --- |
| `PJV_BINARY_SNAPSHOT` | `ON` | 决定 `pjv::pjv` 日常读写格式：`ON` 为 BIN，`OFF` 为 JSON。 |
| `PJV_ENABLE_SNAPSHOT_CONVERT` | `OFF` | 给 `pjv::pjv` 加入内存转换接口并编译两套编解码器；不改变日常格式。关闭时只编入日常格式需要的编解码器。 |
| `PJV_BUILD_CONVERTER` | `OFF` | 构建独立的 `pjv_convert` 主机工具，不改变 `pjv::pjv` 的组成。 |
| `PJV_BUILD_TESTS` | 独立构建 `ON`，作为子项目 `OFF` | 构建并注册回归测试。 |
| `PJV_BUILD_EXAMPLE` / `PJV_BUILD_BENCHMARKS` | `OFF` | 分别构建 POSIX 示例和性能基准；示例仅用于 UNIX 环境。 |
| `PJV_REQUIRE_RELEASE_READ` / `PJV_ALLOCATOR_HEADER` | `OFF` / 空 | 分别要求显式提供读缓冲区释放回调、为库指定定义 `PJV_MALLOC` 和 `PJV_FREE` 的头文件。 |
| `PJV_MATH_LIBRARY` | MSVC 为空，其他为 `m` | 指定需要链接的数学库；由 C 运行库提供时可设为空。 |

`PJV_SNAPSHOT_EXTENSION` 跟随日常格式，示例用它选择后缀；库不更改应用传入的路径。已有构建目录保留 CMake 缓存值，切换格式时应显式设置 `PJV_BINARY_SNAPSHOT`。库不会自动探测、转换或迁移已有快照。即使日常格式为 JSON，只要构建的目标包含 BIN 编解码器，就要满足 [BIN 的平台要求](USAGE.md#快照与边界)。

### 主机端迁移快照

`pjv_convert` 在主机上运行，可双向转换 JSON 和 BIN。输入是**一份完整的参数快照**：文件存储直接复制快照文件；裸 Flash 按应用的存储布局导出当前有效快照的原始字节和准确长度，不包含存储头或分区填充。固件镜像和整块 Flash 转储不能直接作为输入。

两种格式不能互读，改后缀不能转换。切换前先备份原快照，输出路径必须不存在。下面是单配置生成器的命令；Windows 可执行文件名为 `pjv_convert.exe`，多配置生成器在构建命令中加 `--config Release`，再从 `Release` 子目录运行。

```sh
cmake -S . -B build-host -DPJV_BUILD_CONVERTER=ON
cmake --build build-host --target pjv_convert
./build-host/pjv_convert json-to-bin machine.json machine.bin
./build-host/pjv_convert bin-to-json machine.bin machine-restored.json
```

工具不会覆盖既有文件，与设备端共用转换实现。以命令成功退出为准，不要仅凭输出文件存在判断转换完成；工具不负责原子安装快照。切换前，在目标固件的参数表和日常格式配置下调用 `pjv_open` 验证转换后的快照；该操作不写盘。

### 设备端转换快照

在设备库的 CMake 配置中启用 `-DPJV_ENABLE_SNAPSHOT_CONVERT=ON`，链接 `pjv::pjv` 并包含 [`pjv_snapshot_convert.h`](include/pjv_snapshot_convert.h)。手工构建则在三个公共实现单元之外编译 `src/pjv_snapshot_convert.c`、两套 codec 和定制 Parson，只编译各一份；添加与 JSON 构建相同的私有头文件路径。`PJV_BINARY_SNAPSHOT` 仍只决定日常读写格式。

```c
char *output;
size_t output_size;
pjv_status status = pjv_snapshot_convert(PJV_SNAPSHOT_BIN, PJV_SNAPSHOT_JSON,
                                         input, input_size, &output, &output_size);
```

反向转换时对调格式参数。只有返回 `PJV_OK` 才使用 `output` 和 `output_size`，用完调用 `pjv_snapshot_convert_free(output)`；失败时不要使用未初始化的输出。接口在内存中解码和编码，不读写 Flash、不切换路径，也不参与启动或 OTA 编排。启用前请在目标设备上测量固件体积和转换峰值内存。输入输出契约、校验范围和错误处理见[快照转换](USAGE.md#快照转换)。

## 测试与源码发布

测试统一在 [`tests/CMakeLists.txt`](tests/CMakeLists.txt) 注册：[`core/`](tests/core/) 检查库行为、可移植性和参数清单；[`integration/`](tests/integration/) 检查示例、POSIX 存储和快照转换；[`tools/`](tests/tools/) 检查 Parson 生成结果；[`benchmarks/`](tests/benchmarks/) 放性能基准。

在构建目录用 `ctest --output-on-failure` 运行测试，或用 `-L core`（核心）、`-L tools`（工具）、`-L integration`（集成）筛选。发布回归应交叉验证 BIN/JSON 日常格式与内存转换开/关四组，分别使用独立构建目录。例如，单配置生成器的 BIN／内存转换开启组：

```sh
cmake -S . -B build-check-bin-on -DCMAKE_BUILD_TYPE=Release -DPJV_BUILD_TESTS=ON -DPJV_BUILD_CONVERTER=ON -DPJV_BINARY_SNAPSHOT=ON -DPJV_ENABLE_SNAPSHOT_CONVERT=ON
cmake --build build-check-bin-on
(cd build-check-bin-on && ctest --output-on-failure)
```

其余三组分别替换两个格式相关开关，保留 `PJV_BUILD_CONVERTER=ON` 以覆盖 CLI 集成测试。内存 API 在转换开启组测试；CLI 测试不能替代它。多配置生成器在构建时加 `--config Release`，运行测试时加 `-C Release`。

[`third_party/parson_pjv/pjv_parson_port.cmake`](third_party/parson_pjv/pjv_parson_port.cmake) 从固定版本的上游源码重新生成定制 Parson，`pjv.parson_port` 测试验证生成结果与仓库中的副本一致。正常构建直接使用该副本，不运行维护脚本。

当前按源码发布，通过 `add_subdirectory` 接入，不提供 `find_package` 安装包。发布前从干净源码归档验证上述矩阵及下游链接；在 UNIX 环境另开启 `PJV_BUILD_EXAMPLE` 验证示例和 POSIX 存储，可开启 `PJV_BUILD_BENCHMARKS` 运行基准冒烟测试。归档保留示例、测试、工具及下方两份许可证，不包含构建产物。

## 许可证

项目自有代码采用 [MIT 许可证](LICENSE)。随附的 Parson 1.5.4 及其适配副本保留上游的 [MIT 许可与版权声明](third_party/parson/LICENSE)。
