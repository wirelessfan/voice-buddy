# XR872AT 资源总览（SDK 实测配置）

## 三类存储

| 资源 | 容量 | 地址范围 | 依据 |
|---|---|---|---|
| 片内 SRAM | 物理 416 KB | `0x00200000`–`0x00268000` | `appos.ld` + `bootloader.ld` |
| ├ app 可用 RAM | **412 KB** | `0x00201000`–`0x00268000`（LENGTH `412K`） | `appos.ld` `RAM` |
| └ bootloader 专用 | 32 KB + 48 KB | `0x00268000` 起 32K；`0x0025c000` 起 48K | `bootloader.ld` `RAM` / `RAM1` |
| PSRAM（OPI32 默认） | **4 MB** | `0x01400000`–`0x01800000` | `config.mk` `__CONFIG_PSRAM_CHIP_OPI32`，`appos.ld` `PSRAM` |
| NOR Flash（speech） | **2 MB**（镜像上限 2044 KB） | 分区见 `01_FLASH_LAYOUT.md` | `image_speech_2mb.cfg` |

PSRAM 可选芯片规格（同一基址 `0x01400000`）：SQPI 2 MB / OPI32 4 MB（默认）/ OPI64 8 MB。

## SRAM 尺寸随配置变化（XR872）

| 条件 | app RAM | 说明 |
|---|---|---|
| 默认（无 JPEG） | 412 KB | 实时音频、AEC、网络快路径、堆/栈 |
| `__CONFIG_JPEG` | 380 KB | 减 32 KB |
| `__CONFIG_JPEG` + `__CONFIG_JPEG_SHARE_64K` | 348 KB | 再减 32 KB |
| XR808 | 252 KB | 非本产品芯片 |

`REMAIN_CACHE_SIZE` 由 `__CONFIG_CACHE_POLICY` 决定（见 `appos.ld` 末尾）：`0x00`→40K，`0x01/0x10`→32K，`0x11/0x20/0x02`→24K，`0x12/0x21`→16K，`0x22/0x40/0x04`→8K，`0x41/0x14`→0。仅当「无 JPEG 且 XR872」时该值加到 `__StackTop`。speech（PSRAM=y）默认 `0x41` → icache 32K + dcache 8K、无回补，`REMAIN_CACHE_SIZE=0`；不开 PSRAM 默认 `0x02` → 16K 回补。

## PSRAM 段与 DMA 堆

- 段：`.psram_text` / `.psram_data` / `.psram_bss`（XIP/PSRAM 开启时由 `appos.ld` 分配，基址 `0x01400000`）。
- 尾部 DMA heap：`__CONFIG_DMAHEAP_PSRAM_SIZE` 默认 256 KB（开 JPEG 时 768 KB），范围 `__DMAHEAP_PSRAM_BASE` 到 `__PSRAM_END`；链接断言 `__DMAHEAP_PSRAM_BASE > __psram_end__` 防止与 `.psram_bss` 重叠。
- `__CONFIG_PSRAM_ALL_CACHEABLE ?= y`。
- 堆分配策略（`config.mk`）：`__CONFIG_PSRAM=y` 时 mbedTLS / HTTPC / MQTT / nopoll / WPA / cedarx / audio / codec 均走 PSRAM（值 `1`）；mbuf / umac / lmac 仍走片内 SRAM（值 `0`）。

## 给 xr-buddy 的规划建议

- 片内 412 KB SRAM 留给实时音频采集/播放缓冲、AEC 状态、中断回调、网络快路径与堆/栈；不要把大块算法静态数据放这里。
- 4 MB PSRAM 承载协议栈（lwIP/mbedTLS/HTTP）、音频编解码与业务数据，注意尾端 256 KB DMA heap 不可用。
- `FLASH` 按 **2 MB** 规划，XIP 代码从 280K 起，总镜像 ≤ 2044K；`FLASH LENGTH = 16M` 仅为 XIP 映射窗口。
