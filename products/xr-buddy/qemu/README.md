# xr-buddy QEMU 平台（XR872 最小系统 + 音频 + 常用外设 + 虚拟 WiFi 网卡模型）

在 QEMU `xr872` 机器上用**真实 XRadio Skylark SDK（`__CONFIG_ROM=y`，直接执行片上 ROM HAL 代码）**运行固件，供无硬件并行驱动开发与回归使用；**不能替代真板音频/AEC/RF/功耗验证**（见 `products/xr-buddy/AGENTS.md`）。

## 已建模外设（QEMU 模型 + 对应 SoC 地址 / IRQ）

SDK 中 `HAL_GPIO_*` / `HAL_TIMER_*` / `HAL_WDG_*` / `HAL_I2C_*` / `HAL_ADC_*` / `HAL_RTC_*` 等底层驱动实际在**片上 ROM**（`0x4800` 起）执行，因此 QEMU 模型严格匹配硬件寄存器语义（自清命令位、W1C 状态、IRQ_FLAG 握手），而非简单 RAM 读写模拟。

| 外设 | 基址 | IRQ | QEMU 模型与说明 |
| --- | --- | --- | --- |
| Cortex-M4F + NVIC | SRAM `0x00200000`（512 KiB 区间，可用 ~456 KiB），ROM `0x0`，Flash XIP `0x00400000` | — | 48 外部 IRQ、3 优先级位；应用向量表 `0x00201000`（`-kernel` 加载），`rom-file` 属性加载 `0x4800` 起始的 ROM 库 |
| UART0/1/2 | `0x40040C00` / `0x40041000` / `0x40041400` | 4 / 5 / 27 | 串口输出与控制台 |
| GDMA | `0x40001000` | 0 | 内存/外设 DMA，HALF/END 回调 |
| Flash 控制器 | `0x4000B000`（XIP `0x00400000`） | 26 | XIP 窗口读取、状态位 |
| 内置音频 Codec | `0x40044000` | DAC 30 / ADC 31 | 16 kHz 1 kHz 正弦回放/虚拟麦采集，`mic-tone`、`spk-file` 属性 |
| TRNG | `0x40044400` | — | 随机数输出 |
| **TIMER0 / TIMER1 / WDG** | `0x40040800`（WDG `+0xA0`） | 11 / 12（WDG 10） | LFCLK 32.768 kHz / HFCLK 24 MHz、预分频、周期/单次、CUR_VAL 倒计时、Pause/Continue；IRQ_STATUS W1C；WDG 喂狗（`0x14af`）、超时事件（中断或复位） |
| **GPIO A/B/C + 外部中断** | 控制 `0x40050000`（组步长 `0x24`），IRQ `0x40050200`（步长 `0x20`） | 1 / 20 / 33 | 4 位 mode、输出锁存/回读、上下拉（pull-up=1 / pull-down=2）、边沿/电平触发（`IRQ_MODE` 0..4）、`IRQ_STATUS` W1C；支持 QOM `input` / `input-mask` 属性注入外部电平 |
| **I2C0 / I2C1** | `0x40041C00` / `0x40042000` | 8 / 9 | Allwinner-TWI 式字节中断引擎：`IRQ_FLAG` W1C 与 ISR 自清零握手、START/RE_START/STOP、ACK/NACK、MemAddr 收发；内置虚拟寄存器从机（默认 7 位地址 `0x50`，属性 `slave-addr`、`ack-all`、`ptr-size`） |
| **GPADC** | `0x40043000` | 19 | `CTRL.ADC_EN`(bit16)、`CALIB_EN`(bit17 自清)、通道选择、`DATA[ch]`（`0x80+4*ch`）、`DATA_STATUS`（W1C）；属性 `ch0`..`ch8`（默认 `ch8` VBAT=`0xB00`）可运行时 QMP `qom-set` 修改 |
| **RTC** | `0x40041800` | SEC 13 / WDAY 14 | 日历时钟读写（自动清零访问/同步位，避免 ROM 自旋）、32.768 kHz 自由运行计数器（`FREERUN_CNT`）、秒闹钟与 IRQ |
| **SPI0 / SPI1** | `0x40005000` / `0x40006000` | 6 / 7 | 主模式全双工、轮询与 GDMA 收发（`DMA_PERIPH_SPI0/1`）、虚拟 SPI Flash（JEDEC `RDID` 默认 `EF 40 17`，`flash-id` 可改）；属性 `port` / `loopback` / `flash-id`，`XR872_SPI_TRACE` 打印传输 |
| **PWM** | `0x40042800` | 17 | 4 组 8 通道，周期/脉冲/捕获模式、分频与 PPR、输出周期 IRQ（PISR/PIER W1C）、`PLUSE_START` 自清、捕获锁存 CFLR/CRLR 与边沿状态；属性 `hosc-hz` / `apb-hz` |
| **I2S / DAUDIO** | `0x40042C00` | 16 | 平台 I2S 驱动（`hal_i2s.c` + `snd_pcm`，`SND_CARD_3`）与 GDMA 握手；I2S/PCM 格式、`CTL.LOOP_EN` 回环、TX/RX FIFO 按采样时钟节拍驱动 DMA；属性 `pll-hz` / `sample-rate` |
| **SD/MMC 主机（SDC0）** | `0x40002000` | 2 | 按 ROM SDXC 驱动寄存器契约建模：命令/响应（R1/R2/R3/R6/R7）、AHB FIFO 与 IDMA 描述符传输、块读写与多块 auto CMD12、SD 卡检测/时钟校准；QEMU `-drive if=sd,file=...,format=raw` 挂载 SD 卡镜像 |
| **虚拟 WiFi 控制器（WIFIC）** | `0x4000D000` | 29 | `xr872-wific`：RX/TX 描述符环（各 32 槽，16 字节描述符）、IRQ_STATUS W1C / IRQ_ENABLE、MAC、LINK/CONNECTED 状态、SCAN/CONNECT/DISCONNECT 命令（恒成功）；后端接 QEMU NetClientState（`-netdev user` / `-nic` / `-device xr872-wific,netdev=...`），在固件侧通过 `fw/wific.c` 作为 lwIP `wl` netif 跑通 DHCP/ARP/IP/TCP/HTTP |
| PRCM / CCM / SYSCTL / Cache / eFuse | `0x40040000` / `0x40040400` 等 | — | 寄存器读回或状态位模拟（regbank） |

