# XR872 RTOS / HAL / Drivers 移植任务书（交 DeepSeek 实施）

日期：2026-12-27。代码核查基线：`main @ 16aab7b3ad5027747991b3232cb2f282dc94bd1c`。

状态：任务书已编制，以下阶段尚未因本文发布而完成。实施人：DeepSeek；验收依据为源码、构建日志、QEMU 日志与后续样机记录。

## 1. 目标与当前判断

为 XR872 板子回板准备一套可运行的底层 port：复用 XRadio SDK 的启动代码、FreeRTOS、OS 包装层和 HAL，在 voice-buddy 中补齐 OSAL 语义、目标板 BSP、必要驱动、音频和产品应用接线。同一份公共层与核心应用同时支持 HW 和 QEMU，由构建组合选择板级资源及底层 backend。

当前已经具备“真实 RTOS + 网络 port 的 bring-up 基础”，尚未达到“目标板完整软件适配”。不能按文件数量估算完成百分比，也不能把 `xr872_port.c` 中的函数表转发视为具体驱动已实现。

| 层次 | 当前源码证据 | 完成程度与缺口 |
|---|---|---|
| 启动 / RTOS | `app/network_main.c` 调用 SDK `platform_init()`；`port/xr872_osal.c` 调用 `OS_Thread*`、mutex、semaphore、queue | 已复用 vendor FreeRTOS；需要补强并发、对象生命周期、时间与资源统计，尚未完成 RTOS port 验收 |
| OSAL timer | `port/xr872_osal.h/.c` 的 `vb_xr872_osal_poll()` | 已有 owner task 轮询定时器；owner 阻塞会延迟 timer，必须明确执行模型并解决与网络/音频阻塞的冲突 |
| WiFi | `port/xr872_wifi.c`、`xr872_wifi_hw.c`、`xr872_wifi_qemu.c` | HW 已调用 `wlan_sta_*` / net_ctrl；公共状态机负责重连；SoftAP 未实现，RF/WPA/真实 AP 行为待样机验证 |
| lwIP | `port/xr872_net_lwip.c/.h` | 已有 IPv4 DNS、nonblocking TCP、select、超时、send-all 和 4 个连接槽；使用约束为串行 network worker；尚无完整 TLS / 音频 HTTP transport |
| BSP / HAL | `firmware/gcc/Makefile` 使用官方 `xr872_evb_ai`；`firmware/prj_config.h` 是 SRAM 网络 bring-up 配置 | 已有 vendor HAL 依赖；缺目标板 pinmux、时钟/存储/Codec/PA 配置、DBG/PROD profile 和烧录恢复闭环 |
| Audio / AEC | `xr872_port.c` 有 hooks；`qemu/fw/qtest_audio.c` 直接调用 `snd_pcm_*` | 有 Codec/DMA 测试资产；尚无注入产品框架的具体 audio/AEC port，尚未串起公共 pipe/session |
| 其他外设 | `qtest_periph.c` / `qtest_periph2.c` 直接调用 GPIO、timer、WDG、I2C、ADC、RTC、SPI、PWM、I2S、SD 驱动 | 可复用驱动及 QEMU 自检；不代表这些外设已按目标板资源接入产品应用 |
| PM / OTA / cloud | `xr872_port.h/.c` 的 hook 转接；`xr872_network.c` 实际只注入 osal / wifi / net | 具体 PM、OTA、cloud 尚未注入；需要独立实现与能力声明 |

代码路径均相对于 `products/xr-buddy/`。关键现状：`firmware/prj_config.h` 关闭 internal soundcard、I2S soundcard、WDG、SPI、MMC 和 PM；不能据现有 network 固件推断这些能力已启用。

合并前已有验证记录见 [共享网络说明](xr872-shared-network-backend.md) 和 [语音验证记录](voice-pipeline-validation.md)。本任务书仅核查源码并定义后续工作，没有重新执行这些历史测试。历史上 HW/QEMU network app 均构建通过，QEMU DHCP、HTTP health、QMP 断网重连通过；不等于目标板已运行。

## 2. 实施边界与分层

先读根 `AGENTS.md`、`products/目标.txt`、`sdk/readme.txt`、相关子目录 `AGENTS.md` 和 `products/skills/` 的 c-style、osal-port、cloud、ota-lowpower、ci skills。

