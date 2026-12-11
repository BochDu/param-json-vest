# JSON 库的选择

PJV 选用 [yyjson 0.13.0](../yyjson/) 作为 JSON ↔ BIN 快照转换的内部依赖，源码随仓库分发，采用 [MIT 许可证](../yyjson/LICENSE)。它只用于主机工具和可选的设备端转换。**设备只读写 BIN 时，不需要移植 yyjson。**

## 为什么选择 yyjson

- **精确校验数值。** yyjson 可以保留数字原文，让 PJV 在转成浮点数之前精确判断格式版本和门槛是否为合法整数，避免舍入掩盖非法值。
- **识别重复键。** yyjson 允许遍历对象的所有成员，PJV 可以在键名解码后检查重复，连写法不同但转义后相同的键也会拒绝。
- **复用板级分配器。** yyjson 支持自定义分配回调。PJV 的[适配层](../pjv/convert/pjv_yyjson.c)复用已有的分配和释放接口，板级不必另外实现 `realloc`。
- **便于移植。** 只需一个源文件和一个头文件，不用联网下载，也不用预装依赖。

## 如何移植 yyjson

### CMake：默认目录

1. 将 `pjv/` 和 `yyjson/` 放在同一级，保留 `yyjson.c`、`yyjson.h` 和 `LICENSE`。例如 `vendor/pjv/` 与 `vendor/yyjson/`。
2. 在父工程调用 `add_subdirectory(vendor/pjv)`，将应用链接到 `pjv::pjv`。
3. 配置时传入 `-DPJV_ENABLE_SNAPSHOT_CONVERSION=ON`。应用包含 `pjv_snapshot_convert.h` 即可，不需要包含 `yyjson.h`。

### CMake：目录不在同一级

在移植副本的 [`pjv/CMakeLists.txt`](../pjv/CMakeLists.txt) 中找到 `if(pjv_device_conversion)`，修改两处：

| 位置 | 改成 |
| --- | --- |
| `target_sources` | `yyjson.c` 的实际路径 |
| `target_include_directories` | `yyjson.h` 所在目录，保持 `PRIVATE` |

如果移植的是整仓，并且还要构建主机工具或启用转换的测试，同样修改[仓库根 `CMakeLists.txt`](../CMakeLists.txt) 中 `pjv_add_snapshot_conversion` 的这两处。

### 手工构建

在核心库源文件之外，加入以下文件：

```text
pjv/convert/pjv_snapshot_convert.c
pjv/convert/pjv_codec_json.c
pjv/convert/pjv_yyjson.c
yyjson/yyjson.c
```

库和调用方都定义 `PJV_HOST_CONVERTER=1`，并将 `pjv/convert/` 加入头文件搜索路径。`yyjson/` 只加入库的编译头文件路径，不对应用公开。
