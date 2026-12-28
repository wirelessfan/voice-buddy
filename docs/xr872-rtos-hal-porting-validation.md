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

## P4 共用产品语音链路 — QEMU 已验（局部 host 已验）

### 公共层（`sdk/common/`，host 回归）

- `vb_http.c/.h`：HTTP/1.1 请求头（`/v1/audio` 全量 X-VB-* 头 + `Content-Length` + `Connection: close`；
  `/v1/chat` JSON 头）、`vb_http_audio_meta_valid()` 契约校验、响应解析（状态行/头/`Content-Length`、
  chunked 拒绝、`VB_ERR_NOT_READY` 部分头）、`vb_http_response_complete()`。
- `vb_cloud_http.c/.h`：一次同步 HTTP 事务（open→写头→源流式 body→收响应），响应暂存放在
  客户端结构体 `raw[6145]`（不进栈），整请求 `millis` 截止，`should_stop/stop_ctx` 协作取消。
- `vb_cloud_client.c/.h`：`vb_cloud_ops_t` 状态机——单上传槽位、元数据与 id 复制、exactly-once
  `done_cb`、取消（队列中/读取中/断连 → `VB_ERR_CANCELED`）、408 重试一次、502 退避（2×）重试一次、
  400/401/413/429 终结并回传 `VB_ERR_CLOUD_HTTP(status)`、`send/ping` 同步且与上传互斥。
- 新增 host 回归（WSL `make -C sdk/common CC=gcc AR=ar test` 全 PASS）：
  `test_http`、`test_cloud_http`、`test_cloud_client`（含 100 轮、取消/迟到响应、408/502 重试、
  URL/前缀/流式 body/截止时间/截断/过大回复）。

### XR872 port（`products/xr-buddy/port/`）

- `xr872_tls.c/.h`：`vb_http_transport_t` 的 TCP/`mbed TLS 2.16` 实现；socket 走共用
  `vb_net_ops`；TLS 用 `MBEDTLS_SSL_VERIFY_REQUIRED` + CA 链 + hostname/SNI；`mbed TLS` 通过
  `xr872_mbedtls_config.h`（ECDHE_RSA/ECDHE_ECDSA + AES-GCM/CBC + P-256/P-384、TLS1.2、4 KiB 记录）
  重建到 build-local `libvbmbedtls.a`（SDK 预编译库只有 RSA 密钥交换，现代反代不可用）；
  `mbedtls_hardware_poll` 走 `HAL_TRNG_Extract`+`OS_Rand32`；`mbedtls_platform_gmtime_r`
  用不依赖 libc 的 civil-from-days 实现（避免 newlib gmtime 拉入 tz/stdio/abort 桩）；
  SNTP `vb_xr872_tls_sync_time()` 校时。
- `xr872_cloud.c/.h`：`vb_cloud_ops_t` 端口——cloud worker 任务（12288 B 栈，`cloud_worker`）、
  wake semaphore、互斥锁、`vb_cloud_client_process()` 驱动、`vb_xr872_cloud_busy()`。
- `xr872_network.h/.c`：新增 `vb_xr872_network_init_extra()`，把 audio/cloud 等 hooks 合入同一次
  platform 注册（`xr872_voice.mk` 组合用）。

### 共用语音应用（`products/xr-buddy/app/`）

- `voice_app.c/.h`：audio worker `on_frame` → SPSC ring（50×160 样本）→ owner poll：`vb_pipe` VAD/端点/
  IMA ADPCM → `vb_session_submit_audio` → cloud source（ADPCM 缓冲 app 持有至完成）→ `voice_result`
  → `on_answer` → `vb_session_speak_done` → READY；`cloud_busy` 等待、cancel_every 注入、
  `target_answers` 停止条件。录音/播放内存：ADPCM 64 KB + ring 16 KB + pipe 约 11 KB。
- `voice_main.c`：HW/QEMU 同一入口：`platform_init` → cloud init → `network_init_extra` →
  Wi-Fi connect → SNTP（HTTPS）→ `vb_voice_app`；QEMU 自动触发（gap 10 ms），硬件用 TALK 键
  （`vb_board_keys_poll` 消抖边沿）。
