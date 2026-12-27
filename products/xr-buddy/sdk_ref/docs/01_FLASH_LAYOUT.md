# NOR Flash 分区布局

## speech 2 MB 布局（目标配置，24 MHz）

来源：`image_cfg/image_speech_2mb.cfg`，`__CONFIG_WLAN=y`、`__CONFIG_XIP=y`、`__CONFIG_PSRAM=y`、`__CONFIG_HOSC_TYPE=24`。OTA/sysinfo 在 `2048k` 起 4K，`image.max_size = 2044K`。

| Flash 偏移 | 组件 | 加载目标 / 说明 |
|---|---|---|
| 0K | `boot_24M.bin` | SRAM `0x00268000`，入口 `0x00268101` |
| 32K | `app.bin` | SRAM `0x00201000`，入口 `0x00201101` |
| 280K | `app_xip.bin` | XIP 原地执行，映射 `0x00400000`；占 280K–1200K（约 920 KB 预算） |
| 1200K | `app_psram.bin` | PSRAM `0x01400000`；占 1200K–1980K（约 780 KB 预算） |
| 1980K | `wlan_bl.bin` | WLAN bootloader |
| 1985K | `wlan_fw.bin` | WLAN firmware |
| 2017K | `wlan_sdd_24M.bin` | WLAN SDD 数据（26M/40M 晶振对应不同文件） |
| 2044K–2048K | OTA / sysinfo | 4K 标记区 |

`count = 7`；安全启动开启时 `boot`/`app` 的 `cert` 与 `attr` 变为 `0x5`。OTA 策略 `0x01` 时 `xz_max_size = 1024K`。

条件裁剪：`XIP+PSRAM+WLAN` → 7 段；仅 `XIP` 或仅 `PSRAM` 加 WLAN → 6 段；无 WLAN 且 `XIP+PSRAM` → 4 段。

## 默认 1 MB 布局（对照，非本产品）

来源：`image_cfg/image_default_1mb.cfg`。OTA/sysinfo 在 `1024k`，XIP 起始约 75K，PSRAM 镜像约 900K 起，镜像上限约 1020K。**不要**按这份配置给 xr-buddy 做容量预算。

## 镜像生成

`tools/mkimage.exe` 按 `image.cfg` 打包；`tools/map_parse_gcc_v3.py` 用于解析 GCC map 生成段大小统计。构建配置由 `localconfig.mk` 中的 `IMAGE_CFG := image.cfg` 指向 speech 的 2 MB 配置。
