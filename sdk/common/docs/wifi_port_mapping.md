# vb_wifi 契约 × XR872 / BK7258 实际 API 映射（v0.3.0）

> 原则：**先核对两颗芯片的真实接口，再冻结抽象**。本文是 `include/vb_wifi.h` v0.3.0 与 `src/vb_wifi_sm.c` 的取据文档；`products/xr-buddy/port/wifi.c`、`products/bk-buddy/port/wifi.c` 按本文逐项对照实现。
>
> 核对日期：2026-12-26。任何后续修改头文件前，先回来更新本文。

## 0. 证据来源

| 平台 | 来源（本机/仓库可复查） |
|---|---|
| XR872 | xradio-skylark-sdk（Gitee `wukongyishuihan/xradio-skylark-sdk`）：`include/net/wlan/wlan.h`、`include/net/wlan/wlan_defs.h`、`include/net/wlan/wlan_common.h`、`project/common/framework/net_ctrl.h`、`project/example/wlan/main.c`；官方《XRADIO_WLAN_Developer_Guide-CN.pdf》（`hw_design/XR872_offical/Software软件类文档/基础组件开发指南/`） |
| BK7258 | 本地 `vendor/bekencorp/bk_avdk_smp`（`release/v3.1.1.8`）：`ap/components/bk_wifi/include/wifi_api.h`、`ap/include/modules/wifi_types.h`、`ap/include/components/event.h`、`ap/include/components/netif_types.h`、`ap/include/modules/wifi.h` |

## 0.1 结论先行

| 能力 | XR872 | BK7258 | 抽象结论 |
|---|---|---|---|
| STA 配置/连接/断开 | ✅ `wlan_sta_set_config` / `wlan_sta_enable` / `wlan_sta_connect` / `wlan_sta_disconnect` | ✅ `bk_wifi_sta_set_config` / `bk_wifi_sta_start` / `bk_wifi_sta_connect` / `bk_wifi_sta_disconnect` | 同构，收进 `vb_wifi_ops` |
| 扫描与结果 | ✅ `wlan_sta_scan_once` + `wlan_sta_scan_result` | ✅ `bk_wifi_scan_start` + `bk_wifi_scan_get_result` | 同构；**v0.2 契约缺「取结果」入口 → v0.3.0 补** |
| 事件 | ✅ `WLAN_EVENT_*`（+ `net_ctrl` 的 `NET_CTRL_MSG_NETWORK_UP/DOWN`） | ✅ `EVENT_WIFI_STA_*` / `EVENT_WIFI_SCAN_DONE` + `EVENT_NETIF_GOT_IP4` | 形态不同，port 归一为 3 个 `vb_event_t` |
| 连接状态 | ✅ `wlan_sta_state()`（只有 0/1 二值） | ✅ `bk_wifi_sta_get_link_status()`（含 state、reason_code） | port 归一为 6 态枚举，L3 由「是否已获 IP」补足 |
| SoftAP | ✅ `wlan_ap_set / enable / disable` + `net_switch_mode(WLAN_MODE_HOSTAP)` | ✅ `bk_wifi_ap_set_config / ap_start / ap_stop` | v0.2 有 `VB_WIFI_AP_ACTIVE` 却无 ops → **v0.3.0 补 `start_ap/stop_ap`** |
| 重连 | `wlan_sta_set_autoconnect`（SDK 语义待核实） | `wifi_sta_config_t.auto_reconnect_count/timeout/disable_*` | **统一由 `vb_wifi_sm` 负责**，port 关闭驱动内建重连 |

> 注意：两个 SDK 的 `wifi_*` 都只是**能力原语**。重连退避、超时、去重、幂等全部在 `vb_wifi_sm` 实现，port 不做策略。

## 1. XR872 实际 API（xradio-skylark-sdk）