```text
sdk/common：OSAL / WiFi / net / audio / AEC 契约、pipe、session、PM/OTA 状态机
                                ↑ register + callback
products/xr-buddy/app：共用产品应用、事件调度、bring-up 自检
products/xr-buddy/port：XR872 OSAL、drivers 适配、cloud、PM/OTA
products/xr-buddy/config：板级资源表与 DBG / PROD / EVB 配置
                                ↓
XRadio SDK：startup、FreeRTOS、OS_*、HAL_*、snd_pcm_*、WLAN、lwIP
                                ↓
                HW 板卡 / QEMU 虚拟外设与 NetClient
```

- 纯 C，状态归实例 `ctx`；公共代码不包含芯片头文件或平台宏。复用已有公共契约，发现真实契约缺口时先写明兼容方案，再最小修改。
- 以适配 vendor RTOS/HAL 为主，不另写 RTOS、通用 HAL 框架或复制 SDK 驱动。只有上层确实使用的能力才增加公共抽象。
- 保留默认完整 peripheral/audio/P0 fixture qtest 和 `NETWORK_ONLY=y` 共享网络两套构建；后续产品语音构建单独说明入口。预编码 fixture 上传不能充当 ADC → pipe → session 验收。
- QEMU 网络继续使用 guest lwIP → 虚拟 NIC → QEMU NetClient → 宿主网络。合成关联状态不等于真实 RF/WPA；不得以 Python mock 替换网络数据通路。
- 不修改产品需求文件，不编辑硬件工程或 `.eprj3`，不把 `work/` 中 SDK 或大体积二进制纳入提交。
- 保留 main 已有 Bailian ASR、部署、metrics 与线上兼容协议。ADPCM 为 **high nibble first**；`X-VB-Sample-Count` 是向后兼容扩展，存在时严格校验；不要退回旧 stub-only 网关。

## 3. 分期计划与依赖

| 阶段 | 优先级 | 依赖 | 主要交付 | 可在回板前验收的部分 |
|---|---|---|---|---|
| P0 基线与板级资源冻结 | 最高 | 无 | 依赖版本、能力矩阵、板级资源来源及未决项 | 基线复现、资源表检查 |
| P1 RTOS / OSAL 补强 | 最高 | P0 基线 | 完整语义、生命周期、调度与压力回归 | host 故障注入 + guest FreeRTOS 自检 |
| P2 BSP / 必要 drivers | 最高 | P0 资源表、P1 | EVB / DBG / PROD 配置、UART/GPIO/WDG/总线接入、镜像与恢复说明 | EVB/仿真编译、板级一致性检查、虚拟外设测试 |
| P3 音频 / AEC port | 高 | P1、P2 音频资源 | `vb_audio_ops`、数字参考、AEC backend、DMA 生命周期 | 合成 PCM 经真实 guest audio port、pipe 回归 |
| P4 共用产品语音链路 | 高 | P3、现有网络 | pipe → session → HTTP audio source → voice_result；TLS | 本地 gateway / stub ASR 的 guest 100 轮闭环 |
| P5 PM / Flash / OTA | 后续必做 | P1/P2、实际存储与恢复方案 | PM/OTA ops、能力声明、资源协调和故障恢复 | 状态机与部分故障注入，不能代替真板掉电测试 |
| P6 回板验收 | 回板后 | 上述可运行产物 | DBG bring-up、音频/RF/功耗/OTA 实测记录，再核对 PROD | 依赖样机 |

首批重点为 **P0 → P1 → P2 → P3**，交付能接真实 drivers 的底座与音频 port；P4/P5 按依赖继续。未确认硬件事实仅阻塞对应目标 profile，不应停止不依赖它的 OSAL、EVB 或 QEMU 工作。

### P0：冻结可追溯的基线和板级事实

1. 记录当前 SHA、工作区已有修改、工具链、SDK / ROM / QEMU 的版本或哈希以及来源。现有 CI 的固定依赖见 `.github/workflows/xr-buddy-qemu.yml`，实施时核对，不使用浮动分支替代。
2. 在 `config/` 建立板级资源清单与来源说明：芯片完整料号/封装、板修订号、主晶振、低速时钟、Flash 实际容量与 JEDEC 信息、是否装 PSRAM、供电域、UART/BOOT/RESET/SWD、MIC/Codec/DAC/PA、按键/LED/唤醒脚，以及引脚复用冲突。
3. 每项区分“官方 EVB 参考”“目标板已确认”“待核对”。当前仓库有多个硬件方案，不能任选一份 pin 表称为最终板；缺已冻结导出表时列明缺项，不填写猜测值。
4. `sdk_ref/` 的 416 KB SRAM、speech 2 MB Flash、可选 PSRAM 是 SDK profile 参考。实际装料与可用内存须另行核实；现有参考文档中的分区边界也须与 image.cfg、芯片容量交叉检查。

