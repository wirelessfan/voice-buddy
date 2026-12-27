# xr-buddy

XR872 共用应用和 SDK 的硬件适配目录。QEMU 和真实硬件使用同一套
`sdk/common`、FreeRTOS、OSAL façade、Wi‑Fi policy state machine、lwIP socket port
和 network application。唯一在链接配置选择的差异是 Wi‑Fi driver backend：
真实硬件调用 XRadio WLAN API；QEMU 使用 guest XR872 WIFIC controller，经 QEMU
NetClient/NAT 收发 Ethernet 帧。

QEMU 仍模拟 XR872 Wi‑Fi 控制寄存器和射频关联状态；NetClient 接宿主的真实
Windows/Linux/macOS 网络连接。它不启动 Python `mock_ai.py`，也不模拟 802.11 RF、
WPA handshake、天线、功耗或音频质量。

本次 QEMU DHCP、共享 lwIP HTTP health probe 和 QMP 断网/重连的流程，以及
XRadio SDK hardware backend build 命令和证据，见
[`docs/xr872-shared-network-backend.md`](../../docs/xr872-shared-network-backend.md)。

当前网络 smoke 是 P0 的公共端口接线验证。`vb_pipe`/ADPCM/audio upload 与真实 ASR
尚未接入 guest；真实 XR872 RF 与音频性能仍待样机验证。