| 行为 | API / 类型 | 备注 |
|---|---|---|
| 子网启动 | `wlan_sys_init()`、`net_sys_start(mode)` / `net_switch_mode(WLAN_MODE_STA \| WLAN_MODE_HOSTAP \| WLAN_MODE_MONITOR)` | 示例走 `platform_init()` 内部 `net_sys_start`，再 `net_switch_mode()`；`wlan_sys_init` 全局只生效一次，port 的 `init` 必须幂等 |
| 事件回调 | `wlan_attach(wlan_event_cb_func cb)`、`wlan_event_cb_func = void (*)(uint32_t param0, uint32_t param1)` | `param0/param1` 语义未在头文件注释中写明，**待以 SDK 内 `wlan_event_notify` 调用点核实**；也可订阅 `net_ctrl` 的 `NET_CTRL_MSG_*` |
| 事件类型 | `WLAN_EVENT_CONNECTED / DISCONNECTED / SCAN_SUCCESS / SCAN_FAILED / 4WAY_HANDSHAKE_FAILED / CONNECT_FAILED / CONNECTION_LOSS / DEV_HANG` | `net_ctrl.h` 里前 7 个与 `NET_CTRL_MSG_*` 同值，另加 `NET_CTRL_MSG_NETWORK_UP / NETWORK_DOWN`（**L3 就绪信号**） |
| STA 配置 | `wlan_sta_set(ssid, len, psk)`（简易）或 `wlan_sta_set_config(&wlan_sta_config_t)` 逐字段（`WLAN_STA_FIELD_SSID / PSK / AUTH_ALG / PROTO / KEY_MGMT / PAIRWISE_CIPHER / GROUP_CIPHER / SCAN_SSID` …） | 逐字段配置时必须同时设定 auth/proto/key_mgmt；`wlan_sta_get_config` 可读回 |
| STA 启停/连接 | `wlan_sta_enable()`（启动 STA 并自动扫描连接）、`wlan_sta_disable()`、`wlan_sta_connect()`、`wlan_sta_disconnect()`、`wlan_sta_set_autoconnect(int)` | 示例最小路径：`net_switch_mode(WLAN_MODE_STA) → wlan_sta_set(ssid,len,psk) → wlan_sta_enable()` |
| 状态 | `wlan_sta_state(&state)`：`WLAN_STA_STATE_DISCONNECTED=0` / `WLAN_STA_STATE_CONNECTED=1` | 只有二值，**不区分是否已拿到 IP** |
| 扫描 | `wlan_sta_scan_once()`、`wlan_sta_scan_result(&results)`、`wlan_sta_get_scan_result_num(&num)`、`wlan_sta_scan(&param)` | `wlan_sta_scan_results_t { wlan_sta_ap_t *ap; int size; int num; }`：调用方 `malloc(size * sizeof(wlan_sta_ap_t))`，SDK 填 `num` 项，用完调用方 `free`；`wlan_sta_ap_t` 含 `ssid(wlan_ssid_t{ssid[], ssid_len})`、`bssid[6]`、`channel`、`rssi`、`wpa_flags/wpa2_*` 等 —— **`ssid` 不是 NUL 结尾字符串，需按 `ssid_len` 拷贝** |
| SoftAP | `wlan_ap_set(ssid, len, psk)`、`wlan_ap_disable()`、`wlan_ap_enable()`、`wlan_ap_set_config(&cfg)`（`WLAN_AP_FIELD_CHANNEL` 等）、`wlan_ap_get_config`、`wlan_ap_sta_num` | 示例顺序：`net_switch_mode(WLAN_MODE_HOSTAP) → wlan_ap_disable() → wlan_ap_set() → wlan_ap_enable()`；改配置前必须先 disable |
| 其他（不进最小契约） | `wlan_sta_wps_*`、smartconfig（`XRADIO_WLAN_Config_Developer_Guide`）、monitor、fast connect 指南 | 走扩展能力，见 §6 |

## 2. BK7258 实际 API（`release/v3.1.1.8`）

