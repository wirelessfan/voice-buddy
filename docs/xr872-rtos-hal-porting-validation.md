# XR872 RTOS / HAL / Drivers 移植验证记录

对应任务书：`docs/xr872-rtos-hal-porting-plan.md`（2026-12-27）。本记录按阶段列出
SHA、环境、命令、退出码、日志/产物与结论。阶段状态：未开始 / 实现中 / host 已验 /
QEMU 已验 / 待样机验证 / 样机已验。

执行环境：Windows 10 + Git Bash；WSL Ubuntu 22.04（xpack GCC 10.3.1
`xpack-arm-none-eabi-gcc-10.3.1-2.1-linux-x64`，`/root/vb/xpack/bin`）；XR872 SDK
镜像 `https://gitee.com/matrix_python/xr872-vb.git` 提交 `6a3c5534e572caffc828bb3792bba8793b067fa4`；
Linux QEMU 来自 `wirelessfan/qemu-ext` 提交 `b7dc4cef09360358785e64c891db6525e6c793d5`
（WSL 构建 `/home/gtt/vb/qemu-ext/build/qemu-system-arm`）；ROM 取自
`tools/xr872-qemu-portable.zip`。当前分支 `main`。

## P0 基线复现与板级资源冻结 — 实现中 → host 已验

- 基线复现（WSL，提交 `31058b8` 上）：`qtest` 全量构建 rc=0（清理 Windows 遗留的
  `.o/.d` 后 `sdk-libs-clean sdk-libs` + `all`）；Linux QEMU 直连 18082 stub 网关
  `[qtest] net passed … irqs=59`、`EXITCODE=0`；`NETWORK_ONLY` qemu（text 92972）与
  hw（text 336100）构建 rc=0；`make -C sdk/common test` 6 项通过、
  `make -C products/xr-buddy/tests test` 通过。
- 新增 `products/xr-buddy/config/README.md`（板级资源清单 + 来源 + 未决项）与
  `board_resources.h`（引脚/时钟单一来源；每项注明来源）。未确认项集中列出：
  晶振起振裕量、QSPI 眼图、工厂 EQ、电源纹波、MIC/PA/AEC 实测、PROD 接口表。无猜测值。

## P1 RTOS / OSAL 补强 — host 已验 + QEMU 已验（提交 `dfde7b1`）

改动 `port/xr872_osal.c/.h`：
- `stack_bytes >= 512` 且 4 字节对齐、priority `0..6` 校验；
- 句柄带 4 位 generation：删除后旧句柄 `VB_ERR_INVALID_ARG`，即便槽位已复用；
- 超时映射：0 → `VB_ERR_BUSY`，有限 → `VB_ERR_TIMEOUT`，`OS_WAIT_FOREVER` 保持等待
  （SDK 对 mutex/queue 失败只报 `OS_FAIL`，按超时值区分）；
- `queue_delete` 先排空（SDK 拒绝删非空队列）；
- 任务删除先释放槽位再 `OS_ThreadDelete`；
- 定时器按整周期推进（相位保持）、漏拍合并、回调内 stop/delete 安全；32 位毫秒回绕；
- `heap_free_bytes` 保持 0（=不支持）；新增槽位统计与任务栈高水位读取。

验证：
| 命令 | 结果 |
|---|---|
| `make -C products/xr-buddy/tests CC=gcc test` | `PASS: shared XR872 WiFi port …`；`PASS: XR872 OSAL port (args, timeouts, stale handles, 100 rounds, timers, wrap, failures)`（`tests/fake_sdk_os.c` 模拟 SDK 返回值与失败注入） |
| QEMU guest（`qtest_osal.c`，真实 FreeRTOS） | `[qtest] osal: tick rate 1000 Hz, heap_free=0` → `[qtest] osal ok`；含任务自删除、sem/mutex/queue、定时器、100 轮 create/delete、句柄失效 |

未决：owner 网络阻塞时的 timer 实测延迟未量化（无硬实时承诺）。

## P2 BSP / 必要 drivers — QEMU 已验（提交 `d956442`）

