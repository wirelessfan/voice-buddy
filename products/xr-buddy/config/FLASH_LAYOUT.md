# xr-buddy Flash 布局与恢复方案（P5 冻结）

目标板 Flash：`W25Q64JVSSIQ`（SOIC-8，64 Mbit = 8 MB，JEDEC `0xEF4017`，4 KiB 最小擦除块）。
本表是 `products/xr-buddy/port/xr872_flash.h` 中常量与 `xr872_ota.c` 边界校验的唯一来源。
SDK 的 `sdk_ref/docs/01_FLASH_LAYOUT.md` 是 speech 2 MB profile 参考，**不用于本板容量预算**。

## 1. 冻结布局（8 MB，偏移以字节计）

| 起始 | 结束 | 大小 | 区域 | 内容/说明 |
|---|---|---|---|---|
| `0x000000` | `0x008000` | 32 KiB | Bootloader | `boot_40M.bin` 打包后的 section（含 64 B header）；`next_addr=0x8000` |
| `0x008000` | `0x0FF000` | 988 KiB | Image slot 0 body | 运行镜像 0（`image.cfg` `max_size` 1020 KiB − 32 KiB boot） |
| `0x0FF000` | `0x100000` | 4 KiB | Sysinfo | SDK `PRJCONF_SYSINFO_ADDR`（`(1024-4)K`）；QEMU 开启 `PRJCONF_SYSINFO_SAVE_TO_FLASH=1` |
| `0x100000` | `0x101000` | 4 KiB | OTA cfg | SDK fdcm 区（`image_cfg_t`：seq/state；`image_get_cfg/image_set_cfg`） |
| `0x101000` | `0x1F8000` | 988 KiB | Image slot 1 body | 升级写入槽（ping-pong），`image.cfg` OTA addr 1024K + 4K |
| `0x200000` | `0x210000` | 64 KiB | Scratch | 仅 bring-up/工厂擦写自检；OTA/NV 不触碰 |
| `0x210000` | `0x212000` | 8 KiB | NV device cfg | 两个 4 KiB 扇区 ping-pong（`xr872_flash_nv_*`） |
| `0x220000` | `0x400000` | 1.875 MiB | Golden | 黄金镜像副本（`xr872_ota_golden_*`，头 32 B + 镜像体） |
| `0x400000` | `0x800000` | 4 MiB | 未使用 | 保留；映射终点 `VB_XR872_FLASH_MAP_END` |

边界来源：
- `image.cfg`：`"OTA": {"addr": "1024K", "size": "4K"}`, `"image": {"max_size": "1020K"}`，
  `boot` flash_offs 0K / `app` 32K。`mkimage -O` 把 `priv[0] = flash|size<<8`、
  `priv[1] = ota_addr`、`priv[2] = max_size | xz_max<<16` 写进 boot header；SDK
  `image_init()` 据此算 `addr[0]=0x8000`、`addr[1]=ota_addr+ota_size=0x101000`。
- 当前 `products/xr-buddy/firmware/image/xr872/xr_system.img`（1,042,264 B）由
  `VB_APP=bringup __CONFIG_XIB=y` 生成；布局常量与 `image.cfg` 交叉校验（见 `xr872_ota_layout_check()`）。
- 真实容量：`board_resources.h` `VB_BOARD_FLASH_SIZE_BYTES = 8 MiB`；SDK 芯片表没有
  `0xEF4017` 条目，回退 default 128 MB，所以 port 用 `min(SDK, 8 MiB)` 并只信任冻结映射。

## 2. 写保护规则（`xr872_flash.c`）

- `vb_xr872_flash_probe()` 读 `jedecID`、`mSize`、`minEraseSize()`。`writable=1` 仅当
  容量 ≥ 8 MiB 映射终点、最小擦除 4 KiB、且 JEDEC = `0xEF4017`（硬件）或 QEMU 建模的
  全 0 JEDEC（仅 `VB_XR872_QEMU` 构建，`xr872-flashc` 不实现 RDID）。
- 读允许到 `capacity`；擦/写仅允许 `[0, VB_XR872_FLASH_MAP_END)` 且 `writable=1`。
- 擦除地址/长度 4 KiB 对齐；编程不做隐式擦除（NOR 只能 1→0）。
- 未知 JEDEC（错芯片/夹具）永不写。

## 3. NV 设备配置（`xr872_flash.h`）

- 两个 4 KiB 扇区（`0x210000` / `0x211000`）；记录 = 20 B 头
  `{magic=0x314E4256, version=1, len, seq, crc32, reserved}` + payload（≤ 256 B）。
- `write`：擦非活动扇区 → 写头 + payload → 回读比对 → 校验 CRC；`seq` 单调递增；
  `read` 取 `seq` 较新且 CRC 有效的扇区，较新扇区损坏时自动回退到上一有效记录。
- 掉电语义：擦/写新扇区期间旧扇区仍是有效记录（新扇区头无效/CRC 失败即忽略）。

## 4. OTA（`xr872_ota.c`，对接 `vb_ota_ops_t` v0.4.0）

