# vb_pm 契约 × XR872 / BK7258 实际 PM 接口映射（v0.5.0）

> 原则：**先核对两颗芯片的真实低功耗接口，再冻结抽象**。本文是 `include/vb_pm.h` v0.5.0 与 `src/vb_pm_sm.c` 的取据文档；`products/xr-buddy/port/pm.c`、`products/bk-buddy/port/pm.c` 按本文逐项对照实现。
>
> 核对日期：2026-12-26。任何后续修改头文件前，先回来更新本文。

## 0. 证据来源

| 平台 | 来源（本机/仓库可复查） |
|---|---|
| XR872 | 官方《XRADIO_PM_User_Guide-CN.pdf》Rev 1.1（2020-03-20，`hw_design/XR872_offical/Software软件类文档/基础组件开发指南/`）；xradio-skylark-sdk（Gitee `wukongyishuihan/xradio-skylark-sdk`，HEAD `16624d5`）：`include/pm/pm.h`、`include/driver/chip/hal_wakeup.h`、`include/driver/chip/hal_prcm.h`、`src/pm/pm.c`、`src/pm/port.c`、`project/example/pm/main.c`、`project/common/cmd/cmd_pm.c` |
| BK7258 | 本地 `vendor/bekencorp/bk_avdk_smp`（`release/v3.1.1.8`）：`ap/include/modules/pm.h`、`ap/include/driver/pm_ap_core.h`、`ap/include/driver/pwr_clk.h`、`ap/components/bk_pm/pm.c`、`pm_misc.c`、`low_vol.c`、`ap/middleware/driver/pwr_clk/{pwr_clk.c,pm_ap_misc.c,pm_ap_demo.c}`、`ap/components/bk_cli/cli_pwr.c`、`ap/middleware/soc/bk7258_ap/hal/sys_types.h`、`ap/include/components/system.h`；本地 `vendor/bekencorp/bk_solution_ai`（同 tag）：`projects/volc_rtc/ap/ap_main.c`、`projects/beken_genie/ap/ap_main.c` |

## 0.1 结论先行

| 能力 | XR872 | BK7258 | 抽象结论 |
|---|---|---|---|
| 睡眠档位 | 3 档：`PM_MODE_SLEEP(1)` / `PM_MODE_STANDBY(2)` / `PM_MODE_HIBERNATION(3)`（`pm.h` `suspend_state_t`） | 3 个有效档 + 2 个深睡变体：`PM_MODE_NORMAL_SLEEP(0)` / `PM_MODE_LOW_VOLTAGE(1)` / `PM_MODE_DEEP_SLEEP(2)` / `SUPER_DEEP_SLEEP(3)` / `FORCE_DEEP_SLEEP(4)` / `DEFAULT(5)`（`pm.h` `pm_sleep_mode_e`） | 归一为三层：`LIGHT_SLEEP`（XR SLEEP ↔ BK NORMAL_SLEEP）、`STANDBY`（XR STANDBY ↔ BK LOW_VOLTAGE）、`DEEP_SLEEP`（XR HIBERNATION ↔ BK DEEP/SUPER/FORCE） |
| 进入方式 | `pm_enter_mode(state)` 同步阻塞：配置唤醒源→进入→被唤醒返回；HIBERNATION 掉电复位不返回 | 常规由 idle/tickless 状态机进入（`bk_pm_enter_sleep()` / `bk_pm_suppress_ticks_and_sleep()`），需模块投票；也可 `bk_pm_ap_sleep_mode_set()` 下发模式 / `PM_MODE_FORCE_DEEP_SLEEP` 强制深睡（唤醒即复位） | 收进 `vb_pm_ops_t.enter(ctx, mode, wake_mask, timeout_ms, out_wake)` 一次完成；port 须关闭/门控平台自动 idle 睡眠，使所有睡眠经 SM |
| 唤醒源 | 唤醒定时器（`HAL_Wakeup_SetTimer`）、唤醒 IO 0..9（`HAL_Wakeup_SetIO`）、设备 IRQ（仅 SLEEP，如 UART `HAL_UART_SetBypassPmMode`）、WLAN（仅 STANDBY，需 `PRJCONF_NET_PM_EN`） | `wakeup_source_t`：GPIO(0)/RTC(1)/WIFI(2)/BT(3)/USBPLUG(4)/TOUCHED(5)/NONE(6)；`bk_pm_wakeup_source_set` + 各源注册接口（RTC/GPIO/touch/USB/BT+WiFi） | 位图 `VB_PM_WAKE_GPIO/RTC/WIFI/BT/USB/TOUCH`；本地语音唤醒由板级 Codec/KWS 中断冒充 GPIO 唤醒，不单独占位；每模式可用源由 `wake_caps[mode]` 声明 |
| 唤醒原因 | `HAL_Wakeup_GetEvent()` 返回 `PM_WAKEUP_SRC_WKIO0..9 / WKTIMER / WKSEV(WLAN) / DEVICES / RTC_SEC / RTC_WDAY` 位图 | 低电压后 `bk_pm_exit_low_vol_wakeup_source_get()`；深睡后 `bk_pm_deep_sleep_wakeup_source_get()` 或 `bk_misc_get_reset_reason()`（`RESET_SOURCE_DEEPPS_GPIO/RTC/USB/TOUCH`） | `enter` 原地返回时写 `out_wake`（位图）；深睡冷启动由 `get_info().boot_wake` 读取；判不出具体源置 `VB_PM_WAKE_UNKNOWN` |
| 唤醒后软件状态 | SLEEP/STANDBY 原地恢复；HIBERNATION `pm_hibernation()` 内 `PM_SetCPUBootFlag(COLD_RESET)` + `PM_REBOOT()`，冷启动 | LOW_VOLTAGE/light sleep 原地恢复（执行 exit 回调）；DEEP/SUPER/FORCE 醒来为掉电复位（`RESET_SOURCE_DEEPPS_*`/`RESET_SOURCE_FORCE_DEEPSLEEP`），应用从启动重来 | `LIGHT_SLEEP/STANDBY` 同步返回并上报 `VB_EVENT_PM_WAKE`；`DEEP_SLEEP` 成功后不返回（host 模拟返回约定见 §4），下次启动 `vb_pm_sm_init` 读 `boot_wake` |
| 驱动挂起/恢复 | `pm_register_ops(struct soc_device*)` 注册 `suspend/resume/suspend_noirq/resume_noirq`，进 `pm_enter_mode` 时由 PM 核心按顺序调用 | `bk_pm_sleep_register_cb(mode, dev_id, enter, exit)`（LOW_VOLTAGE/DEEP_SLEEP）、`bk_pm_light_sleep_register_cb`；回调 `pm_cb(sleep_time, args)` | 驱动级回调在 **port 内部注册**，不进公共 ops；公共 `vb_pm_ops_t` 只保留 `get_info` + `enter` |
| 业务层协调 | 无框架 API | 模块投票（`bk_pm_module_vote_sleep_ctrl/power_ctrl`） | 由 `vb_pm_sm` 休眠锁（`lock_mask`）+ 上层决定何时睡；业务外设挂起/恢复由调用方在持锁/释放锁与 `VB_EVENT_PM_WAKE` 后完成 |