未建模外设落在 `xr872.unimplemented` 区域（可用 `-d unimp` 观察访问）。

## 自检项与退出码

`fw/qtest.c` 依次执行：

1. **播放**：1000 Hz / 16 kHz 单声道 → `snd_pcm_write` → Codec DAC → `spk.pcm`
2. **录音**：`mic-tone=1000` 虚拟麦克风 → Codec ADC → `snd_pcm_read`，校验频率与幅度
3. **外设自检**（`fw/qtest_periph.c`）：
   - `TIMER1`：倒计数、周期中断、Pause 保持、Continue 恢复
   - `WDG`：喂狗延期、超时中断、Stop 后不再触发
   - `GPIO`：PC2 输出回读；PC1 上拉/下拉切换触发**真实下降沿 IRQ 33**（经 ROM `GPIO_IRQHandler`）
   - `I2C0`：经 ROM `HAL_I2C_Master_Transmit_Mem_IT` / `Receive_Mem_IT` 对虚拟从机 `0x50` 地址 `0x20` 读写 16 字节一致
   - `GPADC`：`HAL_ADC_Conv_Polling` 轮询 VBAT 与 ch0，校验结果与 `GetValue` 一致
   - `RTC`：`GetFreeRunTime` 速率（约 25 ms ≈ 25000 µs）与年月日时分秒设置/读取一致
