# param-json-vest

可嵌入的 C11 参数库，适合设备配置和小型元数据。库按文件管理 JSON 快照，支持默认值同步、写入校验和同文件原子批写；存储由应用提供，核心库不依赖文件系统。

项目初衷见 [`PROJECT_SCOPE.md`](PROJECT_SCOPE.md)。

## 快速开始

需要 CMake 3.16+ 和 C11 编译器。默认使用随附的 Parson，构建库无需联网或 Python。以下 POSIX 示例在 Linux / WSL 的项目根目录运行：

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

**多线程**：同一 `ctx` 不可并发调用（包括读）。共享句柄时由应用统一加锁；借用字符串如需在解锁后使用或跨线程传递，须在锁内复制。详见[多线程与字符串生命周期](USAGE.md#多线程与字符串生命周期)。

### 日常读写

以 [`machine.def`](examples/params/machine.def) 的整型连接超时为例，类型化接口仍使用 `double`：

```c
const pjv_ref timeout = PJV_KEY(machine, client, connect_timeout_ms);
double timeout_ms;
pjv_status status = pjv_get_number(ctx, timeout, &timeout_ms);
if (status == PJV_OK && timeout_ms > 1500) {
    status = pjv_write_number(ctx, timeout, "runtime", 1500);
}
```

也可直接构造 `pjv_ref`，文件填配置的 `.name`，未设置时填 `.path`。类型在运行时确定时，用 `pjv_get` / `pjv_write`；同文件的多个值用 `pjv_write_batch` 原子提交，参见 [`demo.c`](examples/demo.c)。读取规则、状态码和写入鉴权见 [`USAGE.md`](USAGE.md)。

### 参数清单与整数约束

`.def` 清单同时定义参数表和编译期键引用。调用处用 `PJV_SCHEMA_DECLARE` 包含清单，每份清单只在一个 `.c` 中用 `PJV_SCHEMA_DEFINE` 定义；用法见 [`demo.c`](examples/demo.c) 和 [`pjv_schema.h`](pjv_schema.h)。若运行时才设置 `.path`，请在清单声明稳定的 `.name`。

- 普通数值用 `PJV_ROW_NUMBER`；`PJV_BOUNDS(min, max)` 指定写入值和内置默认值的闭区间，`PJV_NO_BOUNDS` 不限范围。见 [`display.def`](examples/params/display.def)。
- 整数用 `PJV_ROW_INTEGER`，例如 [`machine.def`](examples/params/machine.def) 的 `retry_limit`。手写表用 `PJV_PARAM_INTEGER`；[JSON 清单](tests/fixtures/defaults.json)用 `"type": "number"` 加 `"integer_only": true`。字段仍是 `PJV_NUMBER`：`3` 和 `3.0` 等价，`3.5` 不会被截断为整数。

**升级已有字段**：启用整数约束前，备份快照并检查历史默认值和显式值是否为范围内的整数。不合规时 `pjv_open` 返回 `PJV_FORMAT_ERROR`，不会改写快照；仅更新 `default_id` 不能修复。

## 测试与源码发布

在构建目录用 `ctest --output-on-failure` 运行测试，或用 `-L core`（核心）、`-L tools`（工具）、`-L integration`（集成）筛选。`-DPJV_BUILD_EXAMPLE=ON` 加入 POSIX 示例回归，`-DPJV_BUILD_BENCHMARKS=ON` 加入基准冒烟。默认值生成器的两项测试需要 Python 3.7+，否则跳过。完整选项见 [`CMakeLists.txt`](CMakeLists.txt)。

[`tools/pjv_defaults.py`](tools/pjv_defaults.py) 可从 JSON 清单生成 C 表；[`tools/pjv_parson_port.cmake`](tools/pjv_parson_port.cmake) 用于维护内置 Parson 副本。正常构建库不需要运行这两个工具。

当前按源码发布，通过 `add_subdirectory` 接入，不提供 `find_package` 安装包。发布前从干净源码归档执行 `Release` 回归，启用测试、示例和基准，并验证下游链接；归档保留示例、测试、工具及下方两份许可证，不包含构建产物。

## 许可证

项目自有代码采用 [MIT 许可证](LICENSE)。随附的 Parson 1.5.4 及其适配副本保留上游的 [MIT 许可与版权声明](third_party/parson/LICENSE)。
