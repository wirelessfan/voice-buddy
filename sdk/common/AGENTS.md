# sdk/common — 公共框架维护规则

- 本目录属于 `sdk/` 设备无关层，遵守根 `AGENTS.md`、`sdk/AGENTS.md` 与 `products/skills/voice-buddy-c-style/SKILL.md`。
- **禁止**引入芯片 SDK 头文件、`#ifdef CONFIG_*` 平台分支、板级引脚宏或平台错误码。
- 双平台共性调研与接口决策见 `README.md`；BK7258 侧映射见 `products/bk-buddy/AGENTS.md`。
- 新增模块遵循 `include/vb_<module>.h` + `vb_<module>_ops_t` + 实例 `ctx` 注入；头文件必须写清所有权、线程上下文与失败语义。
- 本模块只允许 `vb_platform.c` 与 `vb_log.c` 各持有一个生命周期覆盖全固件的单例，新增全局/静态变量须说明理由。
- 任何改动必须通过 `make -C sdk/common test`；新增能力位时同步更新 `vb_types.h`、`vb_platform.c` 与 `README.md`。