| 行为 | API / 类型 | 备注 |
|---|---|---|
| 初始化 | `bk_wifi_init()`（`wifi_api.h:103`） | 幂等由 port 保证（成功一次即可） |
| 事件注册 | `bk_event_register_cb(EVENT_MOD_WIFI, EVENT_WIFI_*, handler, arg)`，handler 签名 `bk_err_t (*)(void *arg, event_module_t module, int event_id, void *data)`；`bk_event_unregister_cb(...)` | 与 `bk_wifi_init` 一样在 `init` 中一次完成；事件在系统事件上下文分发，回调不得阻塞 |
| STA 事件 | `EVENT_WIFI_SCAN_DONE`、`EVENT_WIFI_STA_ASSOCIATED`、`EVENT_WIFI_STA_CONNECTED`、`EVENT_WIFI_STA_DISCONNECTED`、`EVENT_WIFI_STA_GOT_IPV6` | L2 关联与「拿到 IPv4」不是同一个事件 |
| 网络事件 | `EVENT_MOD_NETIF` + `EVENT_NETIF_GOT_IP4`（`netif_types.h`） | **L3 就绪信号** |
| STA 配置 | `wifi_sta_config_t { ssid, password, security, bssid, channel, auto_reconnect_count, auto_reconnect_timeout, disable_auto_reconnect_after_disconnect, ip/netmask/gw/dns1 … }` → `bk_wifi_sta_set_config(&cfg)` | 必须显式填 `security`；`reserved[32]` 必须为 0；连接中对已连接 STA 调用会触发重连 |
| STA 启停/连接 | `bk_wifi_sta_start()`（配置后启动并自动连接）、`bk_wifi_sta_stop()`、`bk_wifi_sta_connect()`（需先 start）、`bk_wifi_sta_disconnect()` | `start` 已启动时调用被忽略并返回 `BK_OK`；要重启先 `stop` |
| 状态 | `bk_wifi_sta_get_link_status(&wifi_link_status_t)`（含 `state`、`reason_code`）、`bk_wifi_sta_get_linkstate_with_reason()` | 归一时 `VB_WIFI_CONNECTED` 还要叠加「已获 IP」 |
| 扫描 | `bk_wifi_scan_start(&wifi_scan_config_t)`、`bk_wifi_scan_get_result(&wifi_scan_result_t)`、`bk_wifi_scan_free_result(&r)`、`bk_wifi_scan_stop()` | 完成事件 `EVENT_WIFI_SCAN_DONE`，结果 `{ int ap_num; wifi_scan_ap_info_t *aps; }`，每项 `{ ssid[ ], bssid[6], rssi, channel, security }`；`aps` 由 SDK 分配，**必须 `bk_wifi_scan_free_result` 释放** |
| SoftAP | `wifi_ap_config_t { ssid, password, channel, security, hidden, … }` → `bk_wifi_ap_set_config(&cfg)`、`bk_wifi_ap_start()`、`bk_wifi_ap_stop()` | `channel=0` 表示默认；`security` 需显式填 |
| 其他（不进最小契约） | `bk_wifi_twt_setup/teardown`、`bk_wifi_sta_pm_enable/disable`、`bk_wifi_capa_config`、快连（`is_user_fast_connect`）、企业认证、raw/monitor | 走扩展能力，见 §6 |

## 3. `vb_wifi_ops_t` v0.3.0 逐函数映射

```c
typedef struct vb_wifi_ops {
    int (*init)(void *ctx, void (*on_event)(void *ctx, vb_event_t ev, const void *data), void *event_ctx);
    int (*scan)(void *ctx);
    int (*get_scan_result)(void *ctx, vb_wifi_scan_ap_t *out, uint8_t cap, uint8_t *out_count);
    int (*connect)(void *ctx, const vb_wifi_cfg_t *cfg);
    int (*disconnect)(void *ctx);
    int (*start_ap)(void *ctx, const vb_wifi_ap_cfg_t *cfg);
    int (*stop_ap)(void *ctx);
    vb_wifi_state_t (*get_state)(void *ctx);
} vb_wifi_ops_t;
```

