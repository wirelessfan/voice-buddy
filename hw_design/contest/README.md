# 参赛产物目录

每个参赛 AI 在 `contest/` 下使用独立子目录，命名与 `workflow/05_contest_prompt.md` 中的 `<AGENT_NAME>` 一致：

```
contest/<agent_name>/
├── design/        # 完整 .eprj3 工程（不直接编辑磁盘源文件，通过 CLI/API 操作）
├── output/        # 交付 ZIP（解压重开验证通过）
├── work/          # 设计表、BOM、网表、脚本、检查记录 checks.md
├── report.md      # 设计说明与待验证项
└── manifest.json  # 模型、skill、耗时、成本与日志路径
```

禁止跨目录读写或参考其他 AI 的目录；评审细则见 `../workflow/04_contest_rules.md`。