4. **P1/P2 外设自检**（`fw/qtest_periph2.c`）：
   - `SPI0/SPI1`：JEDEC `RDID` 读虚拟 Flash ID、轮询回环、DMA 发送与 DMA 回环
   - `PWM`：1 kHz 周期输出 IRQ 计数、脉冲模式 `PLUSE_START` 自清、捕获周期/高低电平
   - `I2S`：`SND_CARD_3`（I2S null codec）经 `audio_maneger_ioctl` 配置 + `snd_pcm_write/read` 回环（16 kHz、2ch、S32_LE、DMA 半/全满回调），校验 128 字节旋转一致
   - `SD/MMC`：`HAL_SDC_Create/Init` + `mmc_card_create/rescan` 识别 `run/sd.img`（2 MiB），单块与 8 块写入/回读校验（IDMA + auto CMD12）
5. **虚拟网卡联网自检**（`fw/qtest_net.c` + `fw/wific.c`）：
   - 初始化 `xr872-wific` 驱动，配置 RX/TX 环与 IRQ 29，挂 lwIP `wl` netif，DHCP 获取 `10.0.2.15`（失败时回退静态 `10.0.2.15/24`）
   - 执行 `SCAN` / `CONNECT` 控制面命令并校验 `CONNECTED`
   - 按 P0 契约对话网关（`docs/voice-buddy-p0-audio-protocol.md`）：`POST /v1/chat` 判 200 `chat_result` 且 `session_id` 原样回显、`answer` 非空；`POST /v1/audio` 携带内嵌 IMA ADPCM 样本（`fw/qtest_net_fixture.h`，1.8 s 16 kHz 语音，由 `tools/make_adpcm_fixture.py` 生成，字节与 `audioop.lin2adpcm(pcm, 2, None)` 一致）判 200 `voice_result`；`X-VB-Codec: pcm` 判 400 `bad_audio_request`；同时确认 WIFIC 中断已触发
   - 网关地址由编译期宏决定：默认 `10.0.2.2:18080`（QEMU user 网络映射到主机 `127.0.0.1:18080` 的 `mock_ai.py`）；`VB_NET_PORT=18082` 指向同机真实网关（VPS 回归用这个变体），`VB_NET_DEVICE_TOKEN=<token>` 时带 `Authorization: Bearer`。值时变才会重编 `qtest_net.o`（`gcc/Makefile` 的内容戳）

失败位掩码（`qtest.h`）：`PLAY=0x1, RECORD=0x2, TONE=0x4(保留), TIMER=0x10, WDG=0x20, GPIO=0x40, I2C=0x80, ADC=0x100, RTC=0x200, SPI=0x400, PWM=0x800, I2S=0x1000, SD=0x4000, NET=0x8000`。
全部通过打印 `[qtest] passed (result 0x0)` 并以 `EXITCODE=0` 退出（失败时 semihosting 退出码为结果掩码，如 I2C 失败 `EXITCODE=128`）。

## 运行

### 本仓库开发环境

前置：MinGW 构建的 QEMU（`D:\bw\qemu-riscv-ext\build-mingw-xr872\qemu-system-arm.exe`）、ROM 镜像（默认 `$TEMP/vb-rom/xr872_rom.bin`）、MSYS2 `mingw64/bin` 在 PATH（`run-qtest.sh` 会自动加入）；QEMU 构建目录下需有 `libslirp-0.dll`（以及 MinGW 依赖 DLL）。`run-qtest.sh/.bat` 会自动启动 `mock_ai.py`（P0 契约的替身网关，`/v1/chat` 与 `/v1/audio`）并给 QEMU 传入 `-netdev user,id=net0`。

本机（Git Bash）：

```bash
bash products/xr-buddy/qemu/run-qtest.sh
# 不启 mock，直连主机上已在运行的网关（固件要用 VB_NET_PORT 编成同一个端口）：
VB_QEMU_MOCK=0 bash products/xr-buddy/qemu/run-qtest.sh
# mock 透传到真实网关（把 mock 当成中继，固件仍连 18080）：
MOCK_ARGS="--upstream http://127.0.0.1:18082" bash products/xr-buddy/qemu/run-qtest.sh
```