- `VB_BOARD=dbg|prod|evb`（`config/board_<name>.mk`）：
  - `dbg`：`firmware/board/xr_buddy/board_config.c/.h` — 40 MHz HOSC、`PA_EN=PA15`、
    `PA23(TEST_PD)` 不驱动、SWD 关闭（PB02/03 留给 QSPI）、I2C0(PA19/20)、W25Q64 flash
    配置、内置 codec + PA switch；`__CONFIG_HOSC_TYPE` 与 profile 不一致时 `#error`。
  - `evb`：沿用 SDK `xr872_evb_ai`，24 MHz。
  - `prod`：`board_prod.h` 在接口表未冻结时 `#error`（实测编译按预期停下）。
- `VB_APP=bringup`（`app/bringup_main.c`、`app/bringup_probe.c`、`port/xr872_board.c/.h`）：
  LED、按键（30 ms 消抖 + 边沿 IRQ 锁存）、PA/TEST_PD 安全电平、reset source、可选 WDG
  复位测试；`prj_config.h` 的 `VB_APP_BRINGUP` 关掉 NET/SYS_CTRL。
- 构建目录按 `backend+app+board` 隔离（`.build-hw-bringup-DBG` 等），切换 profile 会重编。

| 命令（WSL） | 结果 |
|---|---|
| `... VB_BOARD=dbg VB_APP=bringup __CONFIG_ROM=y` | rc=0，text 17272 / data 1460 / bss 2304 |
| `... VB_BOARD=evb VB_APP=bringup` | rc=0，text 18220 |
| `... VB_BOARD=prod VB_APP=bringup` | 预期失败：`#error "XR-BUDDY-PROD interfaces are not frozen yet"` |
| `... VB_BOARD=dbg VB_APP=network __CONFIG_ROM=y` | rc=0，`vb_network.axf` text 335404 / bss 63232 |
| `... VB_BOARD=dbg VB_APP=bringup __CONFIG_XIP=y all image`（先 `__CONFIG_XIP=y sdk-libs`） | rc=0；`firmware/image/xr872/xr_system.img` 1,042,264 字节（app 16876、app_xip 2180、boot_40M 9944、wlan_bl 2288、wlan_fw 28560、wlan_sdd_40M 792） |
| QEMU 启动 `vb_bringup.axf`（DBG） | `[bringup] board=XR-BUDDY-DBG hosc=40 MHz`、`reset source=0x0`、`PA enable pin (PA15) level=0`、`TEST_PD pin (PA23) level=0`、3 键 `pressed=0 irqs=0`、`result=0` |

- 实机待验：引脚电平/时钟/Flash 80 MHz XIP/PA 时序/WDG 复位（QEMU 的 WDG 复位不写
  `CPU_RESET_SOURCE`，该位在 QEMU 为 0）。手册见 `products/xr-buddy/firmware/BOARD_BRINGUP.md`。
- 未做：PROD 板级表（硬件未设计）；I2C 传感器、ADC 电池检测、RTC/唤醒、I2S 外挂
  codec 不在本板 BOM，未接入（按任务书"无产品用途不强行接入"）。

## P3 音频 / AEC port — QEMU 已验（提交 `733f7c5`）

- `port/xr872_audio.c/.h`：在 `snd_pcm_open/read/write`（内置 codec + 环形 DMA）上实现
  `vb_audio_ops`：8/16 kHz 单声道 PCM16、10 ms 帧；采集 worker 以 20 ms 半缓冲
  `snd_pcm_read` 后拆成 10 ms 帧 → `on_frame`；`play_ref()` 锁存同一份样本为数字 AEC
  参考（`vb_aec.h` tee 契约）并排队给播放 worker 以整半缓冲 `snd_pcm_write`；`start`
  放宽 codec xrun 阈值、设 MIC/SPK 音量、起两个 worker；`stop` 置停止标志→有界等待
  （200 ms）→ 清理 worker 句柄（自删除后句柄仍有效，`OS_ThreadCreate` 会断言）→
  `snd_pcm_close`；统计 mic/play/ref 帧、丢帧、静音调用。音频路径初始化后无堆分配。
- 修复：`vb_xr872_audio_init` 不再读取旧内容（原先 `ctx->initialized` 检查导致未清零
  上下文的随机值被判已初始化）。
