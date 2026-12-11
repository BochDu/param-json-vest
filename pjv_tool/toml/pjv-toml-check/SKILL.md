---
name: pjv-toml-check
description: 只读检查 param-json-vest 的 TOML 参数语法、字段和约束，或核对静态 C 生成物是否同步。不用于修改 TOML 或重新生成。
---

# 检查 PJV TOML 与生成物

1. 阅读 PJV 随附的[参数规则](../PJV_TOML_RULE.md)。按调用方项目的构建或文档确认目标的完整 TOML 输入集和输出路径；无法确认时询问用户。
2. 用 Python 3.11+ 运行本工具的 `scripts/pjv_toml_check.py`，通过 `--output` 指定不含后缀的输出路径，并传入完整 TOML 文件列表。需要核对生成物时加 `--sync`；发布检查按规则通过 `--baseline` 提供上一发布版清单。
3. 按脚本退出码和诊断报告结果。双语检查只验证格式，不验证语义。列出说明缺失或过时的参数，请用户提供中英文原文。不改文件、不自动修复。