---

## 1. XR872 实际 PM 机制（xradio-skylark-sdk）

### 1.1 模式与语义（`include/pm/pm.h`、指南 §1.1/§4）

| 模式 | 值 | 语义（指南/头文件） | 唤醒方式 | 归一层级 |
|---|---|---|---|---|
| `PM_MODE_ON` | 0 | 不休眠（测试用） | — | `VB_PM_RUN` |
| `PM_MODE_SLEEP` | 1 | CPU 进 WFI、低频运行，所有设备供电 | 定时器、唤醒 IO、普通设备中断（UART/ADC 按键等） | `VB_PM_LIGHT_SLEEP` |
| `PM_MODE_STANDBY` | 2 | CPU 与设备掉电，SRAM retention，网络可保持 | 定时器、唤醒 IO、WLAN 收包（需 `PRJCONF_NET_PM_EN=1`） | `VB_PM_STANDBY` |
| `PM_MODE_HIBERNATION` | 3 | 仅唤醒域供电，SRAM 掉电；唤醒即重新上电复位 | 定时器、唤醒 IO | `VB_PM_DEEP_SLEEP` |

- `pm_enter_mode(state)`（`pm.c:500`）：阻塞调用，唤醒后返回 0；对 `state < PM_MODE_SLEEP` 直接返回。
- 入口先 `HAL_Wakeup_SetEvent(0)` 清旧事件，再由唤醒路径置位。
- `pm_hibernation()`（`pm.c:130`）：`PM_SetCPUBootFlag(PRCM_CPUA_BOOT_FROM_COLD_RESET)` + `wfe()`，被唤醒后 `PM_REBOOT()` → **函数不返回**，芯片从冷复位启动。
- 平台无「当前处于哪种 suspend 状态」查询 API；`vb_pm_ops.get_info` 无需返回当前模式（由 `vb_pm_sm` 维护）。
- `pm_mode_platform_config` 可屏蔽某模式（`pm_mode_platform_select`），port 的 `mode_caps` 须与实际工程配置一致。

### 1.2 唤醒源配置与读取

| 行为 | API / 宏 | 约束与备注 |
|---|---|---|
| 唤醒定时器 | `HAL_Wakeup_SetTimer(uint32_t count_32k)`；`HAL_Wakeup_SetTimer_mS(ms)`、`HAL_Wakeup_SetTimer_Sec(sec)`；`HAL_Wakeup_ClrTimer()` | 计数基于 32K 低频时钟；**每次睡眠前都要重新设置**；头文件 `WAKEUP_TIMER_MIN_TIME=10`(ms)，指南文字写「最短 1s、最大约 67108s（18.64h）」，`count_32k` 上限 `2147483647` —— 最小值口径冲突，列 §8 待核实 |
| 唤醒 IO | `HAL_Wakeup_SetIO(pn, mode, pull)`，`pn` 0..9；`HAL_Wakeup_ClrIO(pn)` | IO 与普通 GPIO 复用，必须先配成 EINT 输入模式，禁止输出模式；`mode`: 0 下降沿 / 1 上升沿；`pull`: 0 无 / 1 上拉 / 2 下拉；最多 10 个 |
| 设备中断唤醒（仅 SLEEP） | 例：`HAL_UART_SetBypassPmMode(UART0_ID, PM_SUPPORT_SLEEP)` | 进 STANDBY/HIBERNATION 不支持普通设备中断 |
| WLAN 唤醒（仅 STANDBY） | 工程 `PRJCONF_NET_PM_EN=1`；示例 `wlan_set_ps_mode(netif, 1)`；`pm_set_sync_magic()` | 其中 `wlan_set_ps_mode` 属 `vb_wifi`/网络层职责，port 的 PM `enter(STANDBY, WIFI)` 只负责模式进入与保活前提检查（不满足返回 `VB_ERR_STATE`/`NOT_SUPPORTED`） |
| 读取唤醒原因 | `HAL_Wakeup_GetEvent()` → `PM_WAKEUP_SRC_*` 位图 | `WKIO0..9`=bit0..9、`WKTIMER`=bit10、`WKSEV`/`WLAN`=bit11、`DEVICES`=bit12、`RTC_SEC`=bit13、`RTC_WDAY`=bit14；一次可多位 |
| 清除/查询 | `HAL_Wakeup_SetEvent(uint32_t)`、`HAL_Wakeup_ClrSrc`、`HAL_Wakeup_CheckIOMode()` | 入口清事件；`CheckIOMode` 检查唤醒 IO 是否 EINT 模式 |

#### 唤醒源归一（XR872）

| `HAL_Wakeup_GetEvent()` 位 | `VB_PM_WAKE_*` |
|---|---|
| `WKIO0..WKIO9` | `VB_PM_WAKE_GPIO` |
| `WKTIMER` | `VB_PM_WAKE_RTC` |
| `WKSEV`/`WLAN` | `VB_PM_WAKE_WIFI` |
| `RTC_SEC`/`RTC_WDAY` | `VB_PM_WAKE_RTC` |
| `DEVICES` | 无对应位；仅 SLEEP 的设备 IRQ 唤醒，port 可归为 `VB_PM_WAKE_UNKNOWN`（该位表示「有设备中断但无法细分」） |
| 0（无标志） | `VB_PM_WAKE_UNKNOWN` |

### 1.3 XR872 的 `get_info` 取值

| 字段 | 取值 |
|---|---|
| `mode_caps` | `(1<<LIGHT_SLEEP)|(1<<STANDBY)|(1<<DEEP_SLEEP)`（按工程 `pm_mode_platform_config` 可裁剪） |
| `wake_caps[LIGHT_SLEEP]` | `GPIO | RTC`（设备 IRQ 不在位图；port 进 SLEEP 时不因无此位而拒绝额外已注册的设备源） |
| `wake_caps[STANDBY]` | `GPIO | RTC | WIFI` |
| `wake_caps[DEEP_SLEEP]` | `GPIO | RTC`（指南 §4 表：Hibernation 仅 Timer/WakeupIO） |
| `wake_caps[RUN]` | `0` |
| `boot_wake` | Hibernation 冷启动后若可判定：对应唤醒源；无法判定源 → `VB_PM_WAKE_UNKNOWN`；无法区分是否深睡唤醒 → `0`（**待实机核实**，见 §8） |

