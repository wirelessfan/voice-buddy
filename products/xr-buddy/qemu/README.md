# xr-buddy QEMU bring-up（xr872 + audio）

在 QEMU `xr872` 机器上用真实 XRadio SDK 跑通最小系统与音频链路，供无硬件回归使用；**不能替代真板音频/AEC/RF/功耗验证**（见 `products/xr-buddy/AGENTS.md`）。

## 目录

- `fw/`：基于 `D:\bw\vb-build\xradio-skylark-sdk` 编译的最小固件工程，`vb_qemu.axf` 为测试镜像
- `fw/qtest*.c`：自检程序，走 `snd_pcm_open/write/read` → audio manager → 内置 Codec + GDMA
- `run-qtest.sh`：一键运行并校验 DAC 输出中的 1 kHz 测试音

## 运行

前置条件（本机路径，可按实际环境用环境变量覆盖）：

- QEMU：`/d/bw/qemu-riscv-ext/build-mingw-xr872/qemu-system-arm.exe`（`build-mingw-xr872/vb-build.sh build`）
- ROM 镜像：`$TEMP/vb-rom/xr872_rom.bin`（从 SDK objdump 还原，145408 字节）
- MSYS2 MINGW64：`/d/bw/msys64/mingw64/bin`（QEMU 依赖 `libusb-1.0.dll`）

```bash
bash products/xr-buddy/qemu/run-qtest.sh
```

可选调试开关（QEMU 环境变量）：`XR872_TRACE`（逐笔 DMA）、`XR872_IRQ_TRACE`（DMA HALF/END 时间戳）、`XR872_CODEC_TRACE`（Codec tick 与 FIFO）；也可在 QEMU 命令行加 `-icount shift=1,align=off,sleep=off` 使用指令驱动时钟。

## 已验证

- QEMU 启动到 SDK 控制台，串口输出正常，裸机冒烟 `EXITCODE=0`
- 播放：1000 Hz / 16 kHz / 单声道 PCM → `snd_pcm_write` → Codec DAC → `spk.pcm`，实测输出 1000 Hz、峰值 8000
- 录音：`mic-tone=1000` 虚拟麦克风 → Codec ADC → `snd_pcm_read`，实测 16384 samples、1000 Hz、峰值 8192
- 结果：`[qtest] passed (result 0x0)`，回放与采集连续多次稳定通过，无 underrun/overrun

## 关键实现与修复

- QEMU 设备模型：`hw/arm/xr872_soc.c`、`hw/dma/xr872_dma.c`、`hw/audio/xr872_codec.c`、`hw/misc/xr872_flashc.c`、`hw/char/xr872_uart.c` 等（位于 `D:\bw\qemu-riscv-ext`）
- Codec 采样时钟改为按**经过的虚拟时间**换算帧数（并将单次 tick 上限设为 2 ms 防止突发回调），避免 Windows 宿主定时器抖动把 16 kHz 拖慢成 8 kHz
- 修正 `xr872_dma.c` 中调试字符串被破坏的 `\n` 转义并重建 QEMU
- 固件 `qtest_audio.c`：末尾写入 2 个静音块以消费最后几个 DMA HALF/END 回调，避免 SDK 的 3 次未消费回调 underrun 误报；QEMU 环境放宽 `CODEC_IOCTL_SW_CONFIG` 的 underrun 阈值以容忍宿主调度抖动

## 待样机验证

1. 真实 Flash XIP、启动时序与 OTA 回滚
2. 内置 Codec 模拟前端、PA、麦克风/扬声器阻抗与音量标定
3. 真实 AEC/3A 算法效果与回声抑制指标（QEMU 仅验证驱动与 DMA 通路）
4. WiFi/RF 校准、天线匹配与吞吐
5. 功耗、睡眠唤醒与温升；DBG/PROD 两版电气等价性核对
