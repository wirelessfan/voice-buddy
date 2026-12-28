# XR-BUDDY 硬件 bring-up、烧写与恢复手册

本手册对应 `products/xr-buddy/firmware/`（硬件组合）与 `products/xr-buddy/config/`
（板级资源单一来源）。引脚/时钟事实见 `config/README.md`；下面所有命令都假设
SDK 来自 `docs/xr872-sdk-gcc10-inheritance.md`（`xr872-vb` 镜像）与 xpack GCC 10.3.1。

> 所有"实测"结论仅在 QEMU/编译层面验证；EVT V2 真板上的电压、起振、PA 与 Flash
> 行为一律 **待样机验证**。

## 1. 板级 profile（`VB_BOARD`）

| `VB_BOARD` | 板 | 时钟 | 状态 |
|---|---|---|---|
| `dbg`（默认） | `XR-BUDDY-DBG`（EVT V2） | 40 MHz | 可编译；EVT V2 回板后验证 |
| `evb` | `XR872_EVB_AI` 官方参考板 | 24 MHz | 官方参考基线 |
| `prod` | `XR-BUDDY-PROD` | 40 MHz | **构建被 `board_prod.h` #error 阻断**：接口表未冻结（`hw_design/workflow/07`），需在最终引脚表出来后定义 `VB_BOARD_PROD_HAS_UART_RX/KEYS/LEDS` |

选择由 `config/board_<name>.mk` 提供 `VB_BOARD_NAME / VB_BOARD_DEFINE /
VB_BOARD_HOSC_TYPE / VB_BOARD_DIR`；`board_config.c` 在 `__CONFIG_HOSC_TYPE` 与
profile 晶振不一致时 #error。

## 2. 构建

先准备 SDK（`.config` 为 `xr872 + 24M` 或构建时覆盖都行，profile 决定实际值）：

```bash
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$XR_SDK CC_DIR=$ARM_GCC_BIN \
     VB_BOARD=dbg VB_APP=network __CONFIG_ROM=y          # -> vb_network.axf（Wi-Fi/lwIP 探测）
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$XR_SDK CC_DIR=$ARM_GCC_BIN \
     VB_BOARD=dbg VB_APP=bringup __CONFIG_ROM=y          # -> vb_bringup.axf（板级自检）
```

- `VB_APP=bringup` 关闭了 `PRJCONF_NET_EN/SYS_CTRL_EN`（`firmware/prj_config.h` 的
  `VB_APP_BRINGUP` 分支）：输出 `[bringup] board=… hosc=… reset source=…
  PA enable pin (PA15) level=0 … TEST_PD pin (PA23) level=0 … keys … done`。
- 构建目录按 `backend + app + board` 分开（`.build-hw-bringup-DBG/` 等），换
  profile 自动重编；不要删这层隔离，`.build-*` 已被 `.gitignore` 忽略。
- 想检查 profile 是否冻结：`VB_BOARD=prod` 构建在 `board_prod.h` 的 `#error` 停下。

### Flash 启动（XIP）构建

```bash
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$XR_SDK CC_DIR=$ARM_GCC_BIN \
     __CONFIG_XIP=y sdk-libs-clean sdk-libs      # 库必须与 app 同配置
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$XR_SDK CC_DIR=$ARM_GCC_BIN \
     VB_BOARD=dbg VB_APP=bringup __CONFIG_ROM=y __CONFIG_XIP=y all image
```

输出 `firmware/image/xr872/`：`app.bin`、`app_xip.bin`、`boot_40M.bin`、`wlan_bl.bin`、
`wlan_fw.bin`、`wlan_sdd_40M.bin`、`xr_system.img`（实测 1,042,264 字节）。
`ROOT_PATH` 为绝对路径时 SDK 默认的 `IMAGE_TOOL := ../$(ROOT_PATH)/tools/mkimage`
拼错路径，`firmware/gcc/Makefile` 已在 `image`/`image_xz` 目标上 `override` 成绝对路径。
WSL 里 `tools/mkimage` 是 i386 ELF，需 `chmod +x`（或从已启用的 `binfmt`）才能运行。

分区参考 `products/xr-buddy/sdk_ref/docs/01_FLASH_LAYOUT.md`（speech 2 MB 布局：
boot 0K / app 32K / app_xip 280K / wlan…），目标板 W25Q64JV 是 8 MB，实际分区待
`image.cfg` 与样机交叉确认。

## 3. 烧录 / 读回 / 恢复（EVT V2，来源 `hw_design/glm_design/bringup.md` §3）