> 注意：STANDBY 下 `HAL_Wakeup_GetEvent()` 返回 `WKSEV` 时无法区分是 WLAN 还是其他系统事件，按设计归为 `VB_PM_WAKE_WIFI`。

### 1.4 其它相关 API（不进本版契约）

- `struct soc_device_driver` / `pm_register_ops` / `pm_unregister_ops`：驱动级 suspend/resume，port 内注册。
- `pm_standby_sram_retention_only(sramN)`：STANDBY 下只保留指定 SRAM 块（功耗/启动速度折中），属板级配置。
- `HAL_PRCM_SetWakeupDebClk0/1`、`HAL_PRCM_SetWakeupIOxDebSrc/Debounce`：唤醒 IO 去抖（板级配置）。
- `pm_enter_mode_thread` / `pm_start/pm_stop`：PM 线程模式。
- `HAL_PRCM_AllowCPUNDeepSleep()`、`pm_set_sync_magic()`：联网深睡同步细节，归网络/port 配置。
- 供电（DCDC/LDO 档位）、复位（`HAL_WDG_SetNoResetPeriph`）、32K 校准：板级/系统配置。

---

## 2. BK7258 实际 PM 机制（`release/v3.1.1.8`）

### 2.1 模式与语义（`ap/include/modules/pm.h`）

| 枚举 | 值 | 语义（源码/注释） | 归一层级 |
|---|---|---|---|
| `PM_MODE_NORMAL_SLEEP` | 0 | 普通睡眠（`pm_enter_normal_sleep()` → `sys_drv_enter_normal_sleep(0)`） | `VB_PM_LIGHT_SLEEP` |
| `PM_MODE_LOW_VOLTAGE` | 1 | 低电压睡眠：需 `PM_ENTER_LOW_VOL_MODULES_CONFIG` 中模块全部投票，SRAM 保持，唤醒后原地恢复并执行 exit 回调 | `VB_PM_STANDBY` |
| `PM_MODE_DEEP_SLEEP` | 2 | 深睡：需 `PM_ENTER_DEEP_SLEEP_MODULES_CONFIG`（BTSP/WIFIP_MAC/AUDP/VIDP）全部断电，进入后唤醒为掉电复位 | `VB_PM_DEEP_SLEEP` |
| `PM_MODE_SUPER_DEEP_SLEEP` | 3 | 超级深睡（`CONFIG_PM_SUPER_DEEP_SLEEP`）：`bk_misc_set_reset_reason(RESET_SOURCE_SUPER_DEEP)` 后进深睡，复位启动 | `VB_PM_DEEP_SLEEP` |
| `PM_MODE_FORCE_DEEP_SLEEP` | 4 | 强制深睡：`volc_rtc`/`beken_genie` 的 `ap_main.c:103` 在 `bk_enter_deepsleep()` 中 `bk_pm_ap_sleep_mode_set(PM_MODE_FORCE_DEEP_SLEEP)`，唤醒即冷启动 | `VB_PM_DEEP_SLEEP` |
| `PM_MODE_DEFAULT` | 5 | 平衡模式：满足低电压条件进 LOW_VOLTAGE，否则 NORMAL_SLEEP | 不作为 VB 模式；port 内部复位用 |

- `bk_pm_ap_sleep_mode_set(pm_sleep_mode_e)`（`pwr_clk.c:660`）：经 CP mailbox 发送 `PM_ENTER_DEEP_SLEEP_CMD` 并等 ACK；无对应 getter；`bk_pm_ap_sleep_mode_set(PM_MODE_DEFAULT)` 用于退出/复位模式。
- `pm_check_and_ctrl_sleep()`（`pm.c:216`）按 `s_pm_sleep_mode` 决定：NORMAL 直接浅睡；LOW_VOLTAGE 检查 `s_pm_sleeped_modules` 是否覆盖 `PM_ENTER_LOW_VOL_MODULES_CONFIG`，否则退化为 normal sleep；DEEP 检查 `s_pm_off_modules` 是否覆盖 `PM_ENTER_DEEP_SLEEP_MODULES_CONFIG`，否则退化 normal sleep；DEFAULT 满足低电压条件走 low voltage，否则 normal sleep。
- 常规入口：`bk_pm_enter_sleep()`（`pm.c:602`，调 `pm_management(0)`）或 `bk_pm_suppress_ticks_and_sleep(ticks)`（`pm.c:423`，tickless idle 用）；`pm_management` 开头检查 `s_pm_mcu_pm_state`，非 0 直接返回（`bk_pm_mcu_pm_ctrl(1)` 可关闭 MCU PM）。
- **自动睡眠问题**：BK 的 FreeRTOS tickless idle/空闲路径会调用上述入口；若不禁用，port 无法控制何时睡、睡多久、唤醒源。port 必须门控自动路径（如 `bk_pm_mcu_pm_ctrl(1)` 或应用层不调 `bk_pm_suppress_ticks_and_sleep`/挂起 tickless），只在 `enter` 内显式恢复并调用（见 §3/§9 与 §8 待核实）。

### 2.2 投票与进入（`pm.c`、`cli_pwr.c`）

| 行为 | API | 说明 |
|---|---|---|
| 低电压睡眠投票 | `bk_pm_module_vote_sleep_ctrl(module, sleep_state, sleep_time)` | `sleep_state`: 1 进入睡眠 / 0 退出；`sleep_time` 仅 `PM_SLEEP_MODULE_NAME_APP` 等可用于传 RTC 时间；经 CP mailbox 同步；`pm_sleep_vote_init()` 把 `PM_ENTER_LOW_VOL_MODULES_CONFIG` 中除 BTSP/WIFIP_MAC/APP 外全部投 1，APP 默认由应用显式投票 |
| 深睡电源投票 | `bk_pm_module_vote_power_ctrl(module, PM_POWER_MODULE_STATE_ON/OFF)` | 模块断电投票；`PM_ENTER_DEEP_SLEEP_MODULES_CONFIG` 模块全 OFF 才进 deep sleep |
| 关闭 MCU PM | `bk_pm_mcu_pm_ctrl(power_state)` | `0` 使能 PM，非 0 关闭（`pm_management` 直接返回） |
| 睡眠模式设置 | `bk_pm_ap_sleep_mode_set(mode)` | 经 CP 下发；`PM_MODE_LOW_VOLTAGE` 需配合 APP 投票后由 idle/显式入口进入；`PM_MODE_FORCE_DEEP_SLEEP` 直接强制深睡 |