- 配置：`qemu/fw/voice_config.h`（QEMU 默认 `http://10.0.2.2:18082`、`qemu-voice-0001`、100 轮）、
  `firmware/voice_config.h`（`voice_local.h` 注入 SSID/token/URL/CA，未提交）。
- `port/xr872_voice.mk`：`VB_APP=voice` 组合（公共层 + audio/tls/cloud/voice_app/voice_main +
  qemu 或 hw WLAN backend）；`qemu/fw/gcc/Makefile` 增加 mbedtls 重建、`VB_VOICE_*` 构建变量、
  `voice_ca_gen.h` 生成与 `vb_voice_config.stamp`（配置变化才重编 voice_main）。

### QEMU guest 验证（WSL，Linux QEMU `b7dc4ce`，SDK `6a3c553`，stub 网关 `VB_ASR_MODE=stub VB_MODEL_MODE=echo`）

| 项 | 命令 | 结果 |
|---|---|---|
| 交叉编译 `VB_APP=voice`（HTTP，`VB_VOICE_ROUNDS=100`） | `make -C products/xr-buddy/qemu/fw/gcc NETWORK_ONLY=y VB_APP=voice __CONFIG_ROM=y VB_VOICE_ROUNDS=100` | rc=0，text 187004 / data 1596 / bss 188280 |
| 100 轮闭环（虚拟麦 `hello_16k.pcm`） | `python3 products/xr-buddy/qemu/run-voice.py --mic-file products/xr-buddy/qemu/fixtures/hello_16k.pcm --timeout 480` | `answers=100 errors=6`，`result=0`；网关 100 个 `/v1/audio` 全 200；`frames_dropped=0`、`pipe_failures=0`；6 次短暂 `status=-7` 均在下一轮自动恢复（网关未收到对应请求） |
| 取消注入（每 3 次取消一次） | `VB_VOICE_ROUNDS=6 VB_VOICE_CANCEL_EVERY=3` + `run-voice.py` | `answers=6 canceled=2`，`cloud uploads=8 ok=6 canceled=2 fail=0`；网关看到被取消轮次因连接被中断以 400 收尾，不污染后续 |
| HTTPS 自签 CA/主机名 | `VB_VOICE_URL=https://10.0.2.2:18443/voice-buddy VB_VOICE_SERVER_NAME=voice-buddy.test VB_VOICE_CA_FILE=.../ca.pem VB_VOICE_NTP_SERVER=10.0.2.2` + `tls_gateway_proxy.py` + `sntp_stub.py` | `sntp rc=0 time_plausible=1`；3 轮全 200；`answers=3 errors=0` |
| 证书校验拒绝 | 同上但不带 `CA_FILE` | 每轮 `status=-4`（VERIFY_REQUIRED 失败），网关 0 请求 |
| 主机名不匹配拒绝 | 带正确 CA，`VB_VOICE_SERVER_NAME=wrong-name.test` | 每轮 `status=-7`（hostname 校验失败），网关 0 请求 |
| 断线重连（QMP link down/up） | `run-voice.py --down-after 5 --restore-after 8` | 断链当轮 `status=-6`，`wifi disconnected reason=4/6` → 恢复后 `wifi connected`，后续轮继续 `answer`，`result=0` |
| 硬件 DBG profile（XIP SDK 库隔离） | `make -C products/xr-buddy/firmware/gcc VB_APP=voice VB_BOARD=dbg __CONFIG_ROM=y __CONFIG_XIP=y VB_SDK_LIB_DIR=/root/vb/vbxip-libs` | rc=0，text 439748 / data 2408 / bss 172016，`vb_voice.axf` 5,240,744 B |
| 既有回归 | qtest `all`、`NETWORK_ONLY=y VB_APP=network`、`sdk/common test`、`xr-buddy/tests`、`host-buddy`、网关 7 项 unittest | 全部通过（qtest text 127140，network text 93368） |