验收：基线构建/测试记录齐全；每个板级值有来源；未知资源使目标板的相应功能构建明确报缺项；官方 EVB 和 QEMU 可继续独立构建。

### P1：补强 FreeRTOS → OSAL

主要修改：`port/xr872_osal.c/.h`、`tests/`，按需补公共接口注释；增加 guest OSAL 自检入口并复用真实 SDK OS 原语。

1. 核对 `stack_bytes` 到 SDK/FreeRTOS 栈单位、优先级合法范围及映射、超时 0 / 有限等待 / 永久等待、错误码，避免直接强转产生未定义配置。
2. 核对 32 槽对象表的并发创建、失败回收、删除及句柄复用。覆盖任务自行退出/自删除、外部删除和非法句柄；写清删除前必须停止使用的边界。确有旧句柄误用风险时采用最小可行的防复用方案。
3. 核对 `sem_post` 的 ISR 契约和 SDK FromISR 行为；queue 从 ISR 使用的范围必须明确，ISR 不阻塞、不分配、不执行应用状态机。
4. 明确 owner/event task 的调度方式。网络 DNS/socket、TLS 和 PCM read/write 放独立 worker，owner 不执行长阻塞。若使用原生 timer，timer 回调只通知 owner；若保留 poll timer，给出 pump 上限、延迟合并及 stop/delete 后回调保证，避免两套定时器同时驱动状态机。
5. 核对 `OS_GetTicks()` 回绕、tick→ms 换算、周期跨回绕和 sleep 精度。回归覆盖 wrap、timer 自停/删除、长阻塞、反复创建失败。
6. 提供 map/size、任务栈高水位及可获取的堆统计。当前 `heap_free_bytes()==0` 表示不支持，不能写成剩余 RAM 为 0 或伪造堆数字；接入真实统计前保留此语义并标注限制。

验收：host 注入失败验证资源释放；QEMU 内真实 FreeRTOS 验证任务、mutex、semaphore、queue、timer；至少 100 轮创建/销毁，无槽位泄漏，owner 在网络 worker 超时期间继续处理 timer。给出延迟实测与配置，不凭空承诺硬实时指标。

### P2：目标 BSP 与必要 drivers

主要落点：新增 `config/`，扩展 `firmware/`、`port/` 及 bring-up 自检。建议文件为 `board_common.h`、`board_dbg.h`、`board_prod.h`、`board_evb.h`、`xr872_board.c/.h`，允许依现有构建方式精简命名。

1. 按平台契约支持 `VB_BOARD=dbg|prod`；额外保留明确命名的 EVB 参考 profile。SDK board_config、pinmux、外设开关由统一资源配置导出/引用，不能散落重复的 GPIO 常量。
2. 对照 vendor `platform_init()` 列出初始化归属与顺序：电源/时钟 → pinmux → UART → 存储 → OS/系统服务 → 音频/WLAN。避免同一 HAL、IRQ 或 DMA 通道被重复初始化。复用厂商启动链，只补本项目板级差异。
3. 新增最小硬件自检应用：UART 日志/命令、LED 输出、按键输入/去抖与 IRQ 消息、WDG 复位及 reset reason；PA 默认关闭/静音，初始化失败必须保持安全状态。
4. 按实际 BOM 对接 I2C、SPI/Flash、ADC 电池检测、RTC/唤醒、I2S/Codec 控制；记录 bus/IRQ/DMA 所有权、超时和恢复。SD、PWM 等无产品用途的扩展保留已有 qtest，不为覆盖所有 HAL 而强行接入。
5. 将日志接入 `VB_LOG` 的平台输出；bring-up 遗留的直接 `printf` 在相关改动中收敛。PROD 裁剪详细日志并保留错误码、烧录恢复入口。
6. 在 SRAM bring-up 之外补 Flash 启动构建、镜像生成、烧写、读回、BOOT/RESET 恢复步骤。输出 image.cfg、linker/map 与 Flash 边界校验；任何擦写自检只在明确的 scratch 分区执行。