`mock_ai.py` 的 `--upstream` 把请求（去掉逐跳头，`--token` 时加 `Authorization: Bearer`）转发给真实网关并原样回传状态码与响应体，所以 401/400/200 都由真实网关决定。`VB_QEMU_MOCK=0` 时固件要按目标端口重编：`make -C products/xr-buddy/qemu/fw/gcc ... VB_NET_PORT=18082`。

Windows 下 `run-qtest.bat` 仍启动默认（18080）的那一套。构建固件见
[`docs/xr872-sdk-gcc10-inheritance.md`](../../../docs/xr872-sdk-gcc10-inheritance.md)：
MSYS2 bash 里 `sdk-libs` 再 `all`，`ROOT_PATH` 指向 `xr872-vb` 镜像，`CC_DIR`
指向 xpack GCC 10.3.1 的 `bin`；Makefile 默认已开 `XR872_GCC10_COMPAT ?= y`。

### 远端 ASR 方向

下一阶段设备不再运行开放词汇 ASR。设备只做唤醒词、能量 VAD、端点检测和
IMA ADPCM 编码，然后将短语音上传到公网接口：

```text
POST http://<vps-public-host>/voice-buddy/v1/audio
Content-Type: audio/x-ima-adpcm
X-VB-Codec: ima_adpcm
X-VB-Profile: standard
X-VB-Sample-Rate: 16000
X-VB-Channels: 1
```

产品可以把 `X-VB-Profile` 设置为 `low_cost` 并使用 8000 Hz。低成本档的 8 kHz
语音带宽约 32 kbps，标准档的 16 kHz 约 64 kbps。两档共用同一个音频协议和
gateway 入口。

音频协议和 `voice_result` 响应见
[`docs/voice-buddy-p0-audio-protocol.md`](../../../docs/voice-buddy-p0-audio-protocol.md)。
QEMU 自检固件已经按该契约上传语音（内嵌 ADPCM 样本，非实时采集），设备端
实时采集 + ADPCM 编码是后续里程碑。重新生成样本：

```bash
python products/xr-buddy/qemu/tools/make_adpcm_fixture.py \
  products/xr-buddy/qemu/fixtures/hello_16k.pcm products/xr-buddy/qemu/fw/qtest_net_fixture.h
```

（需要 Python ≤ 3.12 的 `audioop` 作逐比特基准。）

### VPS 上的固件回归（QEMU kit）

VPS 的持续部署把固件回归作为第二类变更执行（见
[`products/linux-buddy/vps-gateway/README.md`](../../linux-buddy/vps-gateway/README.md)
「Continuous deployment on the VPS」）：`main` 改到 `products/xr-buddy/qemu/` 时，
`deploy.sh` 下载该提交的 GitHub Release `qemu-<sha>` 套件到 `/opt/voice-buddy-qemu`
（`bin/qemu-system-arm`、`rom/xr872_rom.bin`、`fw/vb_qemu-gw.axf`，固件按
`VB_NET_PORT=18082` 编译），再由 `deploy/qemu_check.sh` 在 `10.0.2.2:18082` 上
跑一遍本目录的 `run-qtest.sh`（`VB_QEMU_MOCK=0`）。网关变更后也会跑一次；网关
拒绝固件（例如要求令牌而固件没带）则回滚网关。

套件由 `.github/workflows/xr-buddy-qemu.yml` 构建并发布：`qemu` 作业用 Gitee
`matrix_python/qemu-riscv-ext` 的固定提交编 Linux x86_64 `qemu-system-arm`（缓存按
提交号）；`firmware` 作业下载 xpack GCC 10.3.1 Linux 包（SHA-256 校验）、拉 Gitee
`matrix_python/xr872-vb` 的固定提交编固件，并在 runner 上镜像 VPS 的做法起 stub 网关
跑 `run-qtest.sh`；`release` 作业只在 `main` 上把 `voice-buddy-qemu-kit.tar.gz`、
`qemu-system-arm-linux-x86_64`、`vb_qemu-gw.axf`、`SHA256SUMS` 发布为 Release
`qemu-<sha>`。本地打包（例如在 WSL 里）用
`products/xr-buddy/qemu/tools/pack_qemu_kit.sh`，VPS 上用
`bash deploy/qemu-kit.sh <kit.tar.gz>` 或 `--release qemu-<sha>` 安装。

