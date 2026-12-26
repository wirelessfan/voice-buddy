# xr-buddy QEMU 平台（XR872 最小系统 + 音频 + 常用外设模型）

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

失败位掩码（`qtest.h`）：`PLAY=0x1, RECORD=0x2, TONE=0x4(保留), TIMER=0x10, WDG=0x20, GPIO=0x40, I2C=0x80, ADC=0x100, RTC=0x200`。
全部通过打印 `[qtest] passed (result 0x0)` 并以 `EXITCODE=0` 退出（失败时 semihosting 退出码为结果掩码，如 I2C 失败 `EXITCODE=128`）。

## 运行

### 本仓库开发环境

前置：MinGW 构建的 QEMU（`D:\bw\qemu-riscv-ext\build-mingw-xr872\qemu-system-arm.exe`）、ROM 镜像（默认 `$TEMP/vb-rom/xr872_rom.bin`）、MSYS2 `mingw64/bin` 在 PATH（`run-qtest.sh` 会自动加入）。

```bash
bash products/xr-buddy/qemu/run-qtest.sh
# 可选指令驱动时钟模式（确定性时序）：
EXTRA_QEMU_ARGS="-icount shift=1,align=off,sleep=off" RUN_TIMEOUT=60 bash products/xr-buddy/qemu/run-qtest.sh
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
- 环境变量：`XR872_TRACE`（DMA）、`XR872_IRQ_TRACE`、`XR872_CODEC_TRACE`、`XR872_I2C_TRACE`（I2C 状态/握手时间戳）
- I2C 从机参数（`i2c0` 与 `i2c1` 共用类型属性）：
  - `-global xr872-i2c.slave-addr=0x50`：虚拟从机 7 位地址
  - `-global xr872-i2c.ptr-size=1`：寄存器指针宽度（0=纯数据流，1=8 位寄存器地址，2=16 位）
  - 注入 NACK（验证驱动异常分支不会死等）：`-global xr872-i2c.ack-all=false -global xr872-i2c.slave-addr=0x51`，预期 `i2c0 Transmit_Mem len=0`、`result 0x80`、`EXITCODE=128`（已实测）
- GPADC 模拟输入：`-global xr872-adc.ch0=0x321`，或运行时通过 QMP `qom-set`（或 HMP `qom-set /machine/soc/adc ch0 0x321`）修改路径 `/machine/soc/adc` 的 `ch0`..`ch8` 属性（支持 realize 后动态写入）
- GPIO 外部电平注入：QOM 属性 `input`（32 位引脚电平）与 `input-mask`（置位掩码），用于按键/传感器中断测试

## 关键实现经验（改模型前必读）

1. **ROM 驱动自旋位必须自清**：RTC `CTRL` bit0/1/2 访问位、GPADC `CTRL` bit17 校准位、I2C `CTRL` `START`/`STOP` 位，若只是 RAM 存值会永久自旋。
2. **状态位 W1C**：Timer `IRQ_STATUS`、WDG `IRQ_STATUS`、GPIO `IRQ_STATUS`、ADC `DATA_STATUS` 均为写 1 清零。
3. **I2C `IRQ_FLAG` 发布时机**：Windows 墙钟虚拟时间下，字节完成定时器可能在 ROM ISR 执行 `ClrIRQFlag` 与 `while(GetIRQFlag)` 之间到期，若直接置位 `IRQ_FLAG` 会造成同级 IRQ 无法抢占、ISR 永久自旋。模型先在 `timer_cb` 置 `irq_pending` 拉高 NVIC 线，待 ISR 入口首次读 `I2C_STATUS`(0x10) 时再发布 `IRQ_FLAG`，彻底消除竞态（已连测多次通过）。
4. **SDK printf 不支持 `%llu`**：打印 64 位计数请转成 `%u` 或拆高低 32 位，否则后续格式化参数错位。

## 后续可补全外设分析与路线（按性价比排序）

| 优先级 | 外设（基址 / IRQ） | HAL 位置 | 工作量与收益评估 |
| --- | --- | --- | --- |
| P1 | **SPI0/SPI1**（`0x40005000` / `0x40006000`，IRQ 6 / 7） | `hal_spi.c` 源码链接（非 ROM） | 中：C 源码可读，状态机清晰；外接 SPI Flash/屏幕/传感器驱动可并行验证。建议参考 I2C 做 `qemu_irq` + 虚拟 SPI 从机回环 |
| P1 | **PWM**（`0x40042800`，PWM_ECT IRQ 17） | `hal_pwm.c` 源码链接 | 中低：通道占空比/周期寄存器 + 周期中断定时器（复用 `xr872_timer` 模式）；马达、蜂鸣器、背光、呼吸灯驱动受益 |
| P2 | **I2S / DMIC**（`0x40042C00` IRQ 16 / DMIC IRQ 21） | 部分 ROM、部分库 | 中高：若走内置 Codec 语音链路收益有限；外接数字麦/Codec 方案需要建模帧同步与 DMA 握手 |
| P2 | **SD/MMC**（SDC0 IRQ 2） | `hal_sdmmc` / 库 | 中高：SD 协议状态机复杂，但 QEMU 已有通用 `sdhci` / `sd` 框架可裁剪移植；无 SD 存储需求可延后 |
| P3 | **WDT 复位重启链、PM 睡眠唤醒、PRCM 时钟门控精确语义** | ROM | 中：目前复位走 QEMU `qemu_system_reset_request`（会回到 `0x00201000`），深度睡眠/唤醒源协同需结合 PM 驱动专项验证 |
| 长期限制 | **WIFIC / WiFi 射频、AEC 真实声学效果、模拟 Codec 前端** | 闭源库 + 硬件 | QEMU 不模拟 2.4 GHz RF/基带；网络协议栈可用 tap/slirp 或虚拟网卡扩展但无法验证射频指标；真板验证不可替代 |

## 待样机验证

1. 真实 Flash XIP、启动时序与 OTA 回滚
2. 内置 Codec 模拟前端、PA、麦克风/扬声器阻抗与音量标定
3. 真实 AEC/3A 算法效果与回声抑制指标（QEMU 仅验证驱动与 DMA 通路）
4. WiFi/RF 校准、天线匹配与吞吐
5. 功耗、睡眠唤醒与温升；DBG/PROD 两版电气等价性核对