| 函数 | BK7258 port 步骤（`bk-buddy/port/wifi.c`） | XR872 port 步骤（`xr-buddy/port/wifi.c`） | 共同注意 |
|---|---|---|---|
| `init` | `bk_wifi_init()`（一次）；`bk_event_register_cb` 注册 `SCAN_DONE`、`STA_CONNECTED`、`STA_DISCONNECTED` 以及 `EVENT_MOD_NETIF/EVENT_NETIF_GOT_IP4`；保存 `on_event/event_ctx` | 确保 `net_sys_start(WLAN_MODE_STA)`/`net_switch_mode(WLAN_MODE_STA)` 完成；`wlan_attach(cb)`；必要时 `wlan_sta_set_autoconnect(false)` 关闭 SDK 自动重连；保存回调 | **幂等**：重复调用直接 `VB_OK`，不得重复注册回调 |
| `scan` | `bk_wifi_scan_start(&scan_cfg)`；`EVENT_WIFI_SCAN_DONE` 到达后 `bk_wifi_scan_get_result` → 拷进 port 内静态缓存 → `bk_wifi_scan_free_result`；对外发 `VB_EVENT_WIFI_SCAN_DONE` | `wlan_sta_scan_once()`；`SCAN_SUCCESS/SCAN_FAILED`（或超时轮询 `wlan_sta_get_scan_result_num`）后 `wlan_sta_scan_result`（调用方 `malloc` 结果数组→拷贝→`free`）；发 `SCAN_DONE` | 发起时若正在扫描返回 `VB_ERR_BUSY`；结果缓存到下一次 scan 前有效 |
| `get_scan_result` | 从 port 缓存拷出（不持有 SDK 指针） | 同左（拷贝时按 `ssid_len` 截断并补 `\0`） | 不分配内存；`out==NULL \|\| cap==0` 时只回总数；无扫描结果返回 `VB_ERR_STATE`；`out_count` 为实际写入条数（`≤ cap`） |
| `connect` | 填 `wifi_sta_config_t`：`ssid`、`password`、`security`（空密码 → OPEN，否则 WPA2-PSK，枚举名以 `wifi_types.h` 为准）、关闭内建重连（`auto_reconnect_count/timeout` 置 0 或按 SDK 语义禁用）；`bk_wifi_sta_set_config` → 未 start 则 `bk_wifi_sta_start()`，已 start 则 `bk_wifi_sta_connect()` | `net_switch_mode(WLAN_MODE_STA)`（若此前在 AP）；`wlan_sta_disable()`；`wlan_sta_set(ssid, strlen, pass? pass : NULL)`（或逐字段 `wlan_sta_set_config` 显式设 AUTH_ALG/PROTO/KEY_MGMT/PAIRWISE）；`wlan_sta_enable()` 发起连接 | 拷贝 `ssid/pass` 到 port 内；同时只允许一个连接目标；**`auto_reconnect` 与 `connect_timeout_ms` 由 `vb_wifi_sm` 消费，port 不实现重连/超时** |
| `disconnect` | `bk_wifi_sta_disconnect()`（必要时 `bk_wifi_sta_stop()` 以取消进行中的连接） | `wlan_sta_disconnect()`（必要时 `wlan_sta_disable()`） | 幂等（未连接也返回 `VB_OK`）；取消进行中的尝试；同步上报的 `DISCONNECTED` 若已被 SM 忽略无害 |
| `start_ap` | 填 `wifi_ap_config_t`（`ssid/password/channel/security`）→ `bk_wifi_ap_set_config` → `bk_wifi_ap_start` | `net_switch_mode(WLAN_MODE_HOSTAP)` → `wlan_ap_disable()` → `wlan_ap_set(ssid,len,pass)` → 可选 `wlan_ap_set_config(WLAN_AP_FIELD_CHANNEL)` → `wlan_ap_enable()` | 只允许在 STA 未连接时调用（SM 保证）；密码为空 = 开放 |
| `stop_ap` | `bk_wifi_ap_stop()` | `wlan_ap_disable()`（下次连 STA 时 `net_switch_mode(WLAN_MODE_STA)`） | 失败时保留 AP 状态返回错误码 |
| `get_state` | 读 `bk_wifi_sta_get_link_status` + IP 是否就绪（`EVENT_NETIF_GOT_IP4` 缓存）→ 映射 6 态 | 读 `wlan_sta_state` + port 记录的「connect 已请求/已拿 IP」→ 映射 6 态 | **`VB_WIFI_CONNECTED` 仅代表 L3 就绪**；SM 不依赖它推进状态，供上层对账/诊断 |

### 3.1 事件归一（port → `vb_event_t`）

| `vb_event_t` | BK7258 来源 | XR872 来源 | data（`vb_wifi_event_info_t`） |
|---|---|---|---|
| `VB_EVENT_WIFI_SCAN_DONE` | `EVENT_WIFI_SCAN_DONE` | `WLAN_EVENT_SCAN_SUCCESS` / `SCAN_FAILED` / `NET_CTRL_MSG_WLAN_SCAN_FAILED` | `scan_count`=扫描到的 AP 数（截断 255）；失败时 `reason != NONE` |
| `VB_EVENT_WIFI_CONNECTED` | **`EVENT_NETIF_GOT_IP4`**（不是 `EVENT_WIFI_STA_CONNECTED`，后者只是 L2） | **`NET_CTRL_MSG_NETWORK_UP`**（或「`wlan_sta_state()==CONNECTED` 且 netif 已获 IP」的 port 合成） | `reason=NONE` |
| `VB_EVENT_WIFI_DISCONNECTED` | `EVENT_WIFI_STA_DISCONNECTED`（`reason_code` 映射） | `WLAN_EVENT_DISCONNECTED / CONNECT_FAILED / CONNECTION_LOSS / 4WAY_HANDSHAKE_FAILED`（以及 `NET_CTRL_MSG_NETWORK_DOWN` 期间的状态变化） | `reason` 见 §3.2 |