### 2.3 唤醒源配置与读取

- `wakeup_source_t`（`ap/middleware/soc/bk7258_ap/hal/sys_types.h`）：
  `WAKEUP_SOURCE_INT_GPIO=0`、`RTC=1`、`WIFI=2`、`BT=3`、`USBPLUG=4`、`TOUCHED=5`、`NONE=6`。
  `pm.h` 别名：`PM_WAKEUP_SOURCE_INT_SYSTEM_WAKE = WAKEUP_SOURCE_INT_WIFI`（注释：BT 与 WIFI 同一 bit）；`PM_WAKEUP_SOURCE_INT_NONE`。
- `bk_pm_wakeup_source_set(source, void *param)`（`pm.c:554`）：`s_pm_wakeup_source |= 0x1 << source`；`param` 对 TOUCHED 保存 `touch_wakeup_param_t`；GPIO/RTC/SYSTEM_WAKE/USBPLUG 分支当前为空操作（真正配置要走下列专用接口 + CP mailbox）。

| 唤醒源 | 低电压（STANDBY） | 深睡（DEEP） | 关键 API |
|---|---|---|---|
| RTC（定时唤醒） | ✅ | ✅ | `bk_pm_ap_rtc_regsiter_wakeup(sleep_mode, pm_ap_rtc_info_t*)`（`period_tick` ms、`period_cnt` 次数，`0xffffffff` 永久；`period_cnt==0` 默认 1）→ 内部 `bk_pm_ap_rtc_wakeup_source_config` 经 CP 配置 + 注册 app 回调；`bk_pm_ap_rtc_unregsiter_wakeup(mode)`（`period_tick=PM_AP_RTC_UNREGISTER_PERIOD_TICK`）；底层 `pm_rtc_wakeup_config_t{rtc_period(ms), rtc_cnt}` |
| GPIO | ✅ | ✅ | `bk_gpio_register_wakeup_source(gpio_id, int_type)` + `bk_pm_wakeup_source_set(PM_WAKEUP_SOURCE_INT_GPIO, NULL)`（CLI 用法，`pm.c` 的 `pm_deep_sleep_process` 也会调 `pm_gpio_wakeup_deep_sleep()`）；或 `bk_pm_ap_gpio_wakeup_source_config(mode, source, pm_gpio_wakeup_config_t*)`（`gpio_id`/`int_type` 打包进 CP mailbox） |
| TOUCH | ✅ | ✅ | `bk_touch_register_touch_isr(mask, cb, arg)` + `bk_pm_wakeup_source_set(PM_WAKEUP_SOURCE_INT_TOUCHED, &touch_wakeup_param_t{touch_channel, isr_callback})` |
| USB 插入 | ✅（`wakeup_source_t` 有 `USBPLUG`，低电压路径经 CP） | ✅（reset reason `DEEPPS_USB`） | `bk_pm_wakeup_source_set(PM_WAKEUP_SOURCE_INT_USBPLUG, &usbplug_wakeup_param_t{isr_callback})` |
| WIFI / BT | ✅（`SYSTEM_WAKE`，`system_wakeup_param_t{wifi_bt_wakeup, sleep_time, isr_callback}`；BT/WiFi 在低电压下由 CP 保持） | ❌（`pm_deep_sleep_process` 不配 WiFi/BT，reset reason 无 WIFI/BT） | `bk_pm_wakeup_source_set(PM_WAKEUP_SOURCE_INT_SYSTEM_WAKE, &system_wakeup_param_t)`；源码注释「wifi and bt themselves not need set wakeup source when in voltage」（由 CP 侧维护，待核实） |

- 唤醒源读取：
  - 低电压唤醒后：`bk_pm_exit_low_vol_wakeup_source_get()`（经 mailbox 读 CP 记录的 `PM_CP_DATA_TYPE_EXIT_LOW_VOL_WAKEUP_SOURCE`）；
  - 深睡唤醒后：`bk_pm_deep_sleep_wakeup_source_get()`（CP 记录 `PM_CP_DATA_TYPE_DEEP_SLEEP_WAKEUP_SOURCE`，返回值同上枚举，`5=NONE` → 无法辨识）；
  - 掉电复位原因：`bk_misc_get_reset_reason()`；`system.h`：`RESET_SOURCE_DEEPPS_GPIO=0x3`、`RESET_SOURCE_DEEPPS_RTC=0x4`、`RESET_SOURCE_DEEPPS_USB=0x5`、`RESET_SOURCE_DEEPPS_TOUCH=0x6`、`RESET_SOURCE_FORCE_DEEPSLEEP=0x19`、`RESET_SOURCE_SUPER_DEEP`（`bk_pm` 内部设置）。
- 深睡流程（`pm_deep_sleep_process`，`pm.c:972`）：无条件调用 `pm_gpio_wakeup_deep_sleep()`；若 `s_pm_wakeup_source` 置位 RTC → `pm_rtc_wakeup_deep_sleep()`；置位 TOUCHED → `pm_touched_wakeup_deep_sleep()`；随后 `pm_enter_deep_sleep()` → `sys_drv_enter_deep_sleep()`。唤醒为系统复位，`ap_main` 从启动重跑（`cli_pwr.c` 注释「when wakeup from deep sleep, all thing initial」）。
- 回调注册：
  - `bk_pm_sleep_register_cb(PM_MODE_LOW_VOLTAGE, dev_id, enter_cfg, exit_cfg)`：设备级 enter/exit 回调（`pm_cb(uint64_t sleep_time, void *args)`），低电压进/出时按 dev_id 遍历调用；
  - `bk_pm_sleep_register_cb(PM_MODE_DEEP_SLEEP, dev_id, enter_cfg, exit_cfg)`：深睡 enter 回调，`exit_cfg->args` 当优先级（0..3），`dev_id < PM_DEV_ID_DEFAULT` 进优先级 0，其余 1；
  - `bk_pm_light_sleep_register_cb(enter, exit)`：普通/light sleep（需 `CONFIG_PM_LIGHT_SLEEP`，否则返回 `BK_ERR_NOT_SUPPORT`）；
  - 上述均在 `pm.c` / port 内部注册，不暴露到公共 `vb_pm_ops_t`。

#### 唤醒源归一（BK7258）

