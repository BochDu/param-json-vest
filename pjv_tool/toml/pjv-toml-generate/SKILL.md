---
name: pjv-toml-generate
description: 将现有 param-json-vest TOML 参数定义生成静态 C 头文件和源文件，并验证生成物同步。只生成 .h 和 .c，不修改 TOML、不转换快照。
---

# 生成 PJV 静态 C 表

1. 阅读 PJV 随附的[参数规则](../PJV_TOML_RULE.md)。按调用方项目的构建或文档确认目标的完整 TOML 输入集和输出路径；无法确认时询问用户。
2. 用 Python 3.11+ 运行本工具的 `scripts/pjv_toml_generate.py`，通过 `--output` 指定不含后缀的输出路径，并传入完整 TOML 文件列表。如需核对上一发布版，按规则传入 `--baseline`。脚本先校验输入，再生成 `.h`、`.c` 并核对同步。
3. 校验失败时报告诊断；说明缺失或过时时，列出参数并向用户索取中英文原文，转入修改流程。不绕过校验，不擅自改 TOML 或手改生成物。按退出码报告产物路径和结果。