已实测（2026-12-27）：`main` 上固件路径的提交触发 `xr-buddy-qemu.yml` 发布
Release `qemu-<sha>`；VPS 定时器识别为 `firmware` 变更后用断点续传取回 6 MB 套件
（该线路约 15–25 KB/s，分多轮完成），再在 `10.0.2.2:18082` 上用真实网关跑通
`[qtest] net passed … irqs=51`，网关日志出现 `audio device=qemu-0001 … status=200`。

脚本默认传入 `-accel tcg,tb-size=64`，避免 Windows 页面文件较小时 QEMU 尝试申请 1 GiB TCG code buffer。可以用 `QEMU_ACCEL_ARGS` 覆盖：

```bat
set QEMU_ACCEL_ARGS=-accel tcg,tb-size=256
products\xr-buddy\qemu\run-qtest.bat
```

```bash
bash products/xr-buddy/qemu/run-qtest.sh
# 可选指令驱动时钟模式（确定性时序）：
EXTRA_QEMU_ARGS="-icount shift=1,align=off,sleep=off" RUN_TIMEOUT=60 bash products/xr-buddy/qemu/run-qtest.sh
# 或显式用 -device 创建网卡（与自动创建二选一）：
EXTRA_QEMU_ARGS="-device xr872-wific,netdev=net0" bash products/xr-buddy/qemu/run-qtest.sh
```

Windows 无 bash 时可直接运行 `run-qtest.bat`。

### 便携发布包（推荐分发给并行开发同事）

解压 `xr872-qemu-portable.zip` 后无需安装 MSYS2 / QEMU：

- Windows：直接双击或运行 `run-qtest.bat`（内部调用 `bin\qemu-system-arm.exe`，自带全部 MinGW DLL）
- MSYS2/Git Bash：`bash run-qtest.sh`（脚本自动发现包内 `bin/`、`rom/`、`fw/vb_qemu.axf`）

验证自己的固件：

- 环境变量覆盖：`QEMU_EXE`、`ROM_FILE`、`FW_AXF`、`OUT_DIR`、`RUN_TIMEOUT`、`EXTRA_QEMU_ARGS`
- 也可以直接命令行加载自己的 `.axf` 或链接在 `0x00201000` 的裸 `.bin`（向量表须在起始处）：

```bat
bin\qemu-system-arm.exe -M xr872 -nographic -semihosting -audiodev none,id=a ^
  -global xr872-soc.rom-file=rom/xr872_rom.bin -kernel my_app.axf
```

## 常用调试与注入参数

- `-d unimp,int`：打印未实现 MMIO 访问与中断事件
- 环境变量：`XR872_TRACE`（DMA）、`XR872_IRQ_TRACE`、`XR872_CODEC_TRACE`、`XR872_I2C_TRACE`（I2C 状态/握手时间戳）、`XR872_SPI_TRACE`（SPI 传输）
- SPI 参数：`-global xr872-spi.flash-id=0xEF4017 -global xr872-spi.loopback=true`（对 SPI0/SPI1 均生效；实例路径 `/machine/soc/spi[0]`、`/machine/soc/spi[1]`）
- PWM 参数：`-global xr872-pwm.hosc-hz=24000000 -global xr872-pwm.apb-hz=80000000`
- I2S 参数：`-global xr872-i2s.pll-hz=24576000 -global xr872-i2s.sample-rate=0`（`sample-rate=0` 表示按 HAL 配置的采样率节拍）
- SD 卡镜像：`-drive if=sd,file=run/sd.img,format=raw`（不挂载时卡检测为未插入，`mmc_rescan` 会失败）
- I2C 从机参数（`i2c0` 与 `i2c1` 共用类型属性）：
  - `-global xr872-i2c.slave-addr=0x50`：虚拟从机 7 位地址
  - `-global xr872-i2c.ptr-size=1`：寄存器指针宽度（0=纯数据流，1=8 位寄存器地址，2=16 位）
  - 注入 NACK（验证驱动异常分支不会死等）：`-global xr872-i2c.ack-all=false -global xr872-i2c.slave-addr=0x51`，预期 `i2c0 Transmit_Mem len=0`、`result 0x80`、`EXITCODE=128`（已实测）