> 规则：**`CONNECTED` = L3 就绪（已获 IP）**。L2 关联只算 `CONNECTING` 的内部过程，不对外发事件。

### 3.2 断线/失败原因 `vb_wifi_reason_t` 归一

| `vb_wifi_reason_t` | XR872 | BK7258 |
|---|---|---|
| `VB_WIFI_REASON_NONE` | — | — |
| `VB_WIFI_REASON_AUTH_FAIL` | `WLAN_EVENT_4WAY_HANDSHAKE_FAILED` | `WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT` / `WIFI_REASON_MIC_FAILURE` 等认证类 `reason_code` |
| `VB_WIFI_REASON_NO_AP_FOUND` | `CONNECT_FAILED`（AP 未找到时） | 扫描/关联阶段找不到目标 AP 对应的 `reason_code` |
| `VB_WIFI_REASON_TIMEOUT` | SM 自己的超时 | SM 自己的超时（port 不需要生成） |
| `VB_WIFI_REASON_CONNECTION_LOST` | `WLAN_EVENT_CONNECTION_LOSS` | 已连接后的 `EVENT_WIFI_STA_DISCONNECTED`（非用户主动） |
| `VB_WIFI_REASON_USER_DISCONNECT` | SM 生成的本地原因 | SM 生成的本地原因 |
| `VB_WIFI_REASON_OTHER` | 其它 `CONNECT_FAILED` / `DEV_HANG` | 其它 `reason_code` |

> 精确的 `wifi_err_reason_t` → `vb_wifi_reason_t` 子集在 `bk-buddy/port/wifi.c` 内以 `switch` 显式列出；无法识别的统一 `OTHER`，**不得把平台枚举值直接塞进 `reason`**。

### 3.3 状态归一（`vb_wifi_state_t`）

| `vb_wifi_state_t` | 条件 |
|---|---|
| `VB_WIFI_IDLE` | 未发起连接、未在扫描、未开 AP |
| `VB_WIFI_SCANNING` | port 正在执行 scan |
| `VB_WIFI_CONNECTING` | 已调用 connect，L2 关联或 DHCP 尚未完成 |
| `VB_WIFI_CONNECTED` | **L3 就绪**（已获 IP） |
| `VB_WIFI_DISCONNECTED` | 曾连接/尝试后失败且当前无连接（port 记录） |
| `VB_WIFI_AP_ACTIVE` | SoftAP 已启动 |

> XR872 驱动只有 `CONNECTED/DISCONNECTED` 二值 + netif IP，其余由 port 内部标志补齐（近似即可，**权威状态在 `vb_wifi_sm`**）。

## 4. 职责边界：什么归 port，什么归 `vb_wifi_sm`

| 关注点 | port | `vb_wifi_sm` |
|---|---|---|
| 芯片 API 调用、句柄/内存释放、模式切换 | ✅ | ❌ |
| 事件去重/顺序（驱动可能重复或乱序上报） | ❌（原样上抛） | ✅（按当前状态过滤并计数） |
| 连接超时、扫描超时 | ❌ | ✅（osal 定时器） |
| 自动重连 + 指数退避 + 抖动 + 上限 | ❌（必须关闭驱动内建重连） | ✅ |
| 手动断开后禁止自动重连 | ❌ | ✅ |
| 凭据保存 | ❌（上层存储负责） | ✅ 仅保存当前目标字符串 |
| L2/L3 归一 | ✅ | ❌（只消费归一结果） |

## 5. v0.3.0 契约修订记录（相对 v0.2.0）

