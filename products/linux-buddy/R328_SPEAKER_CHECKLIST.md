# R328 存量智能音箱改造验证清单（`products/linux-buddy/`）

> 目标：利用二手存量全志 **R328（R328-S2 64 MB DDR2 / R328-S3 128 MB DDR3，双核 Cortex-A7，Tina Linux）** 智能音箱，作为 `products/linux-buddy/` 的真实声学与端云联动验证机。
> 价值：**零硬件画板与声学开模成本**，利用现成的麦克风阵列、调教好的音腔与常供电桌面形态，提前验证 `sdk/common` + `vps-gateway` + 宿舍组队/生日祝福信箱（见 `will/birthday_circle_gift.md`）的完整软件体验，并为社区极客提供低门槛刷机入口。

## 1. 目标机型与硬件前置核查

- [ ] **选型建议**：优先选择社区刷机资料成熟、可开 SSH/UART 的 R328 存量机型（如小爱音箱 Play 等 R328-S2 机型，二手成本低且声学腔体完整）；避开未解锁安全启动（Secure Boot 锁死）或极小 Flash 版本。
- [ ] **基础环境摸底**（拿到板子/进壳后记录）：
  - [ ] CPU / 架构与 libc：`uname -a`、`ldd --version`（确认 `arm-linux-gnueabihf` 还是 `arm-openwrt-linux-muslgnueabi`，优先静态链接避免库冲突）
  - [ ] 内存与剩余存储：`free -m`、`df -h`（确认 `/data` 或持久化分区可用空间 ≥ 4 MB）
  - [ ] 声卡与麦克风通道：`arecord -l`、`aplay -l`（确认 16 kHz / 16-bit 录音节点、播放节点，以及是否带硬件回采参考通道）
  - [ ] 物理按键与 LED：`evtest` / `/sys/class/leds`（映射通话/播放/静音键与状态呼吸灯）

## 2. `products/linux-buddy/` 适配边界（100% 复用 `sdk/common`）

严格遵循 `sdk/AGENTS.md`：只写薄 POSIX/ALSA 适配层通过 `vb_platform_register()` 注入，`sdk/common/` 不加任何 Linux `#ifdef`。

| `sdk/common` 接口 | R328 Linux 侧最小实现 | 说明 |
| :--- | :--- | :--- |
| `vb_osal_ops_t` | `pthread` + `clock_gettime(CLOCK_MONOTONIC)` | 标准 POSIX 实现，同时可用于 x86 Linux 主机仿真 |
| `vb_net_ops_t` | 标准 BSD Socket + 统一 `vb_tls_mbedtls.c` | 与 `xr-buddy` / `bk-buddy` 共用同一份 `vb_net_bsd.c` 逻辑 |
| `vb_audio_ops_t` | ALSA (`snd_pcm_open/read/write`) | 输出 16 kHz / 10 ms（160 点）单调时间戳帧；记录 DAC 播放数字 ref |
| `vb_wifi_ops_t` | 仅监听现有 Linux 网卡/IP 就绪状态 | 复用机内既有 `wpa_supplicant` 配网，不重写底层驱动 |
| `vb_session` / `vb_pipe` / `vb_inbox` | **直接复用 `sdk/common/` 源码** | 通过环境变量/配置文件注入 `vps-gateway` 公网 URL 与 Token |

## 3. 分阶段验证门禁

### 阶段 0：安全接入与原厂服务隔离
- [ ] 备份原厂关键分区（避免变砖），确认可稳定通过 UART 或 SSH 登录。
- [ ] 停用或隔离原厂云端语音守护进程，释放 ALSA 声卡独占权与内存，不修改底层 Wi-Fi 连接脚本。

### 阶段 1：交叉编译与 `sdk/common` 冒烟
- [ ] 使用对应 ARMv7hf 工具链交叉编译 `sdk/common` 单元测试（`test_common`、`test_pipe`、`test_adpcm`、`test_cloud_proto`、`test_session`）并在 R328 真机上全部通过。
- [ ] 确认静态二进制体积与运行期 RSS 内存占用（目标常驻 RSS < 4 MB，兼容 64 MB DDR2 的 R328-S2）。

### 阶段 2：真机端云语音闭环（对接 `vps-gateway`）
- [ ] 跑通 `ALSA 录音 → vb_pipe + vb_vad + vb_adpcm → POST /v1/audio → 下行语音播报` 连续 20 轮无断流、无内存增长。
- [ ] 实测真实音腔下的拾音距离、环境底噪触发率与端到端回复延迟（记录实测数据，不估测）。
- [ ] 验证拔网线/路由器重启后自动重连恢复。