- GPADC 模拟输入：`-global xr872-adc.ch0=0x321`，或运行时通过 QMP `qom-set`（或 HMP `qom-set /machine/soc/adc ch0 0x321`）修改路径 `/machine/soc/adc` 的 `ch0`..`ch8` 属性（支持 realize 后动态写入）
- GPIO 外部电平注入：QOM 属性 `input`（32 位引脚电平）与 `input-mask`（置位掩码），用于按键/传感器中断测试
- 虚拟网卡联网方式（`xr872-wific` 在 `xr872` 机器中默认自动创建）：
  - `-netdev user,id=net0`：自动把未使用的 user 网络后端挂到 `xr872-wific`（guest 侧为 `10.0.2.15/24`，网关/主机 `10.0.2.2`）
  - `-nic user,model=xr872-wific`：标准 QEMU NIC 写法
  - `-netdev user,id=net0 -device xr872-wific,netdev=net0`：显式创建（此时 SoC 不再重复创建）
  - 监控命令 `info network` 可见 `xr872-wific.0 ... model=xr872-wific` 与 `net0 ... type=user`
  - 属性：`-global xr872-wific.link-up=false` 可模拟链路断开（固件侧 `STATUS.LINK_UP` 清零并触发 `LINK_CHANGE`）；`mock_ai.py` 可独立运行（`python mock_ai.py 18080`）替换为真实 VPS/HTTP 网关
  - 注意：QEMU 用户态网络需要 `libslirp-0.dll`；便携包已随 `bin/` 附带

## 关键实现经验（改模型前必读）

1. **ROM 驱动自旋位必须自清**：RTC `CTRL` bit0/1/2 访问位、GPADC `CTRL` bit17 校准位、I2C `CTRL` `START`/`STOP` 位，若只是 RAM 存值会永久自旋。
2. **状态位 W1C**：Timer `IRQ_STATUS`、WDG `IRQ_STATUS`、GPIO `IRQ_STATUS`、ADC `DATA_STATUS` 均为写 1 清零。
3. **I2C `IRQ_FLAG` 发布时机**：Windows 墙钟虚拟时间下，字节完成定时器可能在 ROM ISR 执行 `ClrIRQFlag` 与 `while(GetIRQFlag)` 之间到期，若直接置位 `IRQ_FLAG` 会造成同级 IRQ 无法抢占、ISR 永久自旋。模型先在 `timer_cb` 置 `irq_pending` 拉高 NVIC 线，待 ISR 入口首次读 `I2C_STATUS`(0x10) 时再发布 `IRQ_FLAG`，彻底消除竞态（已连测多次通过）。
4. **SDK printf 不支持 `%llu`**：打印 64 位计数请转成 `%u` 或拆高低 32 位，否则后续格式化参数错位。

## 后续可补全外设分析与路线（按性价比排序）