- 评审修复（P0/P1，2026-12-28 二次提交）：`voice_main.c` 把 `vb_xr872_pm_init`/`vb_pm_sm_init`
  移到 `VB_VOICE_PM_LOCK_NET` 加锁之前（原先把加锁放在 `pm_sm.ops==NULL` 时静默返回）；
  `xr872_flash.c` 为 probe/read/erase/program 加 `HAL_Flash_Open/Close`（flash 设备互斥）；
  `xr872_ota.c` 修正 `layout_ok` 赋值（成功=1）、`golden_store` 拒绝超过单槽上限的镜像；
  NV 改为先写 payload 回读校验、最后写 header（与 golden 相同的提交顺序）；`write_region`
  要求 addr/len 4 KiB 对齐（不做部分扇区擦除）；`xr872_pm.c` 硬件 enter：失败时恢复 PA
  pinmux/电平，唤醒后先 `clear_sources()` 再恢复 PA/TALK pinmux，PA 电平用
  `VB_BOARD_PA_ON_LEVEL`、TALK 用 `VB_BOARD_KEY_TALK_PORT/PIN` 宏。回归：p5 自检
  `result=0`（新增 layout_ok、golden oversize、write_region 非对齐拒绝断言）、sleep
  voice `answers=2 pm_sleeps=701`、100 轮 `answers=100 result=0`、host 全过、HW DBG 交叉
  编译 rc=0。

- 真板项（HTTPS 对真实 VPS 域名、真实 AP/RF、SNTP 实际时延、MIC 声学、真实 ASR）**待样机验证 / 待真实云联调**；
  本地 HTTPS 仅证明证书链/主机名校验代码路径，不把自签证书写成公网验证通过。
- AEC 仍不注册；`vb_voice_app` 不依赖 `vb_aec_ops`（可选旁路）。
- `resolve()` 不重试 DNS（连接失败由 session 回 LISTEN，下一轮重试）；`xr872_net_lwip` 4 连接槽不变。

## P5 PM / Flash / OTA — QEMU 已验（PM 硬件 suspend 待样机验证）

新增 port：
- `port/xr872_flash.h/.c`：Flash 只读识别（JEDEC/容量/最小擦除，`min(SDK, 8 MiB)`
  可信容量，SDK 无 0xEF4017 条目回退 default 128 MB 的防御）、冻结 8 MB 布局常量
  （boot 32K / slot0 988K / sysinfo 4K / OTA cfg 4K / slot1 988K / scratch 64K /
  NV 2×4K / golden 1.875 MiB，见 `config/FLASH_LAYOUT.md`）、有界 read/erase/program、
  scratch 自检区、NV 双扇区 ping-pong（头 20B + CRC32 + seq，坏新扇区回退旧记录）、
  CRC32。
- `port/xr872_ota.h/.c`：`vb_ota_ops_t` v0.4.0（`begin`=`ota_push_init/start`；`write`
  =`ota_push_data`；`verify_and_switch`=`ota_push_finish`（`image_check_sections` +
  可选 `0x0055AAFF` verify data → `image_set_cfg`）+ 必调 `ota_push_stop`，失败 boot cfg
  不变；`confirm` 幂等 OK；`rollback`=NULL 且 `rollback_supported=false`；`abort`
  =`ota_push_stop`；`get_info` IDLE/`image_get_size()`）；`vb_xr872_ota_layout_check()`
  校验 boot header 与冻结几何；golden `store/info/restore`（CRC32 校验，经同一
  begin/write/verify 路径装回）；`ota_update_file/http_*` 桩避免拉入第二套
  HTTP/mbedTLS/FatFs。完整性 = SDK 16-bit 节校验和（无签名），下载通道需 HTTPS+令牌。
