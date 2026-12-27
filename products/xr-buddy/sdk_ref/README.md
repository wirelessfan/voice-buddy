# XR872 SDK 参考资料包（供 Gemini 编码上下文使用）

本目录把 `xr872-vb` 供应商 SDK 的链接脚本、镜像布局、关键配置，以及 `voice-buddy` QEMU 固件的 ELF / 链接 map 集中成只读参考，方便 Gemini 在 `voice-buddy` 工程中做内存预算、段放置与平台移植决策。

**来源与版本**

- SDK 镜像：`https://gitee.com/matrix_python/xr872-vb.git`，导入 revision `16624d54180928ce0cad083345273caee232ece3`
- 上游：`https://gitee.com/wukongyishuihan/xradio-skylark-sdk.git`
- 芯片/时钟：`xr872`，HOSC `24 MHz`
- ELF/map：`products/xr-buddy/qemu/fw/gcc/vb_qemu.axf` / `vb_qemu.map`（2026-12-27 构建，GCC 10.3.1 xpack）

## 建议阅读顺序

1. `docs/00_SDK_RESOURCE_SUMMARY.md` — SRAM / PSRAM / NOR Flash 总览与依据（先读）
2. `docs/01_FLASH_LAYOUT.md` — 2 MB 与 1 MB 镜像分区表
3. `docs/02_LINKER_SECTIONS.md` — 链接脚本、段归属、堆/栈/cache 约束
4. `memmap/MEMORY_MAP.md` — QEMU 固件 ELF 段与运行时内存水位
5. `docs/03_BUILD_TOOLCHAIN.md` — 工具链与构建顺序、验证边界

> 大文件：`elf/vb_qemu.axf`（1.18 MB，含 DWARF 调试信息）、`memmap/vb_qemu.map`（1.9 MB，完整 GNU ld map）。优先看压缩摘要 `memmap/MEMORY_MAP.md`，需要具体符号地址再查原始 map。

## 文件清单

| 路径 | 来源（`xr872-vb` 除非注明） |
|---|---|
| `linker_scripts/appos.ld` | `project/linker_script/gcc/appos.ld`，默认 app 链接脚本 |
| `linker_scripts/appos_speech.ld` | `project/example/speech/gcc/appos.ld`，speech 2 MB + XIP + PSRAM 变体 |
| `linker_scripts/appos_wlan_etf.ld` | `project/test/wlan_etf/gcc/appos.ld`，ETF 产测变体 |
| `linker_scripts/bootloader.ld` | `project/linker_script/gcc/bootloader.ld` |
| `linker_scripts/rom_symbol.ld` | `lib/xradio_v2/rom_symbol.ld`，ROM 符号定义 |
| `linker_scripts/rom_symbol_qemu.ld` | `products/xr-buddy/qemu/fw/gcc/rom_symbol.ld`，预生成副本 |
| `linker_scripts/project_qemu.ld` | `products/xr-buddy/qemu/fw/gcc/.project.ld`，QEMU 纯 SRAM 链接脚本 |
| `image_cfg/image_speech_2mb.cfg` | `project/example/speech/image/xr872/image.cfg`，2 MB 镜像布局 |
| `image_cfg/image_default_1mb.cfg` | `project/image_cfg/image.cfg`，1 MB 默认布局 |
| `config/config.mk` / `chip.mk` / `gcc.mk` | SDK 根目录同名文件 |
| `config/localconfig_speech.mk` | `project/example/speech/gcc/localconfig.mk` |
| `elf/vb_qemu.axf` | `products/xr-buddy/qemu/fw/gcc/vb_qemu.axf`，ELF32 ARM QEMU 固件 |
| `memmap/vb_qemu.map` | `products/xr-buddy/qemu/fw/gcc/vb_qemu.map`，完整链接 map |
| `memmap/MEMORY_MAP.md` | 从 ELF header + map 提取的地址/段/水位摘要 |

## 边界说明

- `vb_qemu.axf` 是 **QEMU 回归固件**：只链接到片内 SRAM，`FLASH LENGTH = 0K`，无 XIP / PSRAM 段；不是真板 2 MB Flash 量产固件。
- `appos.ld` 的 `FLASH LENGTH = 16M` 只是 XIP 地址映射窗口，实际 NOR Flash 容量由 `image.cfg` 决定（speech 为 2 MB）。
- 本目录是参考快照；修改链接脚本或内存预算时应改真实构建工程，再同步快照。