| 优先级 | 外设（基址 / IRQ） | HAL 位置 | 工作量与收益评估 |
| --- | --- | --- | --- |
| ~~P1~~ 已完成 | **SPI0/SPI1**（`0x40005000` / `0x40006000`，IRQ 6 / 7） | `hal_spi.c` 源码链接（非 ROM） | 已建模：轮询/DMA 全双工 + 虚拟 Flash（`xr872_spi.c`） |
| ~~P1~~ 已完成 | **PWM**（`0x40042800`，PWM_ECT IRQ 17） | `hal_pwm.c` 源码链接 | 已建模：8 通道周期/脉冲/捕获 + 输出/捕获 IRQ（`xr872_pwm.c`） |
| ~~P2~~ 已完成 | **I2S**（`0x40042C00` IRQ 16） | `hal_i2s.c` + `snd_pcm` | 已建模：I2S 平台驱动 + GDMA 握手 + 回环（`xr872_i2s.c`）；**注意 XR872 无 DMIC**（见下） |
| ~~P2~~ 已完成 | **SD/MMC**（SDC0 `0x40002000` IRQ 2） | ROM `sdmmc` / `hal_sdhost.c` | 已建模：命令/响应、AHB FIFO、IDMA 描述符、多块 + auto CMD12，复用 QEMU `sd` 卡（`xr872_sdhost.c`） |
| 不适用 | **DMIC**（`0x40042400` IRQ 21） | 仅 XR871（`__CONFIG_CHIP_ARCH_VER == 1`） | 核对 SDK `chip.h`/`hal_dmic.c` 后确认 XR872 无 DMIC（无 `DMIC_BASE`、无 IRQ 21，`hal_dmic.c` 仅 ARCH_VER 1 编译）；XR872 数字麦走 I2S 或内置 Codec ADC，故不为 XR872 建模 |
| P3 | **WDT 复位重启链、PM 睡眠唤醒、PRCM 时钟门控精确语义** | ROM | 中：目前复位走 QEMU `qemu_system_reset_request`（会回到 `0x00201000`），深度睡眠/唤醒源协同需结合 PM 驱动专项验证 |
| ~~P2~~ 已完成 | **WIFIC 虚拟 WiFi 控制器**（`0x4000D000`，IRQ 29） | SDK 闭源 wlan/RF 库 | 已建模为 `xr872-wific`（`xr872_wific.c`）：描述符环 + IRQ + MAC/link/scan/connect 控制面，后端接 QEMU NetClientState（user/tap/socket）；固件侧 `fw/wific.c` 作为 lwIP `wl` netif，已跑通 DHCP + TCP/HTTP 请求。**RF/802.11 基带与真实吞吐/射频指标仍不模拟**，真板验证不可替代 |
| 长期限制 | **AEC 真实声学效果、模拟 Codec 前端** | 硬件 | QEMU 仅验证驱动与 DMA 通路，声学效果与指标需真板验证 |

## 待样机验证

1. 真实 Flash XIP、启动时序与 OTA 回滚
2. 内置 Codec 模拟前端、PA、麦克风/扬声器阻抗与音量标定
3. 真实 AEC/3A 算法效果与回声抑制指标（QEMU 仅验证驱动与 DMA 通路）
4. WiFi/RF 校准、天线匹配与吞吐
5. 功耗、睡眠唤醒与温升；DBG/PROD 两版电气等价性核对

### P5 self-test (VB_APP=p5)

`run-p5.py` builds the 8 MiB flash fixture (`tools/make_ota_fixture.py`: boot header with
the frozen OTA geometry, slot-0 image at 0x8000, OTA cfg seq 0 VERIFIED, candidate image at
0x300000) and boots `vb_p5.axf` on the `xr872` machine with
`-global xr872-flashc.flash-file=<fixture> -global xr872-flashc.flash-size=8388608`.
The guest self-test runs Flash probe/bounds/scratch, NV ping-pong + corruption fallback +
CRC32, OTA layout/switch/corrupt rejection/golden restore + `vb_ota_sm` ARMED with
`rollback_supported=false`, and the PM (`vb_pm_ops`/`vb_pm_sm`) capability, argument,
lock-blocking and wake-normalisation checks; success is `[p5] result=0`.