- `port/xr872_pm.h/.c`：`vb_pm_ops_t` v0.5.0（LIGHT→`PM_MODE_SLEEP`，STANDBY→
  `PM_MODE_STANDBY`，DEEP→`PM_MODE_HIBERNATION` 仅硬件 profile 声明；`HAL_Wakeup_SetIO`
  IO3=PA07 TALK、`HAL_Wakeup_SetTimer`、`HAL_Wakeup_ClrIO/ClrTimer` 每次完整重配；
  `HAL_Wakeup_GetEvent` 归一 GPIO/RTC/WIFI/UNKNOWN；`boot_wake=0` 待样机；硬件 enter
  先静音 PA、LIGHT 配 UART0 bypass、SDK suspend 回调停 codec/DMA，唤醒后恢复 PA
  输出/静音与 TALK EINT；STANDBY+WIFI 需 `vb_xr872_pm_wlan_ps_armed()`）。硬件构建
  定义强 `vPortSuppressTicksAndSleep()` 门控 tickless（`__CONFIG_ROM_FREERTOS=n` 源码
  重建 `libfreertos.a`）。
- `app/voice_main.c`：持 `vb_pm_sm` 休眠锁（CAPTURE/UPLOAD/NET 由状态机同步，
  OTA 位保留），READY 且无锁时 `idle_sleep` 走 `vb_pm_sm_sleep(LIGHT, RTC|GPIO, ms)`；
  QEMU 默认 `VB_VOICE_IDLE_SLEEP_MS=0`（PM 代码不进 QEMU 镜像以保 TLS 堆，PM
  QEMU 行为由 `VB_APP=p5` 自检覆盖；`VB_VOICE_IDLE_SLEEP_MS>0` 时 QEMU voice 也编译
  PM 集成）。
- `app/p5_main.c` + `port/xr872_p5.mk`（`VB_APP=p5`）+ `qemu/run-p5.py` +
  `qemu/tools/make_ota_fixture.py`：QEMU 8 MiB flash fixture 上的 P5 自检（Flash 识别/
  边界/scratch、NV ping-pong+损坏回退+CRC32 向量、OTA 布局/成功切换/坏镜像拒绝且
  cfg 不变/golden/`vb_ota_sm` ARMED+rollback 不支持、PM 能力/全部唤醒组合/参数拒绝/
  `vb_pm_sm` 锁阻塞与唤醒事件）。
- 构建：`qemu/fw/gcc/localconfig.mk` `__CONFIG_OTA=y`；硬件 profile（`VB_BOARD_DEFINE`）
  `__CONFIG_ROM_FREERTOS=n`；`qemu/fw/gcc/Makefile` `VB_APP=p5`、`VB_SDK_LIB_DIR` 对
  qtest/NETWORK_ONLY 生效、voice stamp 加 `VB_VOICE_IDLE_SLEEP_MS`/`VB_VOICE_TRIGGER_GAP_MS`。

### QEMU guest 验证（WSL，Linux QEMU `b7dc4ce`，SDK `6a3c553`，stub 网关）

| 项 | 命令 | 结果 |
|---|---|---|
| P5 自检（8 MiB flash fixture） | `python3 products/xr-buddy/qemu/run-p5.py --qemu $QEMU --rom $ROM --firmware products/xr-buddy/qemu/fw/gcc/vb_p5.axf` | `[p5] result=0`：flash jedec=000000(QEMU) cap=8 MiB erase=4096 writable=1；NV 回退、golden_restore rc=0；`vb_ota_sm armed, rollback_supported=false`；pm mode_caps=0x6 light/standby 0x3 boot=0、enters=4 fail=0、sm sleep=2 wake=2 blocked=1 |
| Voice 100 轮（PM 集成后） | `make ... VB_APP=voice VB_VOICE_ROUNDS=100` + `wsl_voice_run.sh` | `answers=100 errors=6 result=0`，`frames_dropped=0`、`pipe_failures=0`（`-7` 为已知短暂连接失败，下轮恢复） |
| 取消注入 每 3 次 | `VB_VOICE_ROUNDS=6 VB_VOICE_CANCEL_EVERY=3` | `answers=6 canceled=2`、`cloud uploads=8 ok=6 fail=0` |
| 休眠循环（READY 间隙） | `VB_VOICE_ROUNDS=2 VB_VOICE_IDLE_SLEEP_MS=50 VB_VOICE_TRIGGER_GAP_MS=5000` | `answers=2 result=0 pm_sleeps=616`，`wake=0x3`（QEMU 模拟 enter/返回与唤醒事件） |
| 硬件 DBG voice（XIP，含 PM 集成） | `make -C products/xr-buddy/firmware/gcc VB_APP=voice VB_BOARD=dbg __CONFIG_ROM=y __CONFIG_XIP=y VB_SDK_LIB_DIR=/root/vb/vbxip-libs-new` | rc=0，text 448396 / data 2416 / bss 172504（`vb_voice.axf`、`vb_voice_xip.bin`） |
| 既有回归 | qtest `all`、`VB_APP=p5`、`sdk/common test`、`xr-buddy/tests`、`host-buddy` | 全部通过（qtest text 127140，p5 58244，host-buddy PM/OTA SM 通过） |

