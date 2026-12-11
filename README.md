# param-json-vest

可嵌入的 C11 参数库，面向资源有限、参数较少的设备。支持默认值同步、写入校验和同文件原子批写；设备持久化固定使用 BIN，存储由应用提供。

独立主机工具和可选的设备内存接口都支持 JSON ↔ BIN 双向转换。设备默认不编入转换代码。

## 核心设计与功能总览

**按文件组织参数、划分写入权限和批量提交。默认值与显式值分开保存，升级默认配置不覆盖现场设置。**

```text
按文件管理参数：文件 → 参数组 → 参数键
每份快照保存：default_id、默认值、显式值、写入门槛
│
├─ 参数管理
│  ├─ 配置与读取
│  │  ├─ 手写静态参数表，或由 TOML 生成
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
   │  ├─ 下位机固定使用 BIN
   │  ├─ 加载不写盘，快照缺失时用内置默认值
   │  └─ 后端原子替换整份快照，保存成功后生效
   └─ 快照格式转换
      ├─ JSON ↔ BIN：独立主机工具或可选的设备内存接口
      └─ 由应用验证并安装，不是自动加载步骤
```

库负责参数规则和 BIN 快照编解码；应用提供[参数表、写入来源和鉴权策略](docs/USAGE.md#接入配置)，并通过[存储回调](docs/USAGE.md#存储回调与提交)接入文件、Flash 等后端。

`pjv_open` 只加载 BIN。可用[主机工具](#主机端快照转换)或[可选内存接口](docs/USAGE.md#设备端内存接口)将 JSON 转为 BIN，再用目标配置验证结果。

## 代码导航

| 位置 | 职责 |
| --- | --- |
| [`pjv/`](pjv/) | 核心库源码：公开头、参数核心、状态与存储、BIN 编解码和内部头；`.c` / `.h` 直接平铺 |
| [`pjv/convert/`](pjv/convert/) | 可选的双向内存转换、私有 JSON 编解码和适配版 Parson 源码 |
| [`pjv/CMakeLists.txt`](pjv/CMakeLists.txt) | 唯一的构建文件：定义 `pjv::pjv`、编译期功能开关和自定义分配器辅助函数；可独立构建，也可直接 `add_subdirectory(pjv)` |
| [`pjv_tool/snapshot/`](pjv_tool/snapshot/) | 主机快照转换命令 `pjv_convert`（JSON ↔ BIN） |
| [`pjv_tool/toml/`](pjv_tool/toml/) | [TOML 规则](pjv_tool/toml/PJV_TOML_RULE.md)及[检查](pjv_tool/toml/pjv-toml-check/SKILL.md)、[生成](pjv_tool/toml/pjv-toml-generate/SKILL.md)工具 |
| [`examples/`](examples/) | 接入示例、[`examples/storage/`](examples/storage/) 的 POSIX 存储、[`examples/sync/`](examples/sync/) 的 Windows / POSIX 锁适配 |
| [`tests/`](tests/) | 回归测试、性能基准与接入检查 |
| [`docs/`](docs/) | 使用说明与项目边界 |
| [`pjv/parson/`](pjv/parson/) | 平铺的 Parson 上游源码与许可证 |

参数类型、默认值、回调和错误处理见 [`USAGE.md`](docs/USAGE.md)，项目目标与设计边界见 [`PROJECT_SCOPE.md`](docs/PROJECT_SCOPE.md)。

## 快速开始

构建设备库和示例需要 CMake 3.16+ 和 C11 编译器。[`examples/demo.c`](examples/demo.c) 以虚拟空气净化器为例，展示宿主如何使用 PJV 实现 UI 设置、OTA 默认值更新、产线配置与选择性恢复出厂。示例用内存保存两份 BIN 快照，支持关闭后重新打开，不访问磁盘，也不模拟断电持久化。下面的命令在 Windows 或 POSIX 启用原生互斥锁；改成 `-DPJV_ENABLE_LOCKING=OFF` 后，同一个示例无需互斥锁即可运行。

```sh
cmake -S . -B build-example -DPJV_BUILD_EXAMPLE=ON -DPJV_BUILD_TESTS=ON -DPJV_ENABLE_LOCKING=ON
cmake --build build-example --config Release --target pjv_demo
cmake -E chdir build-example ctest -C Release -R "^pjv[.]demo$" -V
```

示例使用 [`settings.toml`](examples/params/settings.toml) 定义现行用户设置，[`factory.toml`](examples/params/factory.toml) 定义独立的受限工厂快照，密钥引用没有默认值。OTA 的旧快照由 C 示例模拟，不另维护一份设置清单。构建直接使用已提交的生成代码，不需要 Python。改动示例参数后，可从仓库根目录用 Python 3.11+ 重新生成：

```sh
python -B pjv_tool/toml/pjv-toml-generate/scripts/pjv_toml_generate.py --output examples/params/demo_params examples/params/factory.toml examples/params/settings.toml
```

`main` 按启动、产线配置、UI 设置、OTA、写入门槛和恢复出厂分段，在各场景直接展示 PJV API 和调用前的宿主判断。写入来源在 `write_sources` 中集中登记，通过枚举索引选择；示例仅在模拟的已认证产线会话中安装工厂文件的鉴权回调，普通会话不会因传入 `factory` 来源名而获得授权。实际接入应先由宿主认证调用者，再为其提供相应权限。

| 场景 | 宿主做什么 | PJV 做什么 |
| --- | --- | --- |
| 产线配置 | 根据已认证角色授权；真实密钥由安全存储保管，BIN 只存非秘密的密钥引用。 | 对受限文件调用鉴权回调，校验引用的字节长度并保存。单凭来源名 `factory` 不能通过鉴权。 |
| UI 设置 | 固定使用 `ui` 来源，检查静音模式与风速的组合规则。 | 校验单值范围，原子提交同文件写入，并按来源等级维护逐键门槛。 |
| OTA | 校验固件并决定何时同步。示例用模拟角色和校验结果，不安装或验证真实固件。 | 检测默认值变化并同步默认层；默认风速由 2 变为 3，用户覆盖及门槛保留。 |
| 恢复出厂 | 要求所有者在设备上确认；声明保留校准键，不对工厂文件执行恢复。 | 清除其余设置的显式值和门槛，恢复到当前默认层；保留校准值及其门槛。重新打开后，UI 可以再次设置风速。 |

在 Windows 或 POSIX 本机构建中，开启 `PJV_BUILD_TESTS` 和 `PJV_ENABLE_LOCKING` 会注册独立的原生并发用例 `pjv.sync_native`，无需启用示例。单独验证并发：

```sh
cmake --build build-example --config Release --target pjv_sync_tests
cmake -E chdir build-example ctest -C Release -R "^pjv[.]sync_native$" --output-on-failure
```

## 接入

在父工程启用 C 语言，将 `pjv/` 整个目录放到应用的 `vendor/pjv`，在定义应用目标 `my_app` 后添加：

```cmake
add_subdirectory(vendor/pjv)
target_link_libraries(my_app PRIVATE pjv::pjv)
```

应用包含 [`pjv.h`](pjv/pjv.h) 即可使用 API。手写或生成的参数表如何接入，见[参数清单](docs/USAGE.md#参数清单)；生成的头文件可供 C 或 C++ 使用。接入步骤：

1. 配置参数表、[存储回调](docs/USAGE.md#存储回调与提交)和写入来源；受限文件还需提供鉴权回调才能显式写入。
2. 调用 `pjv_open` 加载快照。应用可用 `pjv_default_id_changed` 和 `pjv_default_uuid_changed` 分别检查手写标签和实际默认值；需要使用固件内置默认值时，调用 `pjv_sync_defaults`。快照缺失时可直接读取内置默认值。详见[读取与维护](docs/USAGE.md#读取与维护)。
3. 用 `pjv_ref` 指定文件、组和键来读写；用完调用 `pjv_close`。配置及其引用的数据须保持有效且不变，直到关闭句柄。

同一底层快照只允许一个写入者。多线程共享同一实例时，可启用 `PJV_ENABLE_LOCKING`，在 `pjv_config.mutex` 填入应用提供的互斥回调。开关两种模式均链接 `pjv::pjv`、使用同一套 API，设备库不链接平台线程库。详见[多线程与借用数据生命周期](docs/USAGE.md#多线程与借用数据生命周期)及[存储回调与提交](docs/USAGE.md#存储回调与提交)。

### 目录与移植

最小源码接入只需要整个 `pjv/` 目录，把它复制到宿主工程后调用 `add_subdirectory(pjv)` 并链接 `pjv::pjv` 即可；`pjv/CMakeLists.txt` 是其中唯一的构建文件，同时处理功能开关和兼容配置，也可把 `pjv/` 单独作为顶层工程构建。`pjv/` 内直接平铺核心 `.c` / `.h`，可选的转换实现和适配版 Parson 放在 `pjv/convert/`，Parson 上游源码与许可证放在 `pjv/parson/`，项目许可证在 `pjv/LICENSE`。仓库根 `CMakeLists.txt` 只负责本项目的示例、测试和主机工具；接入时不需要 `examples/`、`tests/` 或 `pjv_tool/`。

CMake 目标只向下游传递库头文件搜索路径：核心为 `pjv/`，启用转换时再加 `pjv/convert/`；`#include "pjv.h"` 等包含写法不变。此前从 `include/`、`src/` 或 `include/convert/` 查找头文件的项目，分别改为从 `pjv/` 或 `pjv/convert/` 查找。手动构建时按下表选择源文件：

| 构建范围 | 源文件 | 头文件搜索路径 |
| --- | --- | --- |
| 设备库（互斥开启或关闭） | `pjv/pjv.c`、`pjv/pjv_state.c`、`pjv/pjv_store.c`、`pjv/pjv_codec.c` | `pjv/` |
| Windows / POSIX 示例的互斥适配 | `examples/sync/pjv_sync_native.c` | 再加 `examples/sync/`；POSIX 还需链接平台线程库 |
| 设备库启用双向转换（在默认构建之上增加） | `pjv/convert/pjv_snapshot_convert.c`、`pjv/convert/pjv_codec_json.c`、`pjv/convert/pjv_parson.c` | 再加 `pjv/convert/` |

应用提供存储回调，编译器使用 C11；平台需要时链接数学库，并按工具链启用代码尺寸优化和未引用段裁剪。

### 日常读写

以 [`settings.toml`](examples/params/settings.toml) 的整型风速为例：用生成的访问器获取键引用，数值接口仍使用 `double`。以下演示单键读写；同时更新风速和静音模式时，参照 [`examples/demo.c`](examples/demo.c) 使用批量写入：

```c
const pjv_ref speed = pjv_param_ref_settings_fan_speed();
double current_speed;
pjv_status status = pjv_get_number(ctx, speed, &current_speed);
if (status == PJV_OK && current_speed > 2) {
    status = pjv_write_number(ctx, speed, "ui", 2);
}
```

也可直接构造 `pjv_ref`，文件填配置的 `.name`，未设置时填 `.path`。类型在运行时确定时，用 `pjv_get` / `pjv_write`；同文件的多个值用 `pjv_write_batch` 原子提交。读取规则、状态码和写入鉴权见 [`USAGE.md`](docs/USAGE.md)。

### 编译期配置

设备快照固定使用 BIN。[`pjv/pjv_config.h`](pjv/pjv_config.h) 中的 `PJV_SNAPSHOT_EXTENSION` 固定为 `"bin"`，供应用拼接路径。设备库须满足 [BIN 的平台要求](docs/USAGE.md#快照与边界)。

设备默认不编入 JSON 转换或 Parson。如需双向内存转换，配置 `-DPJV_ENABLE_SNAPSHOT_CONVERSION=ON`。手动构建时，在库与调用方的编译选项中统一设置 `PJV_HOST_CONVERTER=1`。此开关不改变设备存储格式，也不控制主机工具。见[设备端内存接口](docs/USAGE.md#设备端内存接口)。

互斥回调默认关闭。使用 CMake 时设置 `-DPJV_ENABLE_LOCKING=ON` 开启；手动构建时统一设置 `PJV_ENABLE_LOCKING=1`。CMake 中两项功能设置为空时仍会读取配置头、全局 C 编译选项和父工程目录级宏，兼容已有接法。新接入建议选一种配置来源，不要为同一次构建指定冲突的开关值。

设备库默认使用 `malloc()` / `free()`。如需板级分配器，在 `add_subdirectory()` 后为设备库目标单独指定头文件：

```cmake
pjv_use_allocator(pjv "${CMAKE_CURRENT_SOURCE_DIR}/board/pjv_allocator.h")
```

该头文件须同时定义 `PJV_MALLOC` 和 `PJV_FREE`。不用 CMake 时，将 `PJV_ALLOCATOR_HEADER` 定义为带双引号的头文件路径，仅传给设备库的编译单元。不要把它写入共享头文件或全局编译选项。

| CMake 选项 | 默认值 | 作用 |
| --- | --- | --- |
| `PJV_BUILD_TESTS` | 仅主机本机构建且为独立工程时 `ON` | 构建并注册回归测试。作为子项目开启时，父工程还须在顶层调用 `enable_testing()` 或启用 `CTest`。 |
| `PJV_BUILD_EXAMPLE` | `OFF` | 构建 `pjv_demo`；启用互斥时使用 Windows / POSIX 原生锁适配。 |
| `PJV_BUILD_BENCHMARKS` | `OFF` | 构建性能基准。 |
| `PJV_BUILD_CONVERTER` | 仅主机本机构建且为独立工程时 `ON` | 单独构建主机工具 `pjv_convert`；交叉编译时请另开主机构建目录。 |
| `PJV_ENABLE_SNAPSHOT_CONVERSION` | 空（默认不启用） | 控制 `pjv::pjv` 是否包含可选的内存转换和 Parson。 |
| `PJV_ENABLE_LOCKING` | 空（默认不启用） | `ON` 编入可选互斥回调调用，`OFF` 不编入；两者都链接 `pjv::pjv`。 |
| `PJV_MATH_LIBRARY` | MSVC 为空，其他为 `m` | 指定数学库；由 C 运行库提供时可设为空。 |

库不强制优化级别或函数／数据分段，由应用的构建类型和工具链决定。量产参数表按 `(group, key)` 排序可避免分配索引；乱序时使用无递归、无额外堆分配的原地堆排序整理索引。恢复清单有序时单向扫描，不分配匹配缓冲；乱序时用每个已有覆盖项一位的临时位图标记命中的键。两种清单都接受重复键。

批写条目按 `(group, key)` 排序时，无变化不分配临时缓冲，多项变化只暂存变化项。只更新已有覆盖项而不增删记录时，不复制整张覆盖表；否则还需暂存新的覆盖表。乱序批写需要暂存并排序整批条目以检查重复键。BIN 的 CRC32 使用 64 字节只读查找表减少逐位计算。

所有变化仍在原子保存成功后才生效。每次提交都要为 `replace_atomic` 生成完整 BIN 快照，存储后端应在回调内消费缓冲，避免再暂存一份。Flash 可内存映射时，可让 `read_all` 借用映射区并提供 `release_read`，避免把输入再复制到堆上。固件体积、峰值 RAM 和实际提交时延应使用目标工具链和存储后端测量。

### 主机端快照转换

[`pjv_tool/snapshot/pjv_convert.c`](pjv_tool/snapshot/pjv_convert.c) 是独立的 C 命令行工具，与设备端内存转换共用编解码。用主机原生 C 编译器构建一次，之后直接传入完整的 `.json` 或 `.bin` 快照路径。裸 Flash 须先按应用的存储布局导出快照原始字节和准确长度，不包含存储头或分区填充。

```sh
cmake -S . -B build-host -DPJV_BUILD_TESTS=OFF -DPJV_BUILD_CONVERTER=ON
cmake --build build-host --config Release --target pjv_convert
./build-host/pjv_convert "path/to/machine.json"
./build-host/pjv_convert "path/to/machine.bin" "path/to/machine-restored.json"
```

Windows 使用 `pjv_convert.exe`；Visual Studio 等多配置生成器的可执行文件位于 `build-host/Release/`。省略输出路径时，在输入文件旁生成同名的另一种格式。

工具不会覆盖既有文件，也不负责原子安装快照。以命令成功退出为准；安装前，用目标固件的参数表，把验证配置的 `.path` 或 `read_all` 临时指向待安装的 BIN，再调用 `pjv_open`。必须确认回调实际读到了候选快照；文件缺失时可能回退到内置默认值，不能算验证通过。验证不写盘。格式和校验范围见[快照转换](docs/USAGE.md#快照转换)。

## 测试与源码发布

| 目录 | 覆盖范围 | 入口 |
| --- | --- | --- |
| [`tests/core/`](tests/core/) | 库行为、参数校验、快照与可移植性 | `ctest -L core` |
| [`tests/integration/`](tests/integration/) | 下游接入、互斥、存储、快照转换和示例 | `ctest -L integration` |
| [`tests/tools/`](tests/tools/) | TOML 校验、静态表生成和产物同步 | `python -B tests/tools/test_codegen.py` |
| [`tests/benchmarks/`](tests/benchmarks/) | 性能基准与可选冒烟检查 | `pjv_bench`；冒烟用例由 CTest 执行 |

### 主机回归

在仓库根目录，用主机 C11 编译器构建并运行。以下命令同时启用示例、主机快照转换器和互斥；CTest 用例注册在 [`tests/CMakeLists.txt`](tests/CMakeLists.txt)，POSIX 存储用例只在 UNIX 上运行。

```sh
cmake -S . -B build-check -DCMAKE_BUILD_TYPE=Release -DPJV_BUILD_TESTS=ON -DPJV_BUILD_EXAMPLE=ON -DPJV_BUILD_CONVERTER=ON -DPJV_ENABLE_LOCKING=ON
cmake --build build-check --config Release
(cd build-check && ctest -C Release --output-on-failure)
```

`pjv.downstream.off` 和 `pjv.downstream.on` 验证**整仓作为子项目**的接入：父工程只链接 `pjv::pjv`，检查不会引入主机工具，并运行内存后端的保存和重开流程。有 C++ 编译器时还检查 C++17 调用和链接；要把这项检查设为必跑，可配置 `-DPJV_TEST_REQUIRE_CXX=ON`。

### 工具与性能测试

TOML 生成器回归独立于 CTest。用 Python 3.11 或更新版本从仓库根目录运行，不需要第三方包，也不会给 C 库构建引入 Python 依赖：

```sh
python -B tests/tools/test_codegen.py
```

要在 CTest 中运行基准冒烟用例，配置时同时开启 `PJV_BUILD_TESTS` 和 `PJV_BUILD_BENCHMARKS`，构建后以 `-R '^pjv[.]benchmark(_commit)?_smoke$'` 筛选。独立运行基准见[性能基准](docs/USAGE.md#运行性能基准)。

### 源码发布

当前按源码发布，通过 `add_subdirectory` 接入，不提供 `find_package` 安装包。发布前从干净的源码归档重跑主机回归和工具测试，并用独立父工程验证仅复制 `pjv/` 的最小接入。归档保留示例、测试和工具，不包含构建产物。适配版 Parson 随 `pjv/convert/` 发布，构建不依赖生成器；上游源码与许可证保留在 `pjv/parson/`。

## 许可证

项目自有代码采用 [MIT 许可证](pjv/LICENSE)。随附的 Parson 1.5.4 及其适配副本保留上游的 [MIT 许可与版权声明](pjv/parson/LICENSE)。