- 自检 `qemu/fw/qtest_audio_port.c`（QEMU 真实 codec，虚拟麦 1 kHz）：

| 项 | 结果（`/tmp/qtest5.out`，WSL） |
|---|---|
| 16 kHz 采集 → `vb_pipe` | `3200 samples, 1600 ADPCM bytes, 20 frames` |
| 数字参考 tee | `ref_copy` 与 `play_ref` 逐比特一致；`mic=20 play=2 ref=2`；错帧长 `INVALID_ARG`；未 start 时 `NOT_READY` 且 `play_muted=1` |
| 8 kHz | `800 samples, 400 ADPCM bytes` |
| 100 轮 start/stop | `100 start/stop rounds ok (200 frames)` |
| 整机 | `[qtest] audio-port ok`；`[qtest] passed (result 0x0)`、`EXITCODE=0` |

- **AEC 算法库核查结论**：`xr872-vb` 无可用 AEC/KWS 预编译库（`lib/` 仅有
  `libconsole.a` 等，`project/example/speech/AecAsr.c` 只有 `//TODO:add head file of aec
  algorithm` 占位）。因此**不注册 `VB_CAP_AEC`**，`xr872_aec.c` 未实现；`vb_aec_ops` 的
  `process` 可由 host 侧 `aec_mock.c` 联调，但不得宣称 AEC 已工作。
- 待样机验证：MIC 灵敏度/底噪、PA THD+N、AEC LPF、ERLE/双讲、声学延迟。

## P4 共用产品语音链路 — 未开始

接线 `audio → pipe → session → cloud audio source → voice_result` 与 TLS 传输未做；
`vb_cloud_ops.upload_audio` 尚无 XR872 lwIP/TLS 实现（当前 `xr872_network.c` 仅注入
osal/wifi/net）。后续按任务书 P4 执行。

## P5 PM / Flash / OTA — 未开始

`vb_pm_ops/vb_ota_ops` 未实现；XR872 契约为 `rollback_supported=false`；Flash 分区表
（`sdk_ref/docs/01_FLASH_LAYOUT.md`）与样机交叉确认后再开放写入。

## 本阶段未做/未验证（如实标注）

- 真板（EVT V2）尚未回板：所有硬件电平、晶振、Flash/XIP、WDG 复位、按键消抖、音频
  声学与 RF 均 **待样机验证**。
- `heap_free_bytes()` 仍为 0（ROM/newlib 无 free-size 查询）；任务栈高水位接口已提供
  （`vb_xr872_osal_task_stack_min_free`），未做运行期预算报告。
- P4/P5 未实施。

## 复现命令（本次实际执行）

```sh
# host（WSL）
make -C sdk/common CC=gcc AR=ar test
make -C products/xr-buddy/tests CC=gcc test
# 交叉编译（WSL，SDK=/root/vb/fwlinux/sdk CC=/root/vb/xpack/bin）
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC __CONFIG_ROM=y VB_BOARD=dbg VB_APP=bringup
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC __CONFIG_ROM=y VB_BOARD=evb VB_APP=bringup
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC __CONFIG_ROM=y VB_BOARD=dbg VB_APP=network
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC __CONFIG_XIP=y sdk-libs-clean sdk-libs
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC __CONFIG_ROM=y VB_BOARD=dbg VB_APP=bringup __CONFIG_XIP=y all image
make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH=$SDK CC_DIR=$CC -j8 all VB_NET_PORT=18082
# QEMU（Linux 版，WSL）
VB_GATEWAY_PORT=18082 VB_MODEL_MODE=echo VB_ASR_MODE=stub python3 products/linux-buddy/vps-gateway/voice_gateway.py &
QEMU_EXE=... ROM_FILE=... FW_AXF=products/xr-buddy/qemu/fw/gcc/vb_qemu.axf OUT_DIR=/tmp/run5 \
  RUN_TIMEOUT=180 PYTHON=python3 VB_QEMU_MOCK=0 bash products/xr-buddy/qemu/run-qtest.sh
# 部署状态机（含新的 port/sdk-common 固件判定）
bash products/linux-buddy/vps-gateway/tests/deploy_sim.sh     # 84 ok（WSL root）
```
