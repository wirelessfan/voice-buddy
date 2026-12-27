# XR872 共享 Wi‑Fi 与网络 port

更新时间：2026-12-27。此说明只记录本次代码、编译和 QEMU smoke 的证据，不代表真板已测试。

## 设计边界

```text
sdk/common WiFi state machine / net contract / later cloud + voice code
                         │
           xr872_wifi + xr872_net_lwip + xr872_osal
                         │
                 selected XR872 backend
               ┌─────────┴──────────┐
           real xradio WLAN     QEMU WIFIC MMIO
           RF/association/IP    synthetic association
                                  Ethernet TX/RX ring
                                       │
                           QEMU NetClient / netdev user
                                       │
                           host OS networking / NAT
```

应用使用同一份 `network_main.c`、公共 SDK 和 lwIP socket port。硬件工程只链接 `xr872_wifi_hw.c` + `xr872_backend_hw.c`；QEMU 工程只链接 `xr872_wifi_qemu.c` + `xr872_backend_qemu.c` + `port/qemu/wific.c`。选择在链接组合中完成，应用和 SDK 不查找平台宏或虚拟设备。

与最新 main 整合时保留了原有完整 peripheral/audio/P0 fixture 的 `qtest` 构建和
`fw/wific.c` 驱动，以维持既有 Linux QEMU kit / VPS 回归。本文共享后端使用
`NETWORK_ONLY=y` 的独立构建，不会用 health probe 取代原有音频上传用例。

QEMU 仍须模拟 XR872 的 Wi‑Fi 控制器寄存器、IRQ 和射频关联状态，因为 ARM guest 只能通过虚拟外设驱动；IP 数据经过虚拟 NIC 的 Ethernet 帧和 QEMU NetClient/NAT，不经过 Python `mock_ai.py`。guest netif 使用 DHCP；没有假定静态 IP 兜底。QMP `set_link` 改变虚拟网卡载波，公共 `vb_wifi_sm` 按超时、退避和显式 connect 逻辑重连。

此模拟不实现 802.11 beacon/扫描、WPA 加密/握手、RSSI、频道干扰或 RF。因此它能回归真实 XR872 guest 的 FreeRTOS/lwIP/socket/SDK 和应用状态机，不能代替天线/RF/真实 WLAN 驱动的样机验证。

## 文件分工

| 文件 | 职责 |
|---|---|
| `products/xr-buddy/port/xr872_wifi.c` | 共用 Wi‑Fi ops façade，统一 L2/L3、回调和状态 |
| `products/xr-buddy/port/xr872_wifi_hw.c` | XRadio wlan/net_ctrl observer、扫描结果和真实 STA 原语 |
| `products/xr-buddy/port/xr872_wifi_qemu.c` | 合成一个开放 AP 控制状态，适配 WIFIC 与 L3 状态 |
| `products/xr-buddy/port/xr872_net_lwip.c` | 在硬件/QEMU 共用 lwIP DNS + bounded socket ops |
| `products/xr-buddy/port/xr872_osal.c` | XR872 FreeRTOS task/mutex/semaphore/queue 和单任务调度的软件定时器 |
| `products/xr-buddy/port/qemu/wific.c` | 从 QEMU guest 驱动 WIFIC RX/TX descriptor rings，映射 lwIP netif |
| `products/xr-buddy/qemu/run-network.py` | 跨平台启动 XR872 QEMU、选择 netdev、断开/恢复 QMP link |

真实硬件联网完成条件是 STA associated 且 lwIP IPv4 地址有效；QEMU 也按同一公共状态条件报告 `VB_WIFI_CONNECTED`。扫描结果在 QEMU 是说明用途的合成 AP，不代表 RF scan。

## QEMU 构建与直连回归

先提供同一版本的 XRadio SDK、GNU ARM 编译器、XR872 ROM 和带 `xr872` 机器 + `xr872-wific` 类型的 QEMU。`ROOT_PATH`、`ROM_FILE`、`FW_AXF` 由调用环境指定；示例不覆盖或修改他人 SDK。

```bash
make -C products/xr-buddy/qemu/fw/gcc \
  ROOT_PATH=/path/to/xradio-skylark-sdk \
  CC_DIR=/path/to/arm-none-eabi/bin \
  NETWORK_ONLY=y NETWORK_HOLD_MS=14000 __CONFIG_ROM=y \
  VB_NET_BACKEND=qemu
```

本次本机验证命令实际额外传入了隔离的 SDK archive 输出路径；本机 SDK 源位于 `work/xr872-vb-repo`，隔离 archive 在 `work/xr872-network-libs`，未改写仓库内原 SDK 二进制文件。