- 硬件 PM suspend/唤醒源（`pm_enter_mode` 真进入、UART0 bypass、PA 静音、SDK suspend
  回调）、真实电流、唤醒稳定性、物理掉电恢复、`boot_wake` 判定：**待样机验证**。
- `vendor` FreeRTOS tickless 门控：硬件 profile 用源码 `libfreertos.a` 的强
  `vPortSuppressTicksAndSleep` 覆盖 weak 实现（`__CONFIG_ROM_FREERTOS=n`）；QEMU 保留
  ROM FreeRTOS（不跑真实 suspend，SRAM 容量有限）。
- HTTPS 自签 CA 回归需在未加 PM 集成的 QEMU 镜像上运行（PM+OTA 代码占 SRAM 堆致
  TLS 握手 heap 不足，见 §P4/已知限制）；最终树默认 `VB_VOICE_IDLE_SLEEP_MS=0` 且
  QEMU voice 不编译 flash/ota/pm 源码，100 轮与取消回归保持通过。

## WS 流式接入（Phase 3，QEMU 联合镜像已验）

分支 `feat/ws-streaming` 的 `vb_ws` / `vb_cloud_ws` / `vb_pipe_set_stream()` 200 ms
分片与网关 `/v1/ws` 直接复用（`git am` 补丁，不改公共层接口），本次只改
`products/xr-buddy/app/` 与构建接线：

- 编译期双模式（`port/xr872_voice.mk` `VB_VOICE_TRANSPORT=http|ws`，默认 `http`）：
  `VB_VOICE_TRANSPORT_WS_BUILD=1` 时 `voice_app` 的 `VB_VOICE_ADPCM_MAX` 从 64000
  压到 4096（省约 60 KiB SRAM），`vb_pipe_set_stream()` 以 200 ms 分片直接发
  `vb_cloud_ws_send_audio_chunk()`（8B 小端音频头 + FIRST/LAST），`last bytes`
  按分片累计；默认 HTTP 构建完全不变（64 KiB、8 s、`vb_session_submit_audio`）。
- `voice_app` 新增 WS 分支：`vb_cloud_ws_init/connect/start_turn/send_audio_chunk/
  end_turn/barge_in/poll/close`，回调 `on_play_flush`（先本地停播，再 `turn_id++`+
  发 `barge_in`）、`on_asr/on_llm/on_tts_start/on_tts_chunk/on_tts_end/on_turn_aborted/
  on_error`；下行 TTS 以 `vb_adpcm_decode` 解成 10 ms PCM 帧写入 `play_ref`；运行时
  `vb_voice_app_set_mode(http|ws)` 仅在 READY 边界生效（切 http 关闭 WS 并恢复
  `vb_session`；切 ws 释放 session 并启用流式回调），`vb_voice_app_barge_in()` 先
  flush/取消采集再触发 `vb_cloud_ws_barge_in()`；WS 模式下把 VAD `max_frames` 限制在
  4 KiB 缓冲可容纳范围，保证 `vb mode http` 回退时整句上传不会因缓冲溢出失败。