| 平台值/原因 | `VB_PM_WAKE_*` |
|---|---|
| `WAKEUP_SOURCE_INT_GPIO` / `RESET_SOURCE_DEEPPS_GPIO` | `VB_PM_WAKE_GPIO` |
| `WAKEUP_SOURCE_INT_RTC` / `RESET_SOURCE_DEEPPS_RTC` | `VB_PM_WAKE_RTC` |
| `WAKEUP_SOURCE_INT_WIFI`（`SYSTEM_WAKE`） | `VB_PM_WAKE_WIFI` |
| `WAKEUP_SOURCE_INT_BT` | `VB_PM_WAKE_BT` |
| `WAKEUP_SOURCE_INT_USBPLUG` / `RESET_SOURCE_DEEPPS_USB` | `VB_PM_WAKE_USB` |
| `WAKEUP_SOURCE_INT_TOUCHED` / `RESET_SOURCE_DEEPPS_TOUCH` | `VB_PM_WAKE_TOUCH` |
| `WAKEUP_SOURCE_INT_NONE`、`RESET_SOURCE_FORCE_DEEPSLEEP` 无法细分、未知复位源但确认来自深睡 | `VB_PM_WAKE_UNKNOWN` |
| 普通上电/按键复位/看门狗等非深睡复位 | `boot_wake = 0` |

### 2.4 BK7258 的 `get_info` 取值

| 字段 | 取值 |
|---|---|
| `mode_caps` | `(1<<LIGHT_SLEEP)|(1<<STANDBY)|(1<<DEEP_SLEEP)`（`CONFIG_PM_LIGHT_SLEEP`/`CONFIG_PM_SUPER_DEEP_SLEEP` 等按工程裁剪，port 以实际编译开关为准） |
| `wake_caps[LIGHT_SLEEP]` | `GPIO | RTC`（保守口径；normal sleep 下具体可用源随工程，见 §8） |
| `wake_caps[STANDBY]` | `GPIO | RTC | WIFI | BT | USB | TOUCH` |
| `wake_caps[DEEP_SLEEP]` | `GPIO | RTC | USB | TOUCH`（WiFi/BT 深睡唤醒无 reset source 且 `pm_deep_sleep_process` 未配置） |
| `wake_caps[RUN]` | `0` |
| `boot_wake` | `bk_misc_get_reset_reason()` ∈ `DEEPPS_*`（或 `SUPER_DEEP`/`FORCE_DEEP`）→ 用 `bk_pm_deep_sleep_wakeup_source_get()` 映射；`NONE` 或映射失败 → `VB_PM_WAKE_UNKNOWN`；非深睡复位 → `0` |

---

## 3. `vb_pm_ops_t` v0.5.0 逐函数映射

```c
typedef struct vb_pm_ops {
    int (*get_info)(void *ctx, vb_pm_info_t *out);
    int (*enter)(void *ctx, vb_pm_mode_t mode, uint32_t wake_mask,
                 uint32_t timeout_ms, uint32_t *out_wake);
} vb_pm_ops_t;
```

| 函数 | XR872 port 步骤（`xr-buddy/port/pm.c`） | BK7258 port 步骤（`bk-buddy/port/pm.c`） | 共同注意 |
|---|---|---|---|
| `get_info` | 填 `mode_caps`、`wake_caps[]`、`boot_wake`（冷启动唤醒判定待核实，无法判定=0） | 填 `mode_caps`、`wake_caps[]`、`boot_wake`（`bk_misc_get_reset_reason` + `bk_pm_deep_sleep_wakeup_source_get`） | 不阻塞、不分配内存、完整填 `out`；唤醒源用 `VB_PM_WAKE_*`，不泄漏 `PM_WAKEUP_SOURCE_*`/`PM_WAKEUP_SRC_*` |
| `enter(LIGHT_SLEEP)` | 1) 按 `wake_mask` 设/清唤醒源：RTC→`HAL_Wakeup_SetTimer_mS(timeout_ms)`（无 RTC 则 `HAL_Wakeup_ClrTimer`）；GPIO→按板级引脚表 `HAL_Wakeup_SetIO`/`ClrIO`；2) 确保设备 IRQ 唤醒配置（UART 等由 port 初始化时已配）；3) `pm_enter_mode(PM_MODE_SLEEP)`；4) `HAL_Wakeup_GetEvent()` 映射写 `*out_wake` | 1) 门控已关闭自动睡眠；2) 配置 RTC（`bk_pm_ap_rtc_regsiter_wakeup(LOW_VOLTAGE? 不用于 normal)`）；3) `bk_pm_mcu_pm_ctrl(0)` 放开 PM；`bk_pm_ap_sleep_mode_set(PM_MODE_NORMAL_SLEEP)`；调用 `bk_pm_enter_sleep()` 触发一次状态机进入；4) 读 `bk_pm_exit_low_vol_wakeup_source_get()` 或 CP 返回；5) 恢复门控。normal sleep 唤醒源有限，若工程只支持 RTC/GPIO 则按 `wake_caps[LIGHT_SLEEP]` 声明 | 同步阻塞至唤醒；不调用 `vb_ota`/重启；不改变 Wi-Fi/音频状态；失败返回 `VB_ERR_*` |
| `enter(STANDBY)` | 1) 同 LIGHT 配置唤醒源（RTC/GPIO）；2) 若含 `WIFI`：检查 WLAN 已进入省电/保活前提（`wlan_set_ps_mode(1)` 由 wifi/网络层在持锁释放后调用，port 只检查并返回 `VB_ERR_STATE` 若未就绪）；3) `pm_enter_mode(PM_MODE_STANDBY)`；4) `HAL_Wakeup_GetEvent()` → `*out_wake`（`WKSEV`→`WIFI`） | 1) 配置 RTC（`bk_pm_ap_rtc_regsiter_wakeup(PM_MODE_LOW_VOLTAGE, &info)`，`period_tick=timeout_ms`，`period_cnt=0xffffffff` 或 1）；GPIO（`bk_gpio_register_wakeup_source`+`bk_pm_wakeup_source_set(GPIO,NULL)` 或 `bk_pm_ap_gpio_wakeup_source_config`）；WiFi/BT（`bk_pm_wakeup_source_set(SYSTEM_WAKE,&param)`，若 CP 已自维护可不设）；USB/TOUCH 同理；2) `bk_pm_module_vote_sleep_ctrl(PM_SLEEP_MODULE_NAME_APP, 1, timeout_ms)`（及 `PM_MODE_DEFAULT`/`LOW_VOLTAGE` 设置）；3) 触发进入（`bk_pm_enter_sleep()` 或设置模式后等待 idle 进入，见 §8）；4) 唤醒返回后 `bk_pm_module_vote_sleep_ctrl(APP, 0, 0)`、`bk_pm_ap_sleep_mode_set(PM_MODE_DEFAULT)`、`bk_pm_ap_rtc_unregsiter_wakeup`；5) `bk_pm_exit_low_vol_wakeup_source_get()` → `*out_wake` | 不加 `timeout_ms` 到非 RTC 位；进入前完整重配本次唤醒源（上次配置可能残留） |
| `enter(DEEP_SLEEP)` | 1) 配置 RTC（`HAL_Wakeup_SetTimer_mS(timeout_ms)`，必须）与 GPIO；2) `pm_enter_mode(PM_MODE_HIBERNATION)` → **不返回**（硬件冷复位）；3) 仅进入失败（参数/平台配置不支持）返回负值 | 1) 配置 RTC（`bk_pm_ap_rtc_regsiter_wakeup(PM_MODE_DEEP_SLEEP, &info)`）；GPIO（`bk_gpio_register_wakeup_source` + `bk_pm_wakeup_source_set(GPIO,NULL)`）；TOUCH/USB；不可含 WIFI/BT；2) `bk_pm_ap_sleep_mode_set(PM_MODE_DEEP_SLEEP)` 或 `PM_MODE_FORCE_DEEP_SLEEP`（与 `volc_rtc` 参考工程一致）；**不返回**，醒来为复位；3) 进入失败返回负值 | 深睡不返回；host mock 用 `VB_OK + *out_wake=0` 表示已接受进入（见 §4）；不要在此路径写 NVM/OTA 标志 |
| 不提供 | ~~`set_mode` / `get_mode` / `sleep_prepare` / `wake_restore`~~ | 同左 | 模式由 SM 决定；驱动挂起在 port 内通过 `pm_register_ops` / `bk_pm_sleep_register_cb` 注册；业务挂起由上层锁/状态完成 |

