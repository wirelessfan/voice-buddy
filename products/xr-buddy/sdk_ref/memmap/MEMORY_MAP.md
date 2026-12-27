# vb_qemu.axf 内存映射摘要

来源：ELF32 little-endian ARM（`arm-none-eabi-readelf -h/-l/-S`）+ GNU ld `vb_qemu.map`。
对象：`products/xr-buddy/qemu/fw/gcc/vb_qemu.axf`（QEMU 回归固件，纯 SRAM；无 XIP/PSRAM 段）。
链接脚本：`linker_scripts/project_qemu.ld`（`INCLUDE rom_symbol_qemu.ld`）。

## ELF 概况

| 项 | 值 |
|---|---|
| Type / Machine | EXEC / ARM，EABI5 soft-float |
| Entry | `0x00201101`（`Reset_Handler` Thumb） |
| Program headers | 3（`EXIDX` 1 个，`LOAD` 2 个） |
| Section headers | 19（含 DWARF 调试信息，文件 1,183,492 B） |

## 内存区（来自 map `Memory Configuration`）

| Name | Origin | Length | 属性 |
|---|---|---|---|
| RAM | `0x00201000` | `0x00067000`（412 KB） | xrw |
| FLASH | `0x00400000` | `0x0`（未启用 XIP） | xr |

## 加载段（Program Headers）

| Type | Offset | VirtAddr | PhysAddr | FileSiz | MemSiz | Flags | 包含节 |
|---|---|---|---|---|---|---|---|
| EXIDX | `0x01d874` | `0x0021d874` | `0x0021d874` | `0x00008` | `0x00008` | R | `.ARM.exidx` |
| LOAD | `0x000000` | `0x00200000` | `0x00200000` | `0x1da80` | `0x48b24` | RWE | `.text .ARM.exidx .data .bss` |
| LOAD | `0x028b24` | `0x00248b24` | `0x0021da80` | `0x00400` | `0x00400` | RW | `.ram_table`（VMA 位于 `.bss` 尾，LMA 在 `.bss` 起点） |

## 可分配节（VMA 升序）

| 节 | VMA 起 | 大小 | VMA 止 | 属性 |
|---|---|---|---|---|
| `.text` | `0x00201000` | `0x1c874`（116,852 B ≈ 114.1 KB） | `0x0021d874` | AX |
| `.ARM.exidx` | `0x0021d874` | `0x000008` | `0x0021d87c` | AL |
| `.data` | `0x0021d87c` | `0x000204`（516 B） | `0x0021da80` | WA |
| `.bss` | `0x0021da80` | `0x02b0a4`（176,292 B ≈ 172.2 KB） | `0x00248b24` | WA |
| `.ram_table` | `0x00248b24` | `0x000400`（1,024 B） | `0x00248f24` | WA，LMA `0x0021da80` |

非分配节：`.ARM.attributes`、`.comment`、`.debug_info/abbrev/loc/aranges/ranges/line/str/frame`、`.symtab`、`.strtab`、`.shstrtab`。

## 关键链接符号与水位

| 符号 | 值 | 含义 |
|---|---|---|
| `__text_start__` / `__text_end__` | `0x00201000` / `0x0021d874` | 代码与 rodata |
| `__etext` / `_sidata` | `0x0021d87c` | `.data` LMA |
| `__data_start__` / `__data_end__` | `0x0021d87c` / `0x0021da80` | 已初始化数据 |
| `__bss_start__` / `__bss_end__` | `0x0021da80` / `0x00248b24` | 未初始化数据 |
| `__end__` / `end` / `__HeapLimit` | `0x00248b24` | 堆起点 |
| `REMAIN_CACHE_SIZE` | `0x00006000`（24 KB） | cache 回补量 |
| `__StackTop` / `_estack` | `0x0026e000` | 栈起点（向下增长） |
| `__StackLimit` | `0x0026e000` | `.stack_dummy` 为 `0x0` |

**空间账**

- 静态占用（`.text + .exidx + .data + .bss`）= `293,668 B ≈ 286.8 KB`，占 412 KB 的 **69.6%**。
- `.ram_table` 另占 1 KB（VMA `0x248b24`–`0x248f24`）。
- 堆到 `__StackTop` 的可用区间：`0x00248b24`–`0x0026e000` = `0x254dc` ≈ **149 KB**（`.stack_dummy=0`，未给栈预留静态尺寸）。
- 注意 `__StackTop = 0x26e000` 比物理 SRAM 顶 `0x268000` 高 24 KB，来自 `REMAIN_CACHE_SIZE=24K` 的 cache 回补假设；真板若不开对应 cache 策略，栈顶必须回落到 `0x268000`，堆可用相应减 24 KB。

## 如何使用原始 map

`memmap/vb_qemu.map`（1.9 MB）包含三部分：归档成员引用清单、Linker script and memory map（第 11115 行起，含每个目标文件的逐符号地址）、Cross Reference Table（第 16083 行起，符号 → 定义/引用目标文件）。查某个符号落点或直接搜函数名即可。
