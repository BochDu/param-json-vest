---
name: pjv-toml-check
description: 只读检查 param-json-vest 的 TOML 参数语法、字段和约束，或核对静态 C 生成物是否同步。不用于修改 TOML 或重新生成。
---

# 检查 PJV TOML 与生成物

1. 在仓库根目录阅读 `docs/PJV_TOML_RULE.md`，从构建或项目文档确认完整输入集和输出路径；无法确认时询问用户。
2. 用 Python 3.11+ 运行 `pjv_tool/toml/pjv-toml-check/scripts/pjv_toml_check.py`，传入 `--output`、不含后缀的输出路径和完整 TOML 文件列表。需要核对生成物时加 `--sync`。
3. 按脚本退出码和诊断报告结果。双语检查只验证格式，不验证语义。列出说明缺失或过时的参数，请用户提供中英文原文。不改文件、不自动修复。