1. 新增 `vb_wifi_scan_ap_t { ssid[33], bssid[6], channel, rssi, security }` 与 `vb_wifi_security_t`。
2. 新增 `vb_wifi_event_info_t { reason, scan_count }`；事件 `data` 统一指向它（生命周期：仅回调期间有效；可为 NULL）。
3. 新增 `vb_wifi_reason_t`。
4. `vb_wifi_ops_t` 新增 `get_scan_result`、`start_ap`、`stop_ap`（`get_scan_result`/`start_ap`/`stop_ap` 允许为 NULL → 调用返回 `VB_ERR_NOT_SUPPORTED`）。
5. 新增 `vb_wifi_ap_cfg_t { ssid, pass, channel }`。
6. 明确 `init` 幂等、`VB_EVENT_WIFI_CONNECTED` = L3 就绪、port 不实现重连/超时策略。
7. `vb_wifi_cfg_t` 字段语义收紧：`connect_timeout_ms`、`auto_reconnect` 由 SM 消费，port 忽略。

## 6. 不进入最小契约的平台特性（扩展能力）

| 特性 | XR872 | BK7258 | 处理方式 |
|---|---|---|---|
| SmartConfig / AirKiss | `wlan_smart_config_*`、`wlan_airkiss` | 厂商支持（以 SDK 为准） | 配网协议放在 app 层；配网期间用 `start_ap/stop_ap` 或平台扩展命令 |
| WPS | `wlan_sta_wps_pbc/pin_*` | `bk_wifi_*` 对应能力按需 | 不进 v0.3.0 |
| TWT / 低功耗 Wi-Fi | —（XR872 用 PM 指南） | `bk_wifi_twt_setup/teardown`、`bk_wifi_sta_pm_enable` | `vb_pm` 阶段以扩展命令透传 |
| 快连 | `XRADIO_WLAN_Cold_Start_Fast_Connection` | `is_user_fast_connect`、`bssid/channel` | 后续可选优化 |
| WPA3-SAE / 企业认证 | 文档未确认 WPA3 支持（**待核实**） | `WIFI_SECURITY_TYPE_SAE` / enterprise 字段 | 当前 `vb_wifi_cfg_t` 只覆盖开放/WPA2-PSK；扩展前必须核实 XR872 能力 |
| 指定 BSSID/信道/静态 IP | `wlan_sta_set_config` 可逐字段扩展 | `wifi_sta_config_t` 已带 | 需要时扩展 `vb_wifi_cfg_t`（新版本） |
| Monitor / raw | `wlan_monitor_*` | `bk_wifi_monitor_*` | 不在产品范围 |

## 7. 待实机核实（不得写进契约假设）

- XR872 `wlan_attach` 回调 `param0/param1` 的准确语义（以 SDK 内 `wlan_event_notify` 调用点为准）；`net_ctrl` 消息的接收入口（`net_sys` 现有用法）。
- XR872 `wlan_sta_set_autoconnect(int)` 的确切行为（用于关闭驱动内建重连）。
- XR872 是否支持 WPA3-SAE / 是否支持 `wlan_ap_set_config` 的 channel 在运行期生效。
- BK7258 `EVENT_NETIF_GOT_IP4` 的 `event_data` 结构与静态 IP 场景下是否仍触发。
- BK7258 `bk_wifi_scan_get_result`/`bk_wifi_scan_free_result` 的调用线程约束（需在事件回调线程还是可切到任务）。
- 两平台的 DHCP 失败语义（L2 连上但拿不到 IP 时是否上报、如何超时）——当前由 `vb_wifi_sm` 的连接超时兜底。

## 8. port 实现检查清单

- [ ] `init` 幂等；只注册一次事件回调；保存 `on_event/event_ctx`
- [ ] `connect` 显式填写安全模式；关闭驱动内建自动重连；不阻塞、不分配整帧
- [ ] `CONNECTED` 只在 L3 就绪（IP 已获）后上报，且携带 `reason=NONE`
- [ ] `DISCONNECTED` 一律带归一后的 `reason`（`vb_wifi_reason_t`，不泄漏平台枚举）
- [ ] `get_scan_result` 不分配内存；`out_count ≤ cap`；`ssid` 按长度截断补 `\0`
- [ ] 扫描结果/驱动事件内存按 SDK 要求释放（`bk_wifi_scan_free_result` / `free`）
- [ ] `start_ap/stop_ap` 前确认 STA 已空闲（SM 保证调用前提），XR872 正确处理 `net_switch_mode`
- [ ] 事件回调只做「状态缓存 + 调 `on_event`」，不执行阻塞网络/音频操作
- [ ] 所有返回码翻译为 `VB_ERR_*`（模块错误可落在 `VB_ERR_WIFI_BASE` 段）
- [ ] 在 host-buddy `make test` 等价用例（超时、重复事件、失败原因、AP 切换）上跑通后再进真板