- `begin(size)`：校验 boot header 几何与 `size`（`0 < size-0x8000 <= 988 KiB`），
  `ota_push_init()` + `ota_set_skip_size(32K)` + `ota_push_start()` 擦除非运行槽；
  不改 boot cfg。布局不符（旧镜像/未开 `__CONFIG_OTA`）返回 `VB_ERR_NOT_SUPPORTED`。
- `write(chunk,len)`：`ota_push_data()`；越界/参数校验在此层先拒绝。
- `verify_and_switch()`：`ota_push_finish()` → `image_check_sections()`（每个 section
  的 header/data 16-bit 校验和）+ `ota_get_verify_data()`（`0x0055AAFF` 尾随校验，
  `xr_system.img` 无 → `OTA_VERIFY_NONE`）+ `ota_verify_image()` → 成功才写
  `image_set_cfg({seq, VERIFIED})`；无论成败都 `ota_push_stop()`。失败时 boot cfg 不变。
  返回码：`VB_OK` / `VB_XR872_OTA_ERR_VERIFY (-1601)`。
- `confirm()` 幂等 `VB_OK`；`rollback` = NULL，`rollback_supported=false`。
- `get_info()`：`state=VB_OTA_IDLE`、`image_size=image_get_size()`、`version=""`。
- 完整性边界：SDK OTA 只有 16-bit 校验和（无签名、无安全启动），因此下载通道必须依赖
  HTTPS（`xr872_tls`，`VERIFY_REQUIRED`）+ 设备令牌；镜像损坏由校验和拦截。
- `ota_get_image()` 的 URL 整包下载路径未使用：port 覆盖 `ota_update_file_*` /
  `ota_update_http_*` 为返回 `OTA_STATUS_ERROR` 的桩，避免把第二套 HTTP/mbedTLS/FatFs
  拉入镜像；喂数据只走 `vb_ota_ops.write`。
- `vb_ota_sm` 初始化读 `get_info` 得 IDLE（无 PENDING_CONFIRM），`finish` 后进入 `ARMED`，
  `rollback` 返回 `VB_ERR_NOT_SUPPORTED`。

## 5. 恢复方案（产品级，不是 A/B 自动回滚）

XR872 没有"试运行 + 未确认自动回滚"：
`verify_and_switch` 成功即永久切换，运行后崩溃不会自动回到旧镜像。产品恢复依赖以下
分层措施，**黄金镜像 + bootloader 回退 + UART 下载模式**，与 A/B 语义区分登记：

1. **黄金副本**（`0x220000`，1.875 MiB）：`vb_xr872_ota_golden_store(img,len)` 写入完整
   `xr_system.img`（头 32 B + CRC32），`vb_xr872_ota_golden_info()` 校验 CRC，
   `vb_xr872_ota_golden_restore(ctx)` 通过同一 `begin/write/verify_and_switch` 路径
   把黄金镜像装回非运行槽并切换（下次启动生效，不重启）。黄金区独立于 A/B 槽，
   即使两个槽都被破坏仍可恢复——前提是 bootloader 仍能从 slot 0 启动并运行恢复流程。
2. **SDK bootloader 槽回退**（`project/bootloader/main.c` `bl_load_bin()`）：boot cfg 指向
   的槽 section 校验失败时，bootloader 依次尝试另一个槽（`load_seq=(load_seq+1)%2`），
   成功则改写 `image_cfg_t` 指回可启动槽。适用于新镜像写入完整但 body 校验坏的情况；
   两个槽都坏时进入升级模式（`bl_upgrade()`）等待串口下载。
3. **UART0 下载模式**：短接 `J2`（FLASH_IO2/IO3 到 GND）后复位芯片，经 UART0 用原厂
   烧写工具写整片镜像（见 `firmware/BOARD_BRINGUP.md` §3）；这是最终兜底恢复。
4. **发布阻塞项**：黄金区恢复流程需在样机上做物理掉电与双槽损坏注入验证；当前仅
   QEMU `vb_p5` 自检验证了 golden store/info/restore 与校验失败拒绝（root cause 已知，
   物理掉电矩阵“待样机验证”）。

## 6. 已知限制与未决项（如实登记）

- `boot_wake`：SDK `pm_init()` 在 `SystemInit()` 里消费 `PM_MODE_MAGIC|HIBERNATION` boot
  arg，且历史唤醒源需实测 PRCM 掉电域保持情况；目前 `get_info().boot_wake=0`
  （无法区分深睡冷启动与普通上电），**待样机验证**。
- 深睡（`VB_PM_DEEP_SLEEP`/HIBERNATION）仅硬件 profile 声明；QEMU 不模拟掉电复位，
  `mode_caps` 不含 DEEP。
- STANDBY+WIFI 唤醒：硬件需 `PRJCONF_NET_PM_EN=1` + `wlan_set_ps_mode(netif,1)`，
  `vb_xr872_pm_wlan_ps_armed()` 需由网络层置位后才接受；QEMU `PRJCONF_NET_EN=0`
  不声明 WIFI 唤醒。
- 真实电流、唤醒稳定性、物理掉电恢复：**待样机验证**。