### 3.1 错误码翻译（port 内完成）

| 场景 | 返回 |
|---|---|
| `mode == VB_PM_RUN`/越界、`wake_mask == 0`、含 `VB_PM_WAKE_UNKNOWN` 或未定义位、含 RTC 但 `timeout_ms == 0`、不含 RTC 但 `timeout_ms != 0` | `VB_ERR_INVALID_ARG`（SM 先行校验，port 仍须防御） |
| 平台不支持该模式 / 该模式下不支持某唤醒源（XR LIGHT+WIFI、XR DEEP+USB、BK DEEP+WIFI 等） | `VB_ERR_NOT_SUPPORTED` |
| 平台超出范围（XR 定时器低于最小值/超最大值、IO 数量/引脚不可用） | `VB_ERR_INVALID_ARG`（文档化边界；`wake_caps` 只声明源类型） |
| 进入/退出回调失败、平台 API 返回错误、进入时 WLAN 未就绪 | `VB_ERR_IO` / `VB_ERR_STATE` / `VB_ERR_NOT_READY`（port 翻译，不泄漏 `BK_FAIL`/`OTA_*`/负 errno） |

---

## 4. 启动态、运行态与深睡语义（`vb_pm_mode_t` vs `vb_pm_sm_state_t`）

| 场景 | 平台实际行为 | SM 表现 |
|---|---|---|
| `init` 正常上电 | `get_info().boot_wake == 0` | `state=RUN`，`boot_wake=0`，不产生事件 |
| 深睡后冷启动（XR HIBERNATION / BK DEEP/SUPER/FORCE） | 复位重启，RAM 不保留；BK 可读 reset reason + wake source；XR 判定待核实 | `init` 调 `get_info`：`boot_wake` 非 0 → `vb_pm_sm_boot_wake()` 返回，`stats.boot_wakes++`，**不上报 `VB_EVENT_PM_WAKE`**（避免初始化阶段丢事件，调用方须主动查询） |
| `sleep(LIGHT_SLEEP/STANDBY)` 成功 | 原地恢复，`out_wake` 非 0 | 返回 `VB_OK`；`last_wake`/`out_wake` 更新；`VB_EVENT_PM_WAKE` 携带位图；`state` 回到 `RUN` |
| `sleep(DEEP_SLEEP)` 真机成功 | 掉电复位，不返回 | 代码不返回；下次启动走上一行「深睡后冷启动」 |
| `sleep(DEEP_SLEEP)` host mock 成功 | 模拟「已接受进入、等待复位」：返回 `VB_OK` 且 `*out_wake = 0` | `stats.deep_entries++`、`state=SLEEPING`、无事件；`vb_host_pm_simulate_boot()` 后重新 `init` 覆盖冷启动路径 |
| `sleep(DEEP_SLEEP)` 平台未复位而返回唤醒 | 返回 `VB_OK` 且 `*out_wake != 0` | 按原地唤醒处理：回 `RUN`、上报 `VB_EVENT_PM_WAKE`、`stats.wake_events++` |
| 进入失败 | 返回负错误码 | 回 `RUN`、`stats.enter_failures++`、不产生事件、`out_wake=0`；调用方可重试/降级到更浅模式（策略在调用方） |
| 原地唤醒但 `out_wake == 0` | port 违反约定（未填唤醒源） | SM 防御性归为 `VB_PM_WAKE_UNKNOWN`，`stats.wake_unknown++`，仍上报事件 |
| 休眠锁非 0 时请求睡眠 | port 不被调用 | 返回 `VB_ERR_BUSY`，`stats.blocked_by_lock++` |
| 模式/唤醒源不在 `mode_caps`/`wake_caps[mode]` | port 不被调用 | 返回 `VB_ERR_NOT_SUPPORTED` |
| 参数非法（模式非三层、`wake_mask` 为空/含 `UNKNOWN`/未定义位、`timeout_ms` 与 RTC 位不配对） | port 不被调用 | 返回 `VB_ERR_INVALID_ARG`，`out_wake=0`，无事件（参数校验先于状态/锁/能力校验） |

> `vb_pm_info_t.boot_wake` 语义：`0` = 非深睡冷启动（或平台无法判定）；非 0 = 判定为深睡冷启动，值为 `VB_PM_WAKE_*` 位图（判不出具体源时 `VB_PM_WAKE_UNKNOWN`）。

---

## 5. 职责边界：port vs `vb_pm_sm` vs 上层

