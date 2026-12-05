# param-json-vest

可嵌入的 C11 参数库，适合设备配置和小型元数据。库按文件管理 JSON 或二进制快照，支持默认值同步、写入校验和同文件原子批写；存储由应用提供，核心库不依赖文件系统。

## 代码导航

| 位置 | 职责 |
| --- | --- |
| [`pjv.h`](pjv.h)、[`pjv.c`](pjv.c)、[`pjv_schema.h`](pjv_schema.h) | 公开接口、参数操作和 `.def` 清单支持 |
| [`internal/`](internal/) | 参数状态、存储提交与 JSON/BIN 编解码 |
| [`examples/`](examples/)、[`tools/`](tools/) | POSIX 接入示例与主机快照转换工具 |
| [`tests/`](tests/)、[`third_party/`](third_party/) | 回归测试与内置 Parson |

API 约定见 [`USAGE.md`](USAGE.md)，项目边界见 [`PROJECT_SCOPE.md`](PROJECT_SCOPE.md)。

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

首次 `boot` 生成五份快照；默认值及其标识一致时，再次 `boot` 不写盘。`run` 演示日常读写，`factory` 和 `private` 演示受限文件的模拟会话鉴权。非 POSIX 环境请保持 `PJV_BUILD_EXAMPLE=OFF`。

## 接入

将库放在应用的 `vendor/param-json-vest` 目录，在定义应用目标 `my_app` 后添加：

```cmake
add_subdirectory(vendor/param-json-vest)
target_link_libraries(my_app PRIVATE pjv::pjv)
```

应用包含 [`pjv.h`](pjv.h) 即可使用 API；如需手写参数表的辅助宏或 `.def` 清单，再使用 [`pjv_schema.h`](pjv_schema.h)。接入步骤：

1. 配置参数表、存储回调和写入来源；受限文件还需提供鉴权回调才能显式写入。
2. 调用 `pjv_open` 加载快照；需要生成快照或启用新默认值时，对各文件调用 `pjv_sync_defaults`。增删参数或修改默认值时更新对应的 `default_id`。
3. 用 `pjv_ref` 指定文件、组和键来读写；用完调用 `pjv_close`。配置及其引用的数据须保持有效且不变，直到关闭句柄。

共享句柄前请阅读[多线程与字符串生命周期](USAGE.md#多线程与字符串生命周期)。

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

### 快照格式

默认快照是 JSON 文本。设备构建设置 `-DPJV_BINARY_SNAPSHOT=ON` 后，核心库只编译二进制编解码，不编译 JSON 编解码或内置 Parson。`PJV_SNAPSHOT_EXTENSION` 在二进制构建中为 `"bin"`，在 JSON 构建中为 `"json"`；示例用它生成文件名，库不更改应用传入的路径。

### 主机端迁移快照

`pjv_convert` 在主机上运行，可双向转换 JSON 和 BIN。输入是**一份完整的参数快照**：文件存储直接复制快照文件；裸 Flash 按应用的存储布局导出当前有效快照的原始字节和准确长度，不包含存储头或分区填充。固件镜像和整块 Flash 转储不能直接作为输入。

两种格式不能互读，改后缀不能转换。切换前先备份原快照，输出路径必须不存在。下面是单配置生成器的命令；Windows 可执行文件名为 `pjv_convert.exe`，多配置生成器在构建命令中加 `--config Release`，再从 `Release` 子目录运行。

```sh
cmake -S . -B build-host -DPJV_BUILD_CONVERTER=ON
cmake --build build-host --target pjv_convert
./build-host/pjv_convert json-to-bin machine.json machine.bin
./build-host/pjv_convert bin-to-json machine.bin machine-restored.json
```

工具保留 `default_id`、默认值、显式值和写入门槛，包括没有显式值的门槛记录。它不会覆盖既有文件，也不按设备参数表校验。这是备份和迁移工具，不是参数编辑接口；应用写入参数仍应使用 `pjv_write_batch`，遵循参数校验与鉴权规则。

## 测试与源码发布

测试统一在 [`tests/CMakeLists.txt`](tests/CMakeLists.txt) 注册：[`core/`](tests/core/) 检查库行为、可移植性和参数清单；[`integration/`](tests/integration/) 检查示例、POSIX 存储和快照转换；[`tools/`](tests/tools/) 检查 Parson 生成结果；[`benchmarks/`](tests/benchmarks/) 放性能基准。

在构建目录用 `ctest --output-on-failure` 运行测试，或用 `-L core`（核心）、`-L tools`（工具）、`-L integration`（集成）筛选。独立构建默认开启测试，作为子项目时默认关闭。启用测试后，构建 POSIX 示例、基准或转换器会一并注册对应的回归测试。完整选项见 [`CMakeLists.txt`](CMakeLists.txt)。

[`third_party/parson_pjv/pjv_parson_port.cmake`](third_party/parson_pjv/pjv_parson_port.cmake) 从固定版本的上游源码重新生成定制 Parson，`pjv.parson_port` 测试验证生成结果与仓库中的副本一致。正常构建直接使用该副本，不运行维护脚本。

当前按源码发布，通过 `add_subdirectory` 接入，不提供 `find_package` 安装包。发布前从干净源码归档执行 `Release` 回归，启用测试、示例和基准，并验证下游链接；归档保留示例、测试、工具及下方两份许可证，不包含构建产物。

## 许可证

项目自有代码采用 [MIT 许可证](LICENSE)。随附的 Parson 1.5.4 及其适配副本保留上游的 [MIT 许可与版权声明](third_party/parson/LICENSE)。