### 阶段 3：多机「宿舍组队 + 生日祝福信箱」体验验证
- [ ] 准备 2 台 R328 音箱（或 1 台 R328 + 1 台 PC `host-buddy`）绑定到 `vps-gateway` 同一 `circle_id`（见 `products/linux-buddy/vps-gateway/CIRCLE_MAILBOX_PROTOCOL.md`）。
- [ ] 验证生日前提醒（`wish_prompt`）→ 按键录制原声祝福 → 定时解锁前不可见 → 到点触发提醒灯与原声连播 → 一键回谢广播全组。

### 阶段 4：长期运行与安全底线
- [ ] 配置开机自启守护进程（崩溃自动拉起）与日志轮转，避免写满 SPI NAND。
- [ ] 确认任何密钥、VPS 地址、设备 Token、个人生日数据均不入代码库，全部外置在设备持久化配置目录（权限 `0600`）。

## 4. 50 元以内二手存量音箱选型与避坑清单

> 预算口径：单台二手整机 **≤ 50 RMB**，面向 `products/linux-buddy` 低成本真机验证与极客自玩（正式礼品/定制外壳量产仍走 XR872 / BK7252N / BK7256 / BL616 自研低价板路线）。与 `voice-buddy` 实机链路相关的步骤均标注为 `待样机验证`。

### 4.1 50 元档目标机型分级

| 优先级 | 机型与平台 | 底层系统 | 二手参考价 | 刷机方式与要点 |
| :--- | :--- | :--- | :--- | :--- |
| **P0（首选）** | **小爱音箱 Mini (`LX01`)**（全志 R16） | 嵌入式 Linux（OpenWrt 系） | 30–50 RMB | 拆底盖一次接 UART TTL 进 U-Boot 刷 `open-lx01` / `xiaoai-patch` 开 SSH；自带 A/B 双 rootfs 分区（`nandc`/`nande`）方便回滚，体积小、社区工具链最完整（`待样机验证`） |
| **P1（备选）** | **小爱音箱 Play 2019 (`LX05`)**（全志 R328） | 嵌入式 Linux（Tina / OpenWrt 系） | 30–50 RMB | 同样需拆机接 TTL；**必须先排查签名**——仅未签名批次可刷，带 X.509 签名的批次直接放弃（`待样机验证`） |
| **P2（补充备选）** | **老款天猫精灵方糖 / 方糖 R (`TG_C1`)**（MT8516）或 **圆筒 `X1`**（全志 R16） | 嵌入式 Linux | 20–40 RMB | 拆壳接 CH340 TTL 焊点拿 root shell 开 SSH；拆机粘胶较麻烦、工具链偏零散，但 20 元档自带成熟声学音腔外壳，后期也可直接“借壳还魂”装自研小板（`待样机验证`） |

> 现实边界：50 元以内低价存量音箱基本没有外露调试口，“原生 Linux + 低价 + 免拆机”不可兼得。若不想自己接 TTL，可在二手平台留意已开好 SSH 的 `LX01`。

### 4.2 明确避坑清单（不建议采购）

- **小爱音箱 Play 增强版（`L05B` 无时钟 / `L05C` 带 LED 时钟）**：恒玄芯片闭源驱动 + NuttX 单体固件，缺完整开源 BSP，逆向成本高（并非 NuttX 本身难适配，而是缺公开底层驱动）。
- **签名加密批次（部分 `LX05` / 小米 AI 音箱二代 `L15A`）**：刷前若 `binwalk` 检出 `Certificate in DER format (x509 v3)` 切勿强刷，易变砖。
- **国际版小爱（`L09G` / `L05G`）**：Google Assistant 固件体系，不兼容国内补丁。
- **天猫精灵方糖 2 / 方糖 3**：后期改款硬件与校验更杂，公开 root/SSH 资料远不如初代 `TG_C1` 和 `X1`。
- **小度无屏款（R328 / RK3308）与带屏款（Android）**：无屏款缺开源刷机社区生态；带屏款跑定制 Android，偏离低成本无屏 Linux 语音伴侣定位。
- **超预算机型（> 80–200 RMB 档位）**：不符合玩具/礼品级性价比定位，不纳入验证目标。

### 4.3 `LX01`（P0）真机 Bring-up 检查项（`待样机验证`）

- [ ] 拆开底盖，用无损夹具或飞线连接主板 UART TTL（GND / TX / RX），确认上电串口可中断进入 U-Boot。
- [ ] 备份原厂分区，刷入支持 SSH 的补丁固件，确认 `nandc`/`nande` 双分区可正常回退。
- [ ] SSH 无线登录后核对 `uname -m`、`aplay -l`、`arecord -l`、空闲内存与可用存储空间。
- [ ] 交叉编译 `products/linux-buddy` 并上传运行，验证 16 kHz 单声道采播与 `vps-gateway` 联调。