| 关注点 | port（`port/pm.c`） | `vb_pm_sm` | 上层（应用/WiFi/OTA/Cloud） |
|---|---|---|---|
| 模式能力、各模式可用唤醒源、启动唤醒原因 | ✅ 如实上报 | 缓存、校验、暴露 | 查询 |
| 配置唤醒定时器/IO/引脚、时钟/电源域进出 | ✅ | ❌ | ❌ |
| 驱动级 suspend/resume 回调注册（XR `pm_register_ops`、BK `bk_pm_sleep_register_cb`） | ✅ 在 port 初始化时注册 | ❌ | ❌ |
| 何时可睡（OTA 进行中、播放/录音、云端会话、上传下载） | ❌ | ✅ 休眠锁位图（调用方置/清） | ✅ 置位/清位 |
| 参数校验/能力校验/锁检查/统计/事件 | ❌ | ✅ | 订阅事件 |
| 唤醒源归一与事件 `VB_EVENT_PM_WAKE` | 原始位图→`VB_PM_WAKE_*` | 归一 `UNKNOWN`、上报、更新 `last_wake` | 读取 `out_wake` 或事件 |
| 关闭/门控平台自动睡眠（tickless/idle hook） | ✅ 必须（否则绕过 SM） | ❌ | ❌ |
| 深睡后业务恢复（重连 Wi-Fi、重建会话） | ❌ | ❌（只给 `boot_wake`） | ✅ 启动流程按 `boot_wake` 决定恢复/重连 |
| 低电/充电/温度门限、Wi-Fi DTIM/TWT | 硬件门限可读，策略不在本版 | ❌ | ✅ / `vb_wifi` |

---

## 6. v0.5.0 契约修订记录（相对 v0.1.0 初版）

1. **模式对齐**：`vb_pm_mode_t` 从 `RUN/STANDBY/DEEP_SLEEP/SHUTDOWN` 改为 `RUN/LIGHT_SLEEP/STANDBY/DEEP_SLEEP`，三层与两颗芯片的 `suspend_state_t` / `pm_sleep_mode_e` 一一对应；删除 `SHUTDOWN`（两平台均无独立关机 API，Hibernation/Deep 即最低可编程档，唤醒=冷启动）。
2. **ops 重塑**：删除 `set_mode`/`get_mode`/`sleep_prepare`/`wake_restore`，替换为 `get_info`（能力 + `wake_caps[3]` + `boot_wake`）与 `enter(mode, wake_mask, timeout_ms, out_wake)`。理由：XR `pm_enter_mode` 是一次性同步「配唤醒源→进入→返回」；BK 自动睡眠/投票模型下 port 需在单次调用内完成配源、投票、进入与恢复；旧 `sleep_prepare/wake_restore` 把业务策略误放进 port 且无法表达唤醒源配置。
3. **唤醒源位图**：新增 `USB/TOUCH/BT/UNKNOWN`，删除 `VOICE`（两芯片 PM 无原生语音唤醒源；本地 KWS/Codec 中断由板级映射到 GPIO 唤醒）；`VB_PM_WAKE_ALL` / `VB_PM_WAKE_SELECTABLE`（请求不得含 `UNKNOWN`）。
4. **分层语义明确**：`LIGHT_SLEEP/STANDBY` 原地恢复并返回唤醒源；`DEEP_SLEEP` 成功后不返回（冷复位），启动时由 `get_info().boot_wake` 读取；host mock 用 `VB_OK + out_wake=0` 表达「已接受进入、复位随后发生」。
5. **新增 `vb_pm_sm`**：负责校验、休眠锁（`lock_mask`）、调用 `enter`、唤醒事件 `VB_EVENT_PM_WAKE`（data=`const uint32_t*` 位图）、`boot_wake`/`last_wake` 访问器与统计；init 不补发事件。
6. **职责写入约束**：port 必须门控平台自动睡眠（XR tickless/FreeRTOS idle hook、BK `bk_pm_suppress_ticks_and_sleep`/idle 路径），否则 SM 不是唯一睡眠决策者。
7. **端口实现可选**：`vb_pm_ops_t` 两个函数均为必需；`on_event` 可为 NULL。
8. **参数约束与归一**：`timeout_ms` 只随 `VB_PM_WAKE_RTC` 出现（含 RTC 必须 >0、不含 RTC 必须为 0），SM 成对校验；`init` 缓存 `mode_caps`/`wake_caps` 时裁掉 RUN 位与未定义源位，`boot_wake`/`enter` 返回的 `out_wake` 只保留 `VB_PM_WAKE_SELECTABLE` 已定义位，无可辨识位归一为 `VB_PM_WAKE_UNKNOWN`。

---

## 7. 不进入最小契约的平台特性

| 特性 | XR872 | BK7258 | 处理方式 |
|---|---|---|---|
| DVFS/调频 | 无对应公开 API（固定/板级） | `bk_pm_module_vote_cpu_freq(dev, freq)`、26M..480M、`bk_pm_current_max_cpu_freq_get` | 不在 v0.5.0；后续可作 `vb_pm` 扩展命令或独立 ops |
| 供电/电压档位 | LDO 1.4–3.6V、外置 DCDC（PA23/DCXO） | `bk_pm_lp_vol_set`、RF TX/RX 电压、PMU/DCDC | 板级 config |
| SRAM retention 选择 | `pm_standby_sram_retention_only(sramN)` | 深睡/低电压自动保持策略内部 | 板级 config，不进统一 API |
| 唤醒 IO 去抖/上拉 | `HAL_PRCM_SetWakeupDebClk*`、`SetWakeupIOxDeb*` | GPIO 内部配置 | port/config |
| 普通设备中断唤醒 | `HAL_UART_SetBypassPmMode(PM_SUPPORT_SLEEP)`、ADC 按键 | normal sleep 下设备 IRQ 由各驱动 | port 初始化配置；位图不单列 |
| 触摸/超级深睡变体 | 无 | `bk_touch_*`、`PM_MODE_SUPER_DEEP_SLEEP`、`bk_pm_ap_*` 内部接口 | `VB_PM_DEEP_SLEEP` 吸收；封装在 port |
| 关机/断电 | 无（Hibernation 最低） | 无（FORCE_DEEP/SUPER 为最低，非真关机） | 不作为模式；电池供电产品可外接硬件断电，属板级 |
| 低电/充电管理 | AUXADC/PMU 寄存器 | `sys_pm_*`/充电模块 | 应用/后续 power policy |
| Wi-Fi 省电（DTIM/TWT） | `wlan_set_ps_mode`、`PRJCONF_NET_PM_EN` | `bk_wifi_twt_*`、`bk_wifi_sta_pm_enable` | 归 `vb_wifi`/上层，PM 只负责睡眠进入 |
| 音频播控休眠 | 进休眠前关 Cedarx（指南 §5.5.2） | AUDP 投票/回调 | 上层持锁/port 回调 |