验收：HW/QEMU 构建可复现；DBG/PROD 有效资源检查通过，未决项明确阻塞目标 profile；QEMU 虚拟外设自检通过；得到面向样机的串口/烧写/恢复操作文档。真实电源、时钟、IO 电平及 Flash 启动统一标“待样机验证”。

### P3：把 audio / AEC 接到实际驱动

主要新增：`port/xr872_audio.c/.h`、可用时的 `xr872_aec.c/.h`，以及统一注册组合和测试。复用 `snd_pcm_*`、audio manager、Codec/DMA HAL；先参照 `qemu/fw/qtest_audio.c` 查清 SDK 缓冲和阻塞语义。

1. 实现 `vb_audio_ops` 的 init/start/stop/play_ref。以 PCM16 mono、10 ms 帧为基线，8 kHz 为 80 samples、16 kHz 为 160 samples；不支持的 route/格式明确拒绝。
2. 核对 SDK DMA period 与公共帧长的关系，处理拆帧/拼帧和短读写；使用固定 buffer pool/ring，回调返回后不保留借用裸指针。每个 ring 声明生产者、消费者、容量和溢出策略，热路径不频繁 malloc。
3. PCM 阻塞读写在 audio worker 执行，DMA ISR 只通知。明确 stop 如何解除等待、回收 DMA、等待 in-flight callback、避免 close/read 竞态；若 SDK 缺可靠取消接口，先落实可验证的有限等待/终止方案。
4. 记录帧序、单调时间戳、overrun/underrun、丢帧/补零；启动失败和重复 start/stop 均可恢复。播放与采集并发不得阻塞 owner task。
5. AEC 参考取最终送 DAC 的数字 PCM：完成混音、数字音量、EQ 和提示音处理后 tee，与实际播放样本逐点一致。记录实际入 DMA 的样本、队列延迟和补零，按同一采样时基对齐 mic/ref。禁止第二 ADC 回采扬声器替代正常数字参考。
6. 若 Codec 中仍有影响参考模型的后级音量/处理，冻结并说明其配置；PA 时序、静音、限幅和约 6 dB headroom 一并登记。声学延迟和双讲效果留待样机测量。
7. 先核查 XR872 可用 AEC 库的 API、版本、许可、输入格式、状态大小和 CPU 预算，再实现 `vb_aec_ops`。库缺失时明确不注册 `VB_CAP_AEC`；允许清晰标注的 bypass 用于链路联调，不能宣称 AEC 已工作或修改硬件参考方案。
8. 将 audio/AEC hooks 注入统一平台初始化，初始化成功且 backend 可用才声明能力。可从现有 network 组合演进，保持网络入口与默认 qtest 可独立运行。

验收：guest 合成 PCM 经真实 audio port → 帧回调 → 公共 `vb_pipe`，8/16 kHz 格式、参考一致性、stop/cancel、100 轮启停和溢出行为均有证据。合成信号只用于验证驱动与数据通路；MIC 灵敏度、底噪、削波、ERLE、双讲及打断时延“待样机验证”。

### P4：共用产品应用与云传输

1. 在 `app/` 建立共用语音入口，将 audio → AEC（可选且显式）→ VAD/pipe → `vb_session` → cloud audio source 串起，HW/QEMU 仅底层组合不同。应用不直接操作芯片寄存器或手写另一套会话。
2. `vb_pipe` 的 onset/tail 数组之外还需要调用方提供压缩输出。8 秒 ADPCM 单声道约需 32,000 B@8 kHz / 64,000 B@16 kHz；另计 PCM ring、AEC、TLS、JSON、任务栈。不能把 pipe 自身约 11 KiB 的数组空间当成全部录音内存；以编译器实际 `sizeof` 和 map 为准。
3. 实现 `vb_cloud_ops.upload_audio/cancel_audio`，由 bounded network worker 调用共用 lwIP。公共 HTTP/协议逻辑可复用则放 `sdk/common/`，XR872 socket/TLS 实现留 port。
4. 严格遵循 `vb_cloud.h`：已知 Content-Length、source offset 读取、元数据复制、source 存活至完成、接受后 exactly-once completion、取消与迟到响应隔离。覆盖短收发、EOF、DNS/连接/响应超时、非 2xx、过大/截断 JSON 和断网。
5. 使用现有 `/v1/audio` 与 `voice_result` 契约；`transcript` / `answer` 各最多 384 UTF-8 字节，完整 JSON 缓冲上限按现有 5000 字节契约。重试有次数/总时限；模型请求按既有幂等约定处理，避免重试产生重复付费调用。
6. TLS 使用 SDK 已建立的库和证书校验机制，处理可信时间、根证书、主机名校验、证书错误和握手超时。HTTP 本地回归须标注仅联调；发布链路必须校验证书，凭证从安全配置注入。

