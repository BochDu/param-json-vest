---
name: pjv-toml-edit
description: 按用户指示新增、删除或修改 param-json-vest 的 TOML 参数，再用专用脚本校验并更新静态 C 表。仅在用户要求改 TOML 时使用；不处理快照。
---

# 修改 PJV TOML

1. 在仓库根目录阅读 `docs/PJV_TOML_RULE.md` 和目标 TOML，从构建或项目文档确认完整输入集及输出路径；无法确认时询问用户。
2. 只编辑用户指定的参数。每个参数用独立表头，按 schema ID、组名、键名升序，同组连续，移动时连同双语说明一起移动。新增参数、说明缺失或过时时，先向用户索取中英文原文；不代写、不擅自翻译、不填占位说明。
3. 用 Python 3.11+ 运行 `pjv_tool/toml/pjv-toml-edit/scripts/pjv_toml_edit.py`，传入 `--output`、不含后缀的输出路径和完整 TOML 文件列表。脚本校验、生成并核对同步；只改 TOML 时加 `--toml-only`，不访问生成物。
4. 不手改生成物，不绕过校验。参数变更影响应用行为时运行对应测试。报告修改的 TOML、产物是否更新及验证结果。