在宿主机 LAN 上运行可访问 `GET /healthz` 的真实 gateway（允许 stub/echo model，但不能替换网络栈），然后：

```bash
python products/xr-buddy/qemu/run-network.py \
  --qemu /path/to/qemu-system-arm \
  --rom /path/to/xr872_rom.bin \
  --firmware products/xr-buddy/qemu/fw/gcc/vb_network.axf \
  --timeout 30
```

`user` netdev 是跨 Windows/Linux/macOS 最易复现的默认项，它使用宿主 OS 的实际 Wi‑Fi/有线连接和 NAT；guest 通过 `10.0.2.2` 到宿主服务。想用 OS tap/bridge 或 macOS vmnet 时，显式指定 `--network tap|bridge|vmnet-shared --net-options ...`，由宿主环境提供 bridge、权限和 DHCP；失败时 runner 不回退到另一个网络模式。QEMU 构建必须包含请求的 netdev backend。

载波故障注入需要长运行固件：

```bash
python products/xr-buddy/qemu/run-network.py \
  --qemu /path/to/qemu-system-arm \
  --rom /path/to/xr872_rom.bin \
  --firmware products/xr-buddy/qemu/fw/gcc/vb_network.axf \
  --down-after 4 --restore-after 6.5 --timeout 30
```

上面的 guest 固件须以 `NETWORK_HOLD_MS=14000` 构建。runner 检查 guest 串口中的断线/重连和重新 HTTP probe，QMP 命令响应以 QMP id 匹配；普通 QEMU event 不会被误当作完成回复。

## 实机构建与配置

硬件构建组合位于 `products/xr-buddy/firmware/gcc/`，配置头为 `firmware/prj_config.h`，选择官方 `xr872_evb_ai` board config 与真实 `wlan_sta_*` 原语。

把 `firmware/network_local.example.h` 复制为被忽略的 `firmware/network_local.h`，填入测试 AP 和可从该 LAN 访问的 health endpoint。不能复用 QEMU 的 `10.0.2.2` 地址，也不要把 SSID/password 加入 Git。硬件 `network_config.h` 设置常驻监控，由应用任务持续 pump 软件 timer 和 Wi‑Fi driver 事件；断线重试仍在公共 `vb_wifi_sm`。然后用相同 SDK 和 ROM 构建：

```bash
make -C products/xr-buddy/firmware/gcc \
  ROOT_PATH=/path/to/xradio-skylark-sdk \
  CC_DIR=/path/to/arm-none-eabi/bin __CONFIG_ROM=y
```

仅完成交叉构建不代表真实 RF/WLAN 已运行；首次上板需用 UART 核对 L3 事件、DNS、TCP、DHCP 和 gateway 可达性。真实 AP association、密码类型、断线恢复、功耗与 RF 均仍待样机验证。

## 本次验证证据

- `make -C products/xr-buddy/tests test`：共享 Wi‑Fi adapter 状态、扫描事件、L2≠L3、链路掉线、显式连接通过。
- `python -m unittest discover -s products/xr-buddy/tests -p 'test_*.py' -v`：4 项 runner/QMP 单测通过。
- `make -C sdk/common CC=gcc AR=ar test`：6 项公共测试通过。
- `python -m unittest discover -s products/linux-buddy/vps-gateway -p 'test_*.py'`：7 项网关测试通过。
- XRadio SDK 交叉编译：QEMU network app 输出 text/data/bss `93160/1540/79164` bytes；硬件 WLAN backend app `336060/2400/63116` bytes，均链接通过。
- QEMU QEMU WIFIC → DHCP → shared Wi‑Fi state machine → shared lwIP socket → 本地 VPS gateway `/healthz` 通过。QMP 载波 down → 公共 Wi‑Fi backoff → up → reconnect → 重新 probe 通过；本机运行日志在 ignored `work/network-direct/recovery-validated.log`。
- gateway 本次仅本地 stub/health path；未触发真实 ASR/模型调用。ADC→`vb_pipe`→ADPCM→`/v1/audio` 尚未并入 guest build，不能称端云语音闭环完成。

## 尚待完成

- 真板 XTAL/WLAN/RF/天线、WPA2、真实 DHCP/DNS 和长期掉线/恢复验证。
- 真实设备 token/TLS 证书验证和 HTTP transport；当前 runner smoke 仅 HTTP `GET /healthz`。
- 将前一阶段 `vb_pipe`、音频 source、`vb_session` 和 `/v1/audio` request 接到同一 guest port；此处目前验证网络公共边界和状态机，不是假装语音音频已通过 QEMU。
- 当前硬件 sample 使用 `xr872_evb_ai` 作为编译 profile。目标 EVT carrier 的板级引脚/时钟/Codec/AEC 仍要独立配置并做板级 review。