验收：从源码构建 guest，经真实虚拟 NIC / lwIP 上传运行时生成的 ADPCM，本地 gateway 用 stub ASR/echo 完成 100 轮，记录 seq、样本数、取消、重连及资源变化；再单独安排有凭证的真实 ASR 联调，不将 stub 结果写成真实 ASR 通过。

### P5：PM、存储与 OTA

1. 实现 `vb_pm_ops.get_info/enter`，映射 SDK 的 sleep/standby/hibernation 和真实唤醒源。沿用 `vb_pm_sm` 的休眠锁；按现有契约门控 vendor 自动睡眠入口，避免独立策略绕过公共状态机。
2. 配网、采集/播放、网络请求、OTA 期间持锁；睡前按既有状态机和平台 PM 回调停 DMA、静音 PA、处理会话和外设，唤醒后恢复。深睡唤醒属于冷启动，不能承诺保留 RAM 会话。
3. Flash/NV 先定义只读识别、设备配置和专用 scratch 区，再接 OTA。冻结真实容量、擦写粒度、boot/WLAN/校准/sysinfo/运行镜像/下载或恢复区；边界和断电恢复有依据后才开放写入。
4. 对接 `vb_ota_ops` 的 begin/write/verify_and_switch/abort/get_info，遵守已有 `ota_port_mapping.md`。核实 SDK 实际完整性/签名验证，使用成熟库和既定验证流程。
5. XR872 当前契约为 `rollback_supported=false`，没有原生“未确认自动回滚”。先如实报告能力；产品所需恢复/黄金镜像方案单独落地并故障验证，不能伪装 A/B 支持。容量不足以安全恢复时列为发布阻塞项。
6. PM/OTA 相互协调，失败时保持旧启动目标；覆盖分区越界、包损坏、错误目标、取消、网络中断和各写入/切换阶段断电。软件故障注入与物理掉电验收分开记录。

验收：现有公共 PM/OTA 状态机回归通过，平台能力与实际 SDK 一致，恢复文档可执行；真实电流、唤醒稳定性和物理掉电恢复“待样机验证”。

### P6：回板后的执行顺序

1. 限流供电，核对电源轨、复位、晶振、BOOT 及 UART；先跑无 RF/音频负载的最小镜像。
2. 串口下载 → Flash 启动 → 读回校验 → 下载模式恢复；再测 WDG 和 reset reason。
3. GPIO/总线/Flash/NV 自检；确认 pinmux、PA 静音及 Codec 时序。
4. 录音与播放分别验证，再并发；测音频丢帧、噪声、削波、数字参考、AEC、双讲和打断。
5. 真实 AP 扫描/密码错误/关联/DHCP/DNS/断线恢复、TLS、100 轮语音和长稳运行。
6. PM 各状态实测电流/唤醒；OTA 物理掉电与恢复；DBG 通过后以同核心应用核对 PROD。

## 4. 构建与验证入口

以下为现有入口，新增模块必须补到对应测试/构建中。交叉构建要求依赖库与项目配置一致；使用隔离输出的 SDK archives（`VB_SDK_LIB_DIR`），不要覆盖其他人的 SDK 库。

```sh
make -C sdk/common CC=gcc AR=ar test
make -C products/xr-buddy/tests CC=gcc test
python3 -m unittest discover -s products/xr-buddy/tests -p 'test_*.py' -v
python3 -m unittest discover -s products/linux-buddy/vps-gateway/tests -v
python3 -m unittest discover -s products/linux-buddy/vps-gateway -p 'test_*.py' -v

make -C products/xr-buddy/qemu/fw/gcc \
  ROOT_PATH="$XR_SDK_ROOT" CC_DIR="$ARM_GCC_BIN" \
  VB_SDK_LIB_DIR="$XR_SDK_LIB_DIR" NETWORK_ONLY=y \
  VB_NET_BACKEND=qemu NETWORK_HOLD_MS=14000 __CONFIG_ROM=y

make -C products/xr-buddy/firmware/gcc \
  ROOT_PATH="$XR_SDK_ROOT" CC_DIR="$ARM_GCC_BIN" \
  VB_SDK_LIB_DIR="$XR_SDK_LIB_DIR" __CONFIG_ROM=y

python3 products/xr-buddy/qemu/run-network.py \
  --qemu "$XR_QEMU" --rom "$XR_ROM" \
  --firmware products/xr-buddy/qemu/fw/gcc/vb_network.axf \
  --down-after 4 --restore-after 6.5 --timeout 30
```