- `voice_main`：WS 构建新增 WSS/HTTPS（复用 `vb_xr872_tls_transport_ops()` +
  `vb_xr872_tls_set_ca`/SNTP，`ws_transport_ctx = &cloud.tls`）、UART0 非阻塞行命令
  `vb mode http|ws|status` / `vb bargein`（`vb_cloud_ws_parse_cmd`）、PM 集成
  （WS 构建默认编入 `xr872_pm.c`，`VB_VOICE_IDLE_SLEEP_MS>0` 时启用空闲休眠）以及
  `VB_VOICE_STORAGE_SELFTEST=1` 的同镜像 Flash/NV/scratch/OTA 自检
  （`[voice] storage ...` 行）。
- 构建/工具：`xr872_voice.mk` 增加 `VB_VOICE_TRANSPORT`/`VB_VOICE_STORAGE_SELFTEST`
  开关、WS 源（`vb_ws`、`vb_cloud_ws`、`xr872_flash`、`xr872_ota`）与 QEMU 全 0
  JEDEC 写许可（`-DVB_XR872_QEMU=1` 仅 QEMU 后端）；`qemu/fw/gcc/Makefile` 构建目录
  按 `-ws`/`-storage` 隔离、stamp 增加 transport/storage/reply-timeout；
  `voice_config.h` 两侧新增 `VB_VOICE_WS_REPLY_TIMEOUT_MS`；`tools/tls_gateway_proxy.py`
  支持 101 WebSocket 长连双向中继；新增 `qemu/run-voice-ws.py` 串口驱动回归；
  `.github/workflows/xr-buddy-qemu.yml` 增加 WS 联合镜像构建+回归 step。

### 验证（WSL，Linux QEMU `b7dc4ce`，SDK `6a3c553`）

| 项 | 命令 | 结果 |
|---|---|---|
| WS 联合镜像构建 | `VB_VOICE_TRANSPORT=ws VB_VOICE_STORAGE_SELFTEST=1 VB_VOICE_ROUNDS=6 VB_VOICE_TIMEOUT_MS=8000 VB_VOICE_URL=https://10.0.2.2:18443/voice-buddy VB_VOICE_SERVER_NAME=voice-buddy.test VB_VOICE_CA_FILE=.../ca.pem VB_VOICE_NTP_SERVER=10.0.2.2 VB_VOICE_TOKEN=wstoken` | rc=0，text 214116 / data 1600 / bss 138892（ADPCM 4 KiB 已生效；同镜像含 PM+Flash/OTA） |
| WS 联合回归（WSS+PM+OTA+命令+打断） | `python3 products/xr-buddy/qemu/run-voice-ws.py --qemu ... --rom ... --firmware .../vb_voice.axf --mic-file .../hello_16k.pcm --certs /root/vb/vbtest/certs --fixture /root/vb/p5/fixture.img --timeout 240` | `PASS`：`storage flash=0 cap=8388608 writable=1 layout=0 nv=0 scratch=0 ota_apply=0`；`sntp rc=0 time_plausible=1`；WS turn 1-2 完整回调；`vb mode status` `mode=ws connected=1 connects=1`；`vb bargein` → `play flush`+`turn aborted`+下一轮 `id=4`；`vb mode http` → HTTP 轮上传（cloud uploads 增加）；`vb mode ws` 重连 WS 轮 `id=5`、`id=6`；`summary answers=6 errors=0 canceled=0 captured=7 frames_dropped=0 pipe_failures=0 pm_sleeps=1054`；`cloud uploads=2 ok=2`；`ws chunks=13 connects=2 bargeins=1 tts_chunks=4 tts_bytes=640 stale_frames=1 stale_events=4`；`result=0` |
| HTTP 默认构建 100 轮 | `VB_APP=voice VB_VOICE_ROUNDS=100` + `run-voice.py` | `answers=100 errors=3 result=0`（重跑；此前 4），`cloud uploads=103 ok=100 fail=3`，网关 100 个 `/v1/audio` |
| HTTP 取消注入 每 3 次 | `VB_VOICE_ROUNDS=6 VB_VOICE_CANCEL_EVERY=3` | `answers=6 canceled=2`，`cloud uploads=8 ok=6 canceled=2 fail=0` |
| HTTP 模式 HTTPS 自签 | `VB_VOICE_URL=https://10.0.2.2:18443/voice-buddy VB_VOICE_SERVER_NAME=voice-buddy.test VB_VOICE_CA_FILE=... VB_VOICE_NTP_SERVER=10.0.2.2 VB_VOICE_ROUNDS=3` | `sntp rc=0 time_plausible=1`，`answers=3 errors=0` |
| P5 自检（回归） | `VB_APP=p5` + `run-p5.py` | `[p5] result=0`（flash/NV/OTA/golden/PM 全通过） |
| 硬件 DBG XIP 交叉编译（HTTP / WS） | `VB_BOARD=dbg VB_APP=voice __CONFIG_ROM=y __CONFIG_XIP=y VB_SDK_LIB_DIR=/root/vb/vbxip-libs-new`（WS 加 `VB_VOICE_TRANSPORT=ws`） | HTTP rc=0 text 448372 / data 2416 / bss 172264；WS rc=0 text 460252 / data 2416 / bss 122384（WS 模式省约 50 KiB SRAM） |
| host 回归 | `make -C sdk/common CC=gcc AR=ar test`、`make -C products/host-buddy test`、`make -C products/xr-buddy/tests CC=gcc test`、网关 `unittest discover` 7 项 | 全部 PASS |

