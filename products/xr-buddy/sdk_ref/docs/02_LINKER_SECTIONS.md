# 链接脚本与段放置要点

相关文件：`linker_scripts/appos.ld`（默认）、`appos_speech.ld`（2 MB speech 变体）、`appos_wlan_etf.ld`、`bootloader.ld`、`rom_symbol.ld`、`project_qemu.ld`。

## 内存区（app）

```
RAM   (rwx) : 0x00201000, 412K        // 无 JPEG 的 XR872
FLASH (rx)  : 0x00400000, 16M         // __CONFIG_XIP=y 时为映射窗口，实际 Flash 2MB
PSRAM (rwx) : 0x01400000, 4096K       // OPI32；SQPI=2048K, OPI64=8192K
```

`__CONFIG_ROM` 开启时首行 `INCLUDE rom_symbol.ld`，把 ROM 中已有函数符号声明出来以避免重复链接。

## 段归属（appos.ld）

| 输出段 | 区域 | 内容 |
|---|---|---|
| `.xip` | `> FLASH` | 显式指定的库/对象代码与只读数据（`.text*`/`.rodata*`），中断处理与回调**禁止**放 XIP（注释 `MUST not put IRQ handler/callback in .xip section`） |
| `.text` | `> RAM` | `.isr_vector`、`.text.Reset_Handler`、`.cpu_text`、`.text*`、`.nonxip_text*`、`.sram_text*`、`.rodata*`、`ctors/dtors`、`.eh_frame*` |
| `.ARM.extab` / `.ARM.exidx` | `> RAM` | 异常表 |
| `.data` | `> RAM` | `.data*`、`.nonxip_data*`、`.sram_data*`、init/fini array、`.got*` |
| `.bss` | `> RAM` | `.bss*`、`COMMON`、`.nonxip_bss*`、`.sram_bss*` |
| `.heap` (COPY) | `> RAM` | `__end__` / `end` → `__HeapLimit` |
| `.stack_dummy` (COPY) | `> RAM` | 仅用于计算栈大小 |
| `.psram_text` / `.psram_data` / `.psram_bss` | `> PSRAM` | 协议栈与编解码大数据；边界符号 `__psram_start__` … `__psram_end__` |
| `.ram_table` | `> RAM`, `AT(__bss_start__)` | 仅 `__CONFIG_ROM`，ROM 符号重定位表 |

`ENTRY(Reset_Handler)`。运行态关键符号：`__text_start__`/`__text_end__`、`__etext`、`_sidata`、`_sdata`/`_edata`、`_sbss`/`_ebss`、`__HeapLimit`、`__StackLimit`、`__StackTop`/`_estack`。

## 堆/栈与断言

```
__StackTop   = ORIGIN(RAM) + LENGTH(RAM) + REMAIN_CACHE_SIZE   // 仅无 JPEG 的 XR872 加 cache 回补
__StackLimit = __StackTop - SIZEOF(.stack_dummy)
ASSERT(__StackLimit >= __HeapLimit, "ld: region RAM overflowed with stack")
ASSERT(__DMAHEAP_PSRAM_BASE > __psram_end__, "ld: region dmapsramheap overflowed with psram heap")
```

栈从 `__StackTop` 向下增长，堆从 `__end__` 向上增长；两者相撞即链接失败。PSRAM 尾部 `__CONFIG_DMAHEAP_PSRAM_SIZE`（256K / JPEG 时 768K）为 DMA heap 保留。

## speech 变体差异（`appos_speech.ld`）

相对默认 `appos.ld`：`.xip` 列表去掉 `libopus.a`、`libspeex.a`、`libzbar.a` 和 `project/common/apps/cedarx/os_glue/*.o`，加入 `libchip.a:hal_csi.o` 与 `project/common/apps/cedarx/cdx_memory.o`。做 XIP 容量优化时以该脚本为准。

## QEMU 构建脚本（`project_qemu.ld`）

```
RAM   (rwx) : 0x00201000, 412K
FLASH (rx)  : 0x00400000, 0K      // 无 XIP
REMAIN_CACHE_SIZE = 24K
__StackTop = 0x0026e000
```

无 PSRAM 段、无 `.ram_table`；适用于 QEMU host 回归，不可代表真板 Flash/PSRAM 布局。