上述环境变量由执行环境提供，不写成本机绝对路径；硬件 AP 与 endpoint 按 [网络说明](xr872-shared-network-backend.md) 配置到被忽略的 local header。增加 `VB_BOARD`、OSAL/driver/voice 自检后，把**实际可运行命令**补回本文或专项验证记录；这些未来参数和测试当前并不存在，不能直接宣称通过。

CI 先覆盖 host 契约/失败路径，再交叉编译 HW/QEMU，最后执行 guest OSAL/driver/voice 回归并保存日志、ELF/map/size。复用现有 `.github/workflows/xr-buddy-qemu.yml`，补足 `port/`、`app/`、`config/`、`firmware/`、公共 SDK 的触发范围；保留原有完整 qtest 与 Release/VPS 回归，不添加平行重复 workflow。

Linux、Windows、macOS 的 QEMU runner 按实际运行分别记录；user NAT 优先，tap/bridge/vmnet 只在环境支持时测试，失败不静默回退。真板与付费云调用均单独记录条件及结果。

## 5. DeepSeek 执行与交付要求

可直接转交以下指令：

> 请以本文件为任务书，从当前仓库基线开始实施 XR872 RTOS/HAL/drivers port。先复现基线和记录工作区，再按 P0→P1→P2→P3 完成首批驱动与音频接线，后续按依赖推进 P4/P5。复用 vendor FreeRTOS/HAL 与现有 sdk/common 契约，HW/QEMU 共核心应用，不能用函数表空实现或 qtest fixture 代替产品接入。目标板信息未确认时保留 EVB/QEMU 可测路径，列出具体缺项，禁止猜引脚/Flash/PSRAM。每阶段给出源码、可执行命令、日志、资源变化及未完成项；真板项标“待样机验证”。遵守本节对工作区和磁盘的保护要求。

- 一次只使用一个任务分支；优先复用现有 SDK 和 build-local 输出，不新建整仓副本，不新增大型 worktree。
- 开始时用 `git status` 确认现场。本任务书编写时已有他人修改：`hw_design/platform_docs/bk7258/README.md`、`qemu/mock_ai.py`、`qemu/run-qtest.bat`、`qemu/run-qtest.sh`（后三者位于 `products/xr-buddy/`），另有未跟踪 workflow、源码、硬件产物和 `work/`；这些都不能整体暂存、重置或清理。
- 仅提交本任务文件；按阶段小提交，提交信息描述实际能力。合并并确认远端已有成果后删除本任务临时分支；只清理自己创建且路径已核实的临时构建输出，保留他人分支、detached worktree 和 SDK 缓存。
- 新增 `docs/xr872-rtos-hal-porting-validation.md` 记录每阶段：SHA、环境、命令、退出码、日志、产物哈希、map/size/栈/可用堆统计、结论与未决项。阶段状态使用“未开始 / 实现中 / host 已验 / QEMU 已验 / 待样机验证 / 样机已验”。
- 缺驱动库、硬件配置或工具时写明具体阻塞，不写空 ops 返回成功；完成不受阻塞的其他项目后再汇报。所有能力位必须与实际注入和可用性一致。

## 6. 最终验收口径

“可准备回板”至少要求 P0–P3 的软件交付齐全、可复现构建、QEMU/host 证据齐全，并具备明确的板级未决项和烧录恢复手册；未冻结目标板资源时只能称 EVB/QEMU 准备完成。

“端云语音闭环完成”要求运行时采集/生成的 PCM 真正经过公共 pipe/session 和平台 transport；“目标板 port 完成”还要求 P6 的目标硬件验收。任何 QEMU 结果都不能替代 RF、声学 AEC、供电/时序或低功耗实测。