- 待样机/待真实云：WS 真机 WSS 对公网 VPS（含 Caddy 反代 Upgrade）、真实 TTS 音频
  播放与打断延迟、AEC 双讲打断（L2/L3）仍未验证；QEMU TTS 下行仅 `tts_start` +
  占位 ADPCM chunk + `tts_end`（stub 网关），`play_ref` 通路已验证但扬声器声学待样机。
- 已知限制：WS 模式 `vb mode http` 回退时受 4 KiB ADPCM 缓冲限制，整句时长上限约
  0.5 s（由 VAD `max_frames` 夹紧为有界端点，不会溢出）；HTTP 默认构建不受影响。

## 本阶段未做/未验证（如实标注）

- 真板（EVT V2）尚未回板：所有硬件电平、晶振、Flash/XIP、WDG 复位、按键消抖、音频
  声学与 RF 均 **待样机验证**；`VB_APP=voice` 硬件只完成交叉编译，未上板。
- `heap_free_bytes()` 仍为 0（ROM/newlib 无 free-size 查询）；任务栈高水位接口已提供
  （`vb_xr872_osal_task_stack_min_free`），未做运行期预算报告。
- P5 硬件 suspend/唤醒、`boot_wake`、物理掉电恢复与真实电流待样机验证。
- 真实 VPS/ASR 语音联调未执行（本地仅 stub ASR/echo model）；HTTPS 仅有自签本地联调。

## 复现命令（本次实际执行）