1. 3.3 V USB-TTL 接 `J6`（Pin 1 GND、Pin 3 PB00/TX、Pin 4 PB01/RX），115200 或 921600。
2. **本地 Flash 下载恢复**：短接 `J2` 的 Pin 1–3（FLASH_IO2_BOOT2→GND）与 Pin 2–4
   （FLASH_IO3_BOOT3→GND），短按 `SW1`（RESET）或拉低 `J6.5` 后释放；用原厂
   PhoenixMC（或项目烧写工具）经 UART0 烧录，确认读到 `W25Q64JV` JEDEC `0xEF4017`。
3. 烧录后**必须拔掉 `J2` 两枚跳线**，再按 `SW1` 复位从 4 线 QSPI 启动。
4. 串口日志：`[bringup] result=0` 表示板级自检路径跑完；WDG 测试
   （`VB_BOARD_WDG_TEST_MS`，默认 0）会让芯片复位，下次启动 `reset source` 的
   `wdg-all` 位应为 1（QEMU 的 WDG 复位不写 `CPU_RESET_SOURCE`，QEMU 下该位为 0）。
5. 上电安全（不改硬件）：`J1` 仅限 3.6–4.2 V 限流电源；`PA23`（TEST_PD）不得拉高；
   `PA15`（AMP_EN）默认低电平关断功放。

## 4. 自检项与 QEMU 结果

| 检查 | 手段 | 结果 |
|---|---|---|
| 板级 profile 编译（dbg/evb） | WSL 交叉编译 | 通过（bringup text 17272 / evb 18220） |
| prod 未冻结阻断 | `VB_BOARD=prod` 编译 | 按预期 #error 停下 |
| DBG bring-up 在 QEMU 运行 | Linux QEMU `-M xr872` 启动 `vb_bringup.axf` | `[bringup] done`, `result=0`；PA15=0、PA23=0、3 键 0 次中断 |
| XIP 构建 + 镜像 | `__CONFIG_XIP=y` + `make image` | rc=0，`xr_system.img` 1,042,264 B |
| 网络组合仍可编译 | `VB_BOARD=dbg VB_APP=network` | text 335404 / bss 63232 |
| 真板引脚电平、KEY 消抖、PA 时序、WDG 复位、40 MHz 起振、Flash/烧写 | — | **待样机验证** |

## 5. P5: PM / Flash / NV / OTA（软件已验，硬件项待样机）

### Flash 与恢复

- 8 MB 冻结布局见 `products/xr-buddy/config/FLASH_LAYOUT.md`：boot 32 KiB、slot 0/1 各
  988 KiB、sysinfo/OTA cfg 4 KiB、scratch 64 KiB、NV 2×4 KiB、golden 1.875 MiB。
- `xr872_ota_layout_check()` 校验 boot header（`mkimage -O` 写 `priv[0..2]`）与上述几何；
  构建产物 `firmware/image/xr872/xr_system.img` 与当前 `image.cfg`（OTA 1024K/4K）。
- 恢复（非 A/B）：golden store/restore（`0x220000`）→ SDK bootloader 槽回退（坏槽自动
  试另一槽）→ UART0 下载模式（`J2` 短接 + `SW1`）。三者都需样机上做物理掉电与双槽损坏
  注入验证，见 `FLASH_LAYOUT.md` §5。

### PM

- `VB_BOARD=dbg/evb` 构建把 `port/xr872_pm.c` 编入 voice app：`vb_pm_sm` 休眠锁由
  voice 主循环按 CAPTURE/UPLOAD/NET 状态维护，READY 且无锁时按 `VB_VOICE_IDLE_SLEEP_MS`
  （默认 0=关）走 `vb_pm_sm_sleep(LIGHT, RTC|GPIO, ms)`；`VB_VOICE_IDLE_SLEEP_MS>0` 时
  硬件进入 `pm_enter_mode(PM_MODE_SLEEP)`，UART0 bypass、PA 静音、SDK 回调停/起 codec/DMA，
  唤醒恢复 PA 输出与 TALK EINT。
- 硬件 profile 的 SDK 库须用 `__CONFIG_ROM_FREERTOS=n` 重建（`localconfig.mk` 已按
  `VB_BOARD_DEFINE` 自动启用），强定义 `vPortSuppressTicksAndSleep()` 门控 tickless
  idle；示例：
  `make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH=$SDK CC_DIR=$ARM_GCC_BIN INSTALL_PATH=$XIPLIBS __CONFIG_XIP=y __CONFIG_ROM_FREERTOS=n __CONFIG_OTA=y sdk-libs-clean sdk-libs`，
  再用 `VB_SDK_LIB_DIR=$XIPLIBS` 构建 firmware。
- 真实电流、唤醒源稳定性、深睡 `boot_wake` 判定：**待样机验证**。