---

## 8. 待实机核实（不得写进契约假设）

- **XR872 HIBERNATION 冷启动后能否读到唤醒源**：`pm_hibernation()` 进 `PM_REBOOT()`，应用从冷复位启动；`HAL_Wakeup_GetEvent()` 的 PRCM 寄存器在掉电域是否保留、能否区分「深睡唤醒」与「上电/看门狗复位」未实测 → port 暂无法区分时 `boot_wake=0`。
- **XR872 唤醒定时器范围**：指南写最短 1s、最大约 67108s；`hal_wakeup.h` 写 `WAKEUP_TIMER_MIN_TIME=10ms`、`count_32k` 上限 2^31-1。实际可用下限/上限及与 32K 时钟源的关系待实测。
- **XR872 WLAN 唤醒前置条件**：STANDBY 下 `PRJCONF_NET_PM_EN=1` + `wlan_set_ps_mode(netif,1)` + `pm_set_sync_magic()` 的完整顺序与是否需要 `HAL_PRCM_AllowCPUNDeepSleep()`，以及 `WKSEV` 是否只代表 WLAN。
- **XR872 `PM_MODE_SLEEP` 设备 IRQ 唤醒**：UART/ADC 按键配置后是否稳定唤醒、与 tickless idle 并用时的行为。
- **BK7258 直接触发与自动睡眠**：`bk_pm_enter_sleep()` 在任务上下文直接调用的阻塞/返回行为；`bk_pm_ap_sleep_mode_set(PM_MODE_LOW_VOLTAGE/DEEP_SLEEP)` 是立即触发还是仅设模式等待 idle；`PM_MODE_FORCE_DEEP_SLEEP` 与其他深睡模式的功耗/时序差别。
- **BK7258 投票与超时**：`bk_pm_module_vote_sleep_ctrl(APP,1,sleep_time)` 的 `sleep_time` 单位/是否自动唤醒及与 `bk_pm_ap_rtc_regsiter_wakeup` 的覆盖关系；`pm_sleep_vote_init()` 后哪些模块默认投 1。
- **BK7258 唤醒源配置接口分工**：`bk_pm_wakeup_source_set` 只置 `s_pm_wakeup_source`，RTC/GPIO 真正下发 CP 的接口（`bk_pm_ap_rtc_regsiter_wakeup`、`bk_gpio_register_wakeup_source`、`bk_pm_ap_gpio_wakeup_source_config`、`bk_pm_ap_rtc_wakeup_source_config`）在不同模式下的必需组合；`rtc_period` 单位（头注释 ms vs 实际 tick）与最小值。
- **BK7258 深睡唤醒读取**：`bk_pm_deep_sleep_wakeup_source_get()` 在复位后调用是否有效（依赖 CP mailbox/AON 数据保留）；`RESET_SOURCE_FORCE_DEEPSLEEP` 下能否拿到具体源；`SUPER_DEEP` 的 reset reason 值。
- **BK7258 normal sleep 唤醒源**：`CONFIG_PM_LIGHT_SLEEP` 下 `bk_pm_light_sleep_register_cb` 与可唤醒中断集合；`wake_caps[LIGHT_SLEEP]` 的准确值。
- **实测功耗**：XR872 三种模式与 BK7258 normal/low voltage/deep/super 在 voice-buddy 板级（Wi-Fi 关联/DTIM、音频 Codec 关闭）下的实测电流、唤醒时延，用于校准产品策略。

---

## 9. port 实现检查清单

- [ ] port 初始化时关闭/门控平台自动睡眠入口（XR tickless idle hook、BK idle/`bk_pm_suppress_ticks_and_sleep`），所有睡眠只由 `vb_pm_ops.enter` 发起
- [ ] `get_info` 完整填 `mode_caps`、`wake_caps[LIGHT_STANDBY_DEEP]`、`boot_wake`，不分配内存、不阻塞；`wake_caps[RUN]=0`
- [ ] `enter` 每次按 `wake_mask`/`timeout_ms` **完整**配置本次唤醒源（XR 定时器每次重设；BK RTC/GPIO 注册与注销成对），不沿用上次状态
- [ ] `enter(LIGHT_SLEEP/STANDBY)` 成功返回 `VB_OK` 且 `*out_wake != 0`（无法辨识置 `UNKNOWN`）；失败返回负错误码、`*out_wake=0`
- [ ] `enter(DEEP_SLEEP)` 配置 RTC/GPIO（BK 另可 TOUCH/USB）后进入并复位；不写入 OTA/Flash 标志（交 OTA 模块）；进入失败返回错误
- [ ] 不把 `PM_WAKEUP_SRC_*`/`WAKEUP_SOURCE_INT_*`/`PM_MODE_*`/`BK_FAIL` 泄漏出 port；全部翻译为 `VB_PM_WAKE_*`/`VB_ERR_*`
- [ ] 驱动级 suspend/resume 在 port 内注册（XR `pm_register_ops`；BK `bk_pm_sleep_register_cb` / `bk_pm_light_sleep_register_cb`），回调内不阻塞、不调用 `vb_ota_sm`/云端
- [ ] STANDBY+WIFI 时检查 WLAN 保活前提（XR `wlan_set_ps_mode` 已置 1 / BK TWT 或 CP 保持），不满足返回 `VB_ERR_STATE` 而非硬睡
- [ ] `enter` 不在 ISR 调用；唤醒返回后恢复关键时钟/串口/日志 sink（参考 XR `pm_low_voltage_bsp_restore`、BK `pm_low_voltage_resource_restore`）
- [ ] 在 host-buddy `tests/test_pm_sm.c` 等价用例（XR/BK 双 profile、锁阻塞、深睡冷启动 `boot_wake`、无效/不支持组合）上先跑通，再上真机做功耗与唤醒矩阵

> host 回归现状（2026-12-26）：`make -C products/host-buddy test` 的 `tests/test_pm_sm.c` 覆盖上述等价用例并通过（`pm_mock` 含 XR 型、BK 型与仅 LIGHT_SLEEP 裁剪 profile；`vb_host_pm_simulate_cold_boot` 模拟深睡冷启动 `boot_wake`；ARM GCC `-mcpu=cortex-m33 -Werror` 编译 `vb_pm_sm.c` 通过）。其余清单项待 `products/xr-buddy/port/pm.c`、`products/bk-buddy/port/pm.c` 实现时逐项勾选。
