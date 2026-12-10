---
name: pjv-toml-generate
description: 将现有 param-json-vest TOML 参数定义生成静态 C 头文件和源文件，并验证生成物同步。只生成 .h 和 .c，不修改 TOML、不转换快照。
---

# 生成 PJV 静态 C 表

1. 在仓库根目录阅读 `docs/PJV_TOML_RULE.md`，从构建或项目文档确认完整输入集和输出路径；无法确认时询问用户。
2. 用 Python 3.11+ 运行 `pjv_tool/toml/pjv-toml-generate/scripts/pjv_toml_generate.py`，传入 `--output`、不含后缀的输出路径和完整 TOML 文件列表。脚本先校验输入，再生成 `.h`、`.c` 并核对同步。使用生成头文件中的 `PJV_PARAM_REF_<SCHEMA>_<GROUP>_<KEY>` 引用宏，不在业务代码重复定义。
3. 校验失败时报告诊断；说明缺失或过时时，列出参数并向用户索取中英文原文，转入修改流程。不绕过校验，不擅自改 TOML 或手改生成物。按退出码报告产物路径和结果。