```bash
make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH=$XR_SDK CC_DIR=$ARM_GCC_BIN      NETWORK_ONLY=y VB_APP=p5 __CONFIG_ROM=y -j8 all
python3 products/xr-buddy/qemu/run-p5.py --qemu $QEMU --rom $ROM      --firmware products/xr-buddy/qemu/fw/gcc/vb_p5.axf
```

The QEMU `xr872-flashc` model answers RDID with all zeros; the port accepts the all-zero
id only in `VB_XR872_QEMU` builds. Real 8 MB layout and recovery: `config/FLASH_LAYOUT.md`.

### WS streaming joint image (VB_VOICE_TRANSPORT=ws)

`VB_VOICE_TRANSPORT=ws` builds the same `VB_APP=voice` app with the
WebSocket streaming transport (`sdk/common/src/vb_ws.c` + `vb_cloud_ws.c`):
`voice_app` keeps only a 4 KiB ADPCM buffer (`VB_VOICE_ADPCM_MAX`, down from
64 KiB) and calls `vb_pipe_set_stream()` so 200 ms chunks go straight into
`/v1/ws` binary frames; the freed SRAM lets the joint image also carry PM idle
sleep and the Flash/NV/OTA port (`VB_VOICE_STORAGE_SELFTEST=1` runs the
on-fixture probe/NV/scratch/OTA self-test in the same image). The default build
(`VB_VOICE_TRANSPORT=http`) is unchanged (P0 `/v1/audio`, 64 KiB buffer).

`run-voice-ws.py` starts the stub gateway (device token required, ASR stub with
`VB_ASR_STUB_DELAY`), the TLS/WebSocket relay (`tools/tls_gateway_proxy.py`,
which now also pipes 101 Upgrade sessions) and `tools/sntp_stub.py`, boots the
image on the 8 MiB flash fixture and drives the UART0 console:

* WS turn 1 completes (`asr_final`/`llm_final`/`tts_start`/`tts_end`);
* `vb mode status` prints `mode=ws connected=1`;
* `vb bargein` during turn 2 WAIT_REPLY flushes local playback and receives
  `turn_aborted`; the gateway's stale reply is dropped by the `turn_id`
  generation fence (`stale_frames`/`stale_events` > 0) and the next turn
  completes;
* `vb mode http` makes the next round use `POST /v1/audio` (cloud upload
  counters move), `vb mode ws` reconnects and completes another WS turn.

Success prints `PASS: WS streaming + WSS + PM + Flash/OTA + mode switch + bargein`.

```bash
bash products/xr-buddy/qemu/tools/make_tls_certs.sh /tmp/ws-certs voice-buddy.test
make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH=$XR_SDK CC_DIR=$ARM_GCC_BIN \
  NETWORK_ONLY=y VB_APP=voice __CONFIG_ROM=y VB_VOICE_TRANSPORT=ws \
  VB_VOICE_STORAGE_SELFTEST=1 VB_VOICE_ROUNDS=5 \
  VB_VOICE_IDLE_SLEEP_MS=50 VB_VOICE_TRIGGER_GAP_MS=5000 \
  VB_VOICE_URL=https://10.0.2.2:18443/voice-buddy VB_VOICE_SERVER_NAME=voice-buddy.test \
  VB_VOICE_CA_FILE=/tmp/ws-certs/ca.pem VB_VOICE_NTP_SERVER=10.0.2.2 \
  VB_VOICE_TOKEN=wstoken -j8 all
python3 products/xr-buddy/qemu/run-voice-ws.py --qemu $QEMU --rom $ROM \
  --firmware products/xr-buddy/qemu/fw/gcc/vb_voice.axf \
  --mic-file products/xr-buddy/qemu/fixtures/hello_16k.pcm \
  --certs /tmp/ws-certs --timeout 300
```

Console commands on UART0 (WS build): `vb mode http`, `vb mode ws`,
`vb mode status`, `vb bargein` (parsed by `vb_cloud_ws_parse_cmd()`; a line ends
with CR/LF). The console is polled non-blockingly from the owner task.