```sh
# host（WSL）
make -C sdk/common CC=gcc AR=ar test
make -C products/xr-buddy/tests CC=gcc test
make -C products/host-buddy test
(cd products/linux-buddy/vps-gateway && python3 -m unittest discover -p 'test_*.py')
# 交叉编译（WSL，SDK=/root/vb/fwlinux/sdk CC=/root/vb/xpack/bin）
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC __CONFIG_ROM=y VB_BOARD=dbg VB_APP=bringup
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC __CONFIG_ROM=y VB_BOARD=evb VB_APP=bringup
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC __CONFIG_ROM=y VB_BOARD=dbg VB_APP=network
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC __CONFIG_XIP=y sdk-libs-clean sdk-libs
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC __CONFIG_ROM=y VB_BOARD=dbg VB_APP=bringup __CONFIG_XIP=y all image
make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH=$SDK CC_DIR=$CC -j8 all VB_NET_PORT=18082
# P4 voice app（QEMU，HTTP 100 轮；stub 网关先行启动）
make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH=$SDK CC_DIR=$CC NETWORK_ONLY=y VB_APP=voice \
  __CONFIG_ROM=y -j8 all VB_NET_PORT=18082 VB_VOICE_ROUNDS=100
VB_GATEWAY_PORT=18082 VB_MODEL_MODE=echo VB_ASR_MODE=stub python3 products/linux-buddy/vps-gateway/voice_gateway.py &
python3 products/xr-buddy/qemu/run-voice.py --qemu $QEMU --rom $ROM \
  --firmware products/xr-buddy/qemu/fw/gcc/vb_voice.axf \
  --mic-file products/xr-buddy/qemu/fixtures/hello_16k.pcm --timeout 480
# P4 HTTPS 本地联调（自签 CA；tls_gateway_proxy.py 18443 -> 18082，sntp_stub.py 123）
bash products/xr-buddy/qemu/tools/make_tls_certs.sh /tmp/certs voice-buddy.test
python3 products/xr-buddy/qemu/tools/tls_gateway_proxy.py 18443 18082 /tmp/certs/server.pem /tmp/certs/server.key &
python3 products/xr-buddy/qemu/tools/sntp_stub.py 123 &
make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH=$SDK CC_DIR=$CC NETWORK_ONLY=y VB_APP=voice __CONFIG_ROM=y \
  VB_VOICE_ROUNDS=3 VB_VOICE_URL=https://10.0.2.2:18443/voice-buddy VB_VOICE_SERVER_NAME=voice-buddy.test \
  VB_VOICE_CA_FILE=/tmp/certs/ca.pem VB_VOICE_NTP_SERVER=10.0.2.2 -j8 all VB_NET_PORT=18082
# 硬件 DBG voice（XIP 库隔离在 /root/vb/vbxip-libs）
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC VB_APP=voice VB_BOARD=dbg __CONFIG_ROM=y \
  __CONFIG_XIP=y VB_SDK_LIB_DIR=/root/vb/vbxip-libs -j8 all VB_NET_PORT=18082 VB_VOICE_ROUNDS=0
# QEMU（Linux 版，WSL）qtest
QEMU_EXE=... ROM_FILE=... FW_AXF=products/xr-buddy/qemu/fw/gcc/vb_qemu.axf OUT_DIR=/tmp/run5 \
  RUN_TIMEOUT=180 PYTHON=python3 VB_QEMU_MOCK=0 bash products/xr-buddy/qemu/run-qtest.sh
# 部署状态机（含新的 port/sdk-common 固件判定）
bash products/linux-buddy/vps-gateway/tests/deploy_sim.sh     # 84 ok（WSL root）
# P5 复现命令
make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH=$SDK CC_DIR=$CC VB_SDK_LIB_DIR=$LIBS -j8 all VB_NET_PORT=18082   # qtest
make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH=$SDK CC_DIR=$CC NETWORK_ONLY=y VB_APP=p5 __CONFIG_ROM=y VB_SDK_LIB_DIR=$LIBS -j8 all
python3 products/xr-buddy/qemu/run-p5.py --qemu $QEMU --rom $ROM --firmware products/xr-buddy/qemu/fw/gcc/vb_p5.axf
make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH=$SDK CC_DIR=$CC NETWORK_ONLY=y VB_APP=voice __CONFIG_ROM=y \
  VB_SDK_LIB_DIR=$LIBS -j8 all VB_NET_PORT=18082 VB_VOICE_ROUNDS=2 VB_VOICE_IDLE_SLEEP_MS=50 VB_VOICE_TRIGGER_GAP_MS=5000
make -C products/xr-buddy/firmware/gcc ROOT_PATH=$SDK CC_DIR=$CC VB_APP=voice VB_BOARD=dbg __CONFIG_ROM=y \
  __CONFIG_XIP=y VB_SDK_LIB_DIR=$XIPLIBS __CONFIG_ROM_FREERTOS=n __CONFIG_OTA=y -j8 all VB_NET_PORT=18082 VB_VOICE_ROUNDS=0
```
