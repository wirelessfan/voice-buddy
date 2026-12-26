# vb_ota 契约 × XR872 / BK7258 实际 API 映射（v0.4.0）

> 原则：**先核对两颗芯片的真实 OTA 接口，再冻结抽象**。本文是 `include/vb_ota.h` v0.4.0 与 `src/vb_ota_sm.c` 的取据文档；`products/xr-buddy/port/ota.c`、`products/bk-buddy/port/ota.c` 按本文逐项对照实现。
>
> 核对日期：2026-12-26。任何后续修改头文件前，先回来更新本文。

## 0. 证据来源

| 平台 | 来源（本机/仓库可复查） |
|---|---|
| XR872 | xradio-skylark-sdk（Gitee `wukongyishuihan/xradio-skylark-sdk`，HEAD `16624d5`）：`include/ota/ota.h`、`include/ota/ota_opt.h`、`include/image/image.h`、`src/ota/ota.c`、`src/image/image.c`、`project/common/cmd/cmd_ota.c`；官方《XRADIO_OTA_Developer_Guide-CN.pdf》（`hw_design/XR872_offical/Software软件类文档/基础组件开发指南/`） |
| BK7258 | 本地 `vendor/bekencorp/bk_avdk_smp`（`release/v3.1.1.8`）：`ap/include/modules/ota.h`、`ap/components/ota/ota.c`、`ota_common.c`、`ota_base_drv.c`、`ota_security/security_ota.c`、`ota_nosecurity/ota_http.c`、`ota/include/bk_private/bk_ota_private.h`、`ap/components/bk_init/bk_init.c`、`ap/components/bk_startup/system_main.c`、`ap/include/driver/flash_partition.h`；本地 `vendor/bekencorp/bk_solution_ai`（`release/v3.1.1.8`）：`projects/volc_rtc_ab/partitions/bk7258/auto_partitions.csv`、`config/bk7258_ap/config`、`projects/beken_genie/ap/config/bk7258_ap/config` |

## 0.1 结论先行

| 能力 | XR872 | BK7258 | 抽象结论 |
|---|---|---|---|
| 双镜像槽 | ✅ image0 / image1（ping-pong 或压缩升级，`__CONFIG_OTA_POLICY` 0x00 / 0x01） | ✅ `BK_PARTITION_APPLICATION`（A）/ `BK_PARTITION_S_APP`（B），参考 `volc_rtc_ab` 分区表 `primary_ap_app` / `s_app` | 收进抽象：只暴露 `begin/write/verify_and_switch`，槽位选择由 port 内部完成 |
| 流式写入 | ✅ `ota_push_init` → `ota_push_start` → `ota_push_data` → `ota_push_finish` → `ota_push_stop` | ⚠️ 公开 API 是整包 URL 下载（`bk_ota_start_download` / `bk_http_ota_download`）；分块原语在 `bk_private/bk_ota_private.h`：`ota_do_init_operation` + `bk_ota_process_data` + `ota_do_deinit_operation` | 契约按「chunk 流」抽象；BK port 用分块原语，**不用**会整包下载并自动重启的高层 URL 接口 |
| 校验 | ✅ 镜像尾部 `ota_verify_data_t`（magic `0x0055AAFF`），CRC32/MD5/SHA1/SHA256；`ota_push_finish` 内完成 | ⚠️ 无安全版：RBL 头 hash 校验 `ota_do_hash_check()`（需 `CONFIG_OTA_HASH_FUNCTION`）；有安全版走转引擎/签名（`security_ota.c`） | 校验细节全部放 port；`verify_and_switch` 成功即「已校验 + 已布防」 |
| 切换（下次启动目标） | `ota_verify_image()` 内 `image_set_cfg({seq=目标, state=VERIFIED})`，**立即永久** | `bk_ota_update_partition_flag()` 写 12 字节 OTA 头 `[final=旧, temp=新, custm=1]` | 统一 `verify_and_switch`：只布防、不重启；重启由应用/平台做 |
| 运行后再确认 | ❌ **不存在** confirm / rollback API；新镜像校验通过即永久，启动后崩溃不会自动回退 | ✅ `bk_ota_confirm_update_partition(CONFIRM_EXEC_A/B)`；MCUboot 路径 `bk_ota_accept_image()`（`CONFIG_TFM_FWU`） | `vb_ota_info_t.rollback_supported` 表达差异：XR872 恒 `false`；BK 为 `true`（需 A/B 配置） |
| 回滚 | ❌ 无 API（只能重新 OTA 旧镜像）；写入/校验失败时引导元数据未改 → 仍启动旧镜像 | ⚠️ 反写最终执行标志（`bk_ota_confirm_update_partition(旧槽)` 或 `ota_write_flash`）；MCUboot 不 accept 即自动回退；bootloader 对 temp 标志的具体回退行为**待实机核实** | `rollback` 允许为 NULL；不支持返回 `VB_ERR_NOT_SUPPORTED`；`vb_ota_sm` 超时自动回滚仅对 `rollback_supported` 平台生效 |
| 掉电安全 | 分界点在 `ota_push_finish()` 内的 `image_set_cfg`：之前断电→旧镜像；之后断电→新镜像（已校验） | 分界点在 `bk_ota_update_partition_flag()` 写 OTA 头；之前断电→`final` 仍指向旧槽；之后→`temp` 指向新槽由 bootloader 试运行 | 契约要求：`verify_and_switch` 返回错误时引导元数据必须仍指向旧槽 |
| 当前运行槽/状态读取 | `image_get_cfg(&cfg)`、`image_get_ota_param()->running_seq`、`image_get_size()` | `bk_ota_get_current_partition()`；读 `BK_PARTITION_OTA_FINA_EXECUTIVE` 前 12 字节判 flags | 收进 `get_info`：只返回平台能从引导元数据读到的持久状态（`IDLE` / `PENDING_CONFIRM`） |

> 两个平台的共同点只有三件事：**非运行槽写入、全量校验、切/布防引导目标**。差异全部被 `vb_ota_ops_t` 的返回值与 `vb_ota_info_t` 吸收，策略（何时算下载完、何时确认、超时多久回滚）统一在 `vb_ota_sm`。

---

## 1. XR872 实际 OTA 机制（xradio-skylark-sdk）

### 1.1 Flash 布局与引导策略

- 布局：`Bootloader(32K) | OTA 区域(默认 4K) | image0 | image1`。
  - `__CONFIG_OTA_POLICY == 0x00`（默认，ping-pong）：image0 / image1 等大（`img_max_size`）；OTA 时写**另一个**槽，`ota_push_*` 默认 `ota_skip_size = bl_size`（跳过镜像头 32K bootloader）。
  - `__CONFIG_OTA_POLICY == 0x01`（压缩升级）：固定 image0 为运行槽，image1 存压缩包（`img_xz_max_size`），启动时 bootloader 解压到 image0 并在 `__CONFIG_BOOTLOADER` 分支写 `cfg = {update_seq, UNVERIFIED}`（仅 bootloader 内可见）。
- OTA 区域保存 `image_cfg_t { image_seq_t seq; image_state_t state; }`（`image.h`；指南中写作 `image_raw_cfg_t{raw_seq, raw_state}`，同义）。
- 启动选择（`src/image/image.c` `image_init_running_seq()`）：
  - `bl_ver >= 0.3`：`state == IMAGE_STATE_VERIFIED` → 运行 `cfg.seq`；否则回退 `seq = 0`；
  - `bl_ver == 0.2`：`VERIFIED` → `cfg.seq`，否则 `(cfg.seq + 1) % 2`；
  - `bl_ver < 0.2`：直接 `cfg.seq`（忽略 state）。
- **没有「试运行计数 / 未确认回滚」**：只要 `cfg.state == VERIFIED` 且 `cfg.seq = 1`，bootloader 每次都启动 image1；新固件运行期崩溃不会自动回到 image0。

### 1.2 实际 API（`include/ota/ota.h`）

| 行为 | API / 类型 | 备注 |
|---|---|---|
| 初始化/反初始化 | `ota_status_t ota_init(void)`、`void ota_deinit(void)` | `ota_init` 读 `image_get_ota_param()`；`ota_push_init()` 等价于它 |
| 流式写入 | `ota_push_init()` → `ota_push_start()`（擦除目标槽）→ `ota_push_data(uint8_t *data, uint32_t size)` → `ota_push_finish()` → `ota_push_stop()` | `ota_push_start` 默认跳过 `bl_size`（ping-pong）；`ota_push_data` 超槽容量返回 `OTA_STATUS_ERROR`；`ota_push_finish` 做 `image_check_sections()` + `ota_verify_image()`，成功后 `ota_cb(OTA_UPGRADE_SUCCESS)` |
| 跳过字节 | `ota_status_t ota_set_skip_size(int32_t skip_size)` | 默认 `-1` → 使用 `bl_size`（ping-pong）或 0（压缩） |
| 进度回调 | `ota_status_t ota_set_cb(ota_callback cb)`；`void cb(ota_upgrade_status_t status, uint32_t data_size, uint32_t percentage)` | 状态：`STOP / START / SUCCESS / FAIL / UPDATING` |
| 校验数据 | `ota_get_verify_data(ota_verify_data_t *data)`；`ota_verify_data_t` 尾随镜像末尾（magic `0x0055AAFF`，`ov_type` 指定算法） | `ota_verify_image(OTA_VERIFY_NONE, NULL)` 表示镜像不带 verify data |
| 校验并改配置 | `ota_verify_image(ota_verify_t verify, uint32_t *value)` | 校验通过后 `image_set_cfg({ seq = 目标槽, state = IMAGE_STATE_VERIFIED })`；**这一步即永久切换** |
| 整包路径（不进契约） | `ota_get_image(OTA_PROTOCOL_FILE \| OTA_PROTOCOL_HTTP, url)` | 内部 `ota_update_image_process` 完成擦除+下载+`image_check_sections`，仍需 `ota_verify_image` + `ota_reboot` |
| 重启 | `void ota_reboot(void)`（`HAL_WDG_Reboot()`） | 应用调用；契约的 ops **不负责**重启 |
| 读取状态 | `image_get_cfg(&cfg)`、`image_get_ota_param()->running_seq`、`image_get_size()`、`image_set_cfg()` | `image_get_size()` / `image_set_cfg` 在 SDK 中由 image 模块提供（部分位于 ROM 预编译），port 引用前须在目标 SDK 链接验证 |

### 1.3 XR872 的 `get_info` 取值

| 字段 | 取值 |
|---|---|
| `state` | 恒 `VB_OTA_IDLE`（`cfg.state == VERIFIED` 是常态，不是待确认） |
| `rollback_supported` | `false` |
| `image_size` | `image_get_size()`；不可读时 0 |
| `version` | XR872 OTA API 无版本字符串接口：由应用常量传入或留空串；不得猜测 |

> 注意：`ota_push_finish()` 之后、`ota_reboot()` 之前，`cfg.seq` 已指向新槽而 `running_seq` 仍是旧槽——这是「已布防等重启」，**不是** `PENDING_CONFIRM`。

---

## 2. BK7258 实际 OTA 机制（`release/v3.1.1.8`）

### 2.1 A/B 槽与引导元数据

- 分区（`volc_rtc_ab/partitions/bk7258/auto_partitions.csv`）：`primary_ap_app`（A，`BK_PARTITION_APPLICATION`）、`s_app`（B，`BK_PARTITION_S_APP`）、`ota_fina_executive`（4K，`BK_PARTITION_OTA_FINA_EXECUTIVE`，存 OTA 标志）。
- 标志位于 `BK_PARTITION_OTA_FINA_EXECUTIVE` 起始 16 字节内（`ota_common.c`）：
  | 偏移 | 名称 | 取值 |
  |---|---|---|
  | 0x0 | `OTA_FINA_EXEC_FLAG` | 最终执行槽：`0` = A，`1` = B（`0xFF` 按 A 处理） |
  | 0x4 | `OTA_TEMP_EXEC_FLAG` | 临时执行槽：`0` = A，`1` = B（写 OTA 头时 = 目标槽） |
  | 0x8 | `OTA_CUSTM_CONF_FLAG` | `0x1` = 已完成 OTA 待确认；`0x3` = 确认 A；`0x4` = 确认 B（`CONFIRM_EXEC_A/B`） |
  | 0xC | `OTA_DOWNLOAD_STATUS_FLAG` | 宏定义 `0xFE` 开始 / `0xFC` 成功；**当前 nosecurity HTTP 路径未见写入点**（待核实） |
- 读当前槽：`uint8 bk_ota_get_current_partition(void)`
  - 常规：读 `OTA_FINA_EXEC_FLAG` 字节（0/1）；
  - `CONFIG_OTA_POSITION_INDEPENDENT_AB`：读硬件寄存器位 `(REG_READ(0x44030000 + 0x19*4) & 1)`（0=A，1=B）。
  - ⚠️ 试运行期间该函数返回的是「final 标志所在槽」还是「正在运行的 temp 槽」，源码无法判定 → **待实机核实**。

### 2.2 写入（chunk 级原语，位于 `bk_private/bk_ota_private.h`）

```text
ota_do_init_operation()                  // f_ota->init：按当前槽选另一槽、分配 wr_buf(1K)/wr_tmp_buf(5K)/rd_buf(1K)、关写保护
  └─ register_ota_callback(bk_ota_process_data_handler)
bk_ota_process_data(buf, len, received, total)   // 每个数据块调用；首块 total 决定 fota.image_size
  └─ f_ota->data_process(...)            // 1K 对齐攒批、跨 4K 扇区擦除、写后回读比对、WDT 喂狗
[可选] ota_do_hash_check()               // 仅 CONFIG_OTA_HASH_FUNCTION：读 RBL 头 + hash 校验目标分区
bk_ota_update_partition_flag(0)          // 写 OTA 头 [final=当前槽, temp=目标槽, custm=1]
ota_do_deinit_operation()                // 释放 ota_info
[应用] bk_reboot()
```

- `f_ota->init` 里依据 `CONFIG_HTTP_AB_PARTITION` + `CONFIG_OTA_POSITION_INDEPENDENT_AB` 决定目标：`BK_PARTITION_S_APP`（B）或 `BK_PARTITION_APPLICATION`（A）；非 PI-AB 的 A/B 固定写 `BK_PARTITION_S_APP`。
- `bk_ota_update_partition_flag()` 的目标槽来源三选一（编译宏）：`CONFIG_OTA_UPDATE_DEFAULT_PARTITION` 下的固定 A/B；`CONFIG_OTA_UPDATE_B_PARTITION` 固定 B；否则调用 `ota_temp_execute_partition()` → `bk_ota_register_temp_partition_callback(cb)` 的返回值（3=A / 4=B）。
- 公开层整包接口（**不用于 chunk 契约**）：
  - `int bk_ota_start_download(const char *url, ota_wr_destination_t dest)`（HTTP/HTTPS 全流程，支持 Flash 或 SD）；
  - `int bk_http_ota_download(const char *uri)`、`int bk_https_ota_download(const char *url)`（nosecurity / security 两套实现）；
  - `ota_http.c` 在 `CONFIG_HTTP_AB_PARTITION` 下成功后直接 `bk_reboot()`，调用方无法在 verify 与 switch 之间插入动作。

### 2.3 确认 / 回滚 / 切换

| 行为 | API | 说明 |
|---|---|---|
| 确认新镜像 | `void bk_ota_confirm_update_partition(ota_confirm_flag val)` | 仅当 `OTA_CUSTM_CONF_FLAG == 0x1` 时生效：写 `0x8 = 3/4`、`0x0 = 0/1`（传 `CONFIRM_EXEC_A` / `CONFIRM_EXEC_B`）；已确认后再次调用无副作用 |
| MCUboot 确认 | `void bk_ota_accept_image(void)` | 仅 `CONFIG_TFM_FWU`：`psa_fwu_accept(psa_image_id_t)`；`system_main.c` 启动时也会调用（`app_main_thread` 内 `#if CONFIG_TFM_FWU`） |
| 位置无关 A/B 自动确认 | `void bk_ota_double_check_for_execution(void)` | `CONFIG_OTA_POSITION_INDEPENDENT_AB`；`bk_init.c` 启动时调用，把当前槽写为最终槽。**若启用它，就不会停留在 PENDING_CONFIRM**（trial-confirm 需求下不能开，或需改调用时机） |
| 手动切槽 | `int bk_ota_swap_execute_partition(void)`（`ota_common.c`，CLI `swap_ab` 使用） | 仅擦写 OTA 头（A↔B），要求两槽首 4 字节均非 `0xFFFFFFFF` |
| 回滚到旧槽 | 用 `bk_ota_confirm_update_partition(旧槽对应 CONFIRM_EXEC_*)` 或直接 `ota_write_flash(BK_PARTITION_OTA_FINA_EXECUTIVE, prev_exec_flag, OTA_FINA_EXEC_FLAG_OFFSET)` | `ota_write_flash` 是 `ota.h` 公开函数；**是否还需把 `OTA_TEMP_EXEC_FLAG` 清为 0xFF 才能让 bootloader 回旧槽，源码无法确认 → 待实机核实** |
| 读 OTA 头 | `bk_flash_read_bytes` 读 `BK_PARTITION_OTA_FINA_EXECUTIVE` 起始 12 字节 | 用于 `get_info` 判定 `PENDING_CONFIRM`（`byte8 == 0x1`） |
| 配置现状 | `volc_rtc_ab`：`CONFIG_OTA_FUNCTION/HTTP_AB_PARTITION/OTA_UPDATE_DEFAULT_PARTITION/OTA_HASH_FUNCTION/OTA_POSITION_INDEPENDENT_AB = y`；`beken_genie`：仅 `CONFIG_OTA_FUNCTION = y`，未开 A/B | 选型/移植时以目标工程 `config/bk7258_ap/config` 为准 |

### 2.4 BK7258 的 `get_info` 取值

| 字段 | 取值 |
|---|---|
| `state` | 读 OTA 头：`byte8 == 0x1` → `VB_OTA_PENDING_CONFIRM`；否则 `VB_OTA_IDLE`（`CONFIG_TFM_FWU` 路径需用 `psa_fwu_query` 类接口，**待核实**） |
| `rollback_supported` | `CONFIG_HTTP_AB_PARTITION && CONFIG_OTA_UPDATE_DEFAULT_PARTITION` 且非自动 double-check 的 A/B 试运行路径 → `true`；MCUboot swap 且未 accept 时 → `true`；否则 `false` |
| `image_size` | 运行槽 `bk_flash_partition_get_info()` 的 `partition_length`（槽容量，非镜像实际长度）或 0；契约字段为诊断用途，文档须注明口径 |
| `version` | SDK 无统一版本读取 API；由应用版本常量提供，不可读时留空串 |

---

## 3. `vb_ota_ops_t` v0.4.0 逐函数映射

```c
typedef struct vb_ota_ops {
    int (*begin)(void *ctx, uint32_t image_size);
    int (*write)(void *ctx, const uint8_t *chunk, uint16_t len);
    int (*verify_and_switch)(void *ctx);
    int (*confirm)(void *ctx);
    int (*rollback)(void *ctx); /* 可为 NULL */
    int (*abort)(void *ctx);
    int (*get_info)(void *ctx, vb_ota_info_t *out);
} vb_ota_ops_t;
```

| 函数 | BK7258 port 步骤（`bk-buddy/port/ota.c`） | XR872 port 步骤（`xr-buddy/port/ota.c`） | 共同注意 |
|---|---|---|---|
| `begin(size)` | 记录 `expected_size`；确认无进行中升级；`ota_do_init_operation()`（内部选非运行槽/分配缓冲/关保护） | 记录 `expected_size`；`ota_push_init()` → `ota_push_start()`（擦除非运行槽；`ota_skip_size` 用默认值） | 不改引导元数据；重复调用返回 `VB_ERR_BUSY`；`size == 0` 拒绝 |
| `write(chunk,len)` | `bk_ota_process_data((char*)chunk, len, 已写 + len, expected_size)`；返回 `BK_FAIL` → `VB_ERR_IO` | `ota_push_data((uint8_t*)chunk, len)`（`OTA_STATUS_ERROR` → `VB_ERR_IO`） | 顺序写；阻塞数毫秒到数秒（扇区擦除/WDT 喂狗），只能在任务上下文调用，不可在 ISR/事件循环 |
| `verify_and_switch()` | 可选 `ota_do_hash_check()`（`CONFIG_OTA_HASH_FUNCTION`，失败返回 `VB_ERR_OTA_BASE - n`）→ `bk_ota_update_partition_flag(0)`（写 `[final=旧, temp=新, custm=1]`）；**不调 `bk_reboot()`** | `ota_push_finish()`（`image_check_sections` + verify data + `ota_verify_image`→`image_set_cfg({新槽, VERIFIED})`）；无论成败都 `ota_push_stop()` | 失败时必须保持引导元数据指向旧槽（BK：`update_partition_flag` 未执行；XR：`image_set_cfg` 未执行）；不重启 |
| `confirm()` | 若 `CONFIG_TFM_FWU`：`bk_ota_accept_image()`；否则 `bk_ota_confirm_update_partition(当前槽 == A ? CONFIRM_EXEC_A : CONFIRM_EXEC_B)` | 无待确认概念：直接返回 `VB_OK`（幂等） | 幂等；不得在 `get_info` 报 `IDLE` 时依赖它改变状态（XR 分支） |
| `rollback()` | 反写最终标志到旧槽：`bk_ota_confirm_update_partition(旧槽 CONFIRM_*)` 或 `ota_write_flash(..., prev, OTA_FINA_EXEC_FLAG_OFFSET)`，并按实机结论清 temp 标志；MCUboot：不 accept | 不可用：`ops->rollback = NULL`，`get_info` 返回 `rollback_supported = false`；SM 层调用返回 `VB_ERR_NOT_SUPPORTED` | 不重启；失败时保持 `PENDING_CONFIRM` 并返回错误 |
| `abort()` | 若 `ota_info != NULL` → `ota_do_deinit_operation()`；不动 OTA 头 | `ota_push_stop()`（`ota_deinit`）；不动 `image_cfg_t` | 无升级进行中时幂等 `VB_OK`；部分写入的目标槽内容无效但不影响旧槽 |
| `get_info(out)` | 读 OTA 头 12 字节判 `PENDING_CONFIRM`；`bk_ota_get_current_partition()` 等填其余字段 | `image_get_cfg` / `image_get_ota_param()->running_seq` / `image_get_size()`；`state = IDLE`、`rollback_supported = false` | 必须完整填充 `out`；不可读字段置空/0；不得 malloc |

### 3.1 错误码翻译（port 内完成，不穿透平台枚举）

| 平台错误 | 建议 `vb_status_t` |
|---|---|
| BK `BK_FAIL` / 参数错误 | `VB_ERR_IO` / `VB_ERR_INVALID_ARG` |
| BK `BK_ERR_OTA_HDR_MAGIC` 等 OTA 专用负值 | `VB_ERR_OTA_BASE - n`（如 `VB_ERR_OTA_BASE - 1`） |
| XR `OTA_STATUS_ERROR` | `VB_ERR_IO`（校验失败细节记日志，必要时细分 `VB_ERR_OTA_BASE - n`） |
| 容量不足/溢出 | `VB_ERR_NO_MEM` 或 `VB_ERR_INVALID_ARG`（port 定义并写入注释） |

> 所有错误必须在 `vb_ota_sm` 触发 `VB_EVENT_OTA_FAILED` 前翻译成 `VB_ERR_*` 段；SM 只透传返回码并计数。

---

## 4. 启动态、确认与回滚语义（`vb_ota_state_t` vs `vb_ota_sm_state_t`）

| 场景 | XR872 | BK7258（A/B 试运行） | `vb_ota_info.state` |
|---|---|---|---|
| 升级中（掉电） | 引导元数据未变 → 旧镜像 | OTA 头未写 → `final` 仍指旧槽 | `IDLE`（下次启动） |
| `verify_and_switch` 成功、未重启 | `cfg.seq = 新`，重启即运行新镜像，永久 | OTA 头 `temp=新, custm=1`，重启进入试运行 | BK：`PENDING_CONFIRM`；XR：`IDLE` |
| 新镜像启动后、confirm 前 | 不存在此阶段 | `get_info` 读到 `custm == 0x1` → **`PENDING_CONFIRM`** | `PENDING_CONFIRM`（仅 BK） |
| confirm 成功 | 不适用（`confirm()` 幂等 `VB_OK`） | `byte8 = 3/4`、`byte0 = 当前槽` → 永久 | `IDLE` |
| 未 confirm 超时/回滚 | 不适用 | SM 调 `rollback()`，等待重启回旧槽 | 回滚成功后 `IDLE` |
| 新镜像启动崩溃且未确认 | 不会自动回退（**已知限制**：`rollback_supported=false`） | bootloader 对 temp 标志的处理**待实机核实**；若回退则下次 `get_info` 报 `IDLE` | 依 bootloader 行为 |

> 因为 XR872 没有「待确认」这一持久状态，`vb_ota_info_t.state` 只保留两个值：`VB_OTA_IDLE`、`VB_OTA_PENDING_CONFIRM`。下载中/校验中/已布防等过程态放在 `vb_ota_sm_state_t`（`IDLE → DOWNLOADING → VERIFYING → ARMED → PENDING_CONFIRM`），避免把「SM 过程状态」误当成「平台可持久读到的引导状态」。

---

## 5. 职责边界：什么归 port，什么归 `vb_ota_sm`

| 关注点 | port | `vb_ota_sm` |
|---|---|---|
| 槽位选择、擦除、分块写入、校验算法、签名/RBL 解析 | ✅ | ❌ |
| 写 OTA 头 / `image_cfg_t`、确认标志、回滚标志 | ✅ | ❌ |
| 判定「下载完成」（`bytes_written == expected_size`）与调用 `verify_and_switch` 时机 | ❌ | ✅（`finish` 显式调用） |
| 写入中途失败后的 `abort` 与回 IDLE | ❌ | ✅（自动调 `abort`） |
| 启动时恢复 `PENDING_CONFIRM`、确认超时计时、超时自动回滚 | ❌（只如实 `get_info`） | ✅（osal 周期 tick + 截止时间） |
| 重启系统 | 🔶 不调用；平台层复位入口 | ❌ 不调用；应用在 `OTA_DONE` 后自行重启 |
| 保持唤醒/阻止语音会话/低电拒绝 | 由 `vb_pm` 锁与上层策略负责（本版不含） | ❌ |
| 签名密钥、TLS 证书、URL 拼接 | port/config 或云端层 | ❌ |
| 版本号/镜像大小字段口径 | 如实填或置空 | 只透传存储与诊断 |

---

## 6. v0.4.0 契约修订记录（相对 v0.1.0 初版）

1. **范围收缩**：`vb_ota_state_t` 仅保留 `VB_OTA_IDLE`、`VB_OTA_PENDING_CONFIRM` 两个引导元数据态；删除 `DOWNLOADING / VERIFYING / COMMITTED / ROLLED_BACK`（过程态移入 `vb_ota_sm_state_t`，回滚结果靠事件与 `vb_ota_sm_stats_t` 表达）。
2. `begin` 去掉 `signature` / `sig_len` 参数：两颗芯片的校验数据都随镜像内嵌（XR 尾部 verify data；BK RBL 头/hash 或安全 OTA 头），外部签名不属于统一层。
3. `verify_and_switch` 去掉 `on_event` 参数：进度由 `write` 字节数体现，完成/失败事件统一由 `vb_ota_sm` 产生；ops 保持「同步返回码」单一结果通道。
4. 新增 `abort(ctx)`：对应 XR `ota_push_stop()` 与 BK `ota_do_deinit_operation()`；写入/校验失败后由 SM 调用，保证旧镜像不受影响。
5. 新增 `vb_ota_event_info_t { status, confirm_required }`；`VB_EVENT_OTA_DONE` 的 `confirm_required` 告知重启后是否进入 `PENDING_CONFIRM`。
6. 明确 `confirm` 幂等；`rollback` 可为 NULL 且 `rollback_supported=false` 时必须返回 `VB_ERR_NOT_SUPPORTED`；`get_info` 为必需函数且启动恢复依赖它。
7. 明确 ops 不得重启系统，也不得在 `get_info` 中分配内存。

---

## 7. 不进入最小契约的平台特性

| 特性 | XR872 | BK7258 | 处理方式 |
|---|---|---|---|
| 整包 URL 下载 | `ota_get_image(OTA_PROTOCOL_HTTP/FILE, url)` | `bk_ota_start_download(url, dest)` | 由应用/云端层决定数据来自哪里，再用 `write` 喂给契约；不在 ops 内 |
| SD 卡升级 | `OTA_PROTOCOL_FILE` | `ota_wr_destination_t = OTA_WR_TO_SD_CARD` | 扩展场景，暂不进契约 |
| 安全/加密 OTA | —（verify data 仅校验） | `security_ota.c`、转引擎签名、`CONFIG_TFM_FWU` / `psa_fwu_*` | port 内编译开关；SM 不感知 |
| 压缩升级模式 | `__CONFIG_OTA_POLICY=0x01` + `make image_xz` | RBL gzip/AES（`ota_rbl.config`） | port/config 处理；发送端与设备端必须同一模式 |
| 位置无关 A/B | — | `CONFIG_OTA_POSITION_INDEPENDENT_AB` + `bk_ota_double_check_for_execution()` | 若用试运行确认流程，需关闭自动 double-check 或调整调用时机（待核实） |
| 手动切槽 CLI | — | `bk_ota_swap_execute_partition()` | CLI/工厂测具专用，不在 `vb_ota_sm` |
| OTA 期间显示/提示音 | — | `CONFIG_OTA_DISPLAY_PICTURE_DEMO`、`ota_update_with_display_open` | 产品层 UI，不进契约 |
| 升级进度百分比回调 | `ota_set_cb` | `ota_event_callback_register`（`EVT_OTA_START/FAIL/SUCCESS`） | SM 用 `bytes_written / image_size` 计算进度；平台回调可选透传日志 |

---

## 8. 待实机核实（不得写进契约假设）

- **BK7258 bootloader 对 `OTA_TEMP_EXEC_FLAG` / `OTA_CUSTM_CONF_FLAG` 的精确消费逻辑**（bootloader 源码不在 `bk_avdk_smp`）：temp 槽启动失败后是否清 temp 回退到 final；`confirm` 必须在新镜像中调用还是可在旧镜像重启前调用。
- 试运行期间 `bk_ota_get_current_partition()` 返回 final 槽还是当前运行的 temp 槽（PI-AB 读硬件位 vs 常规读 `OTA_fina_executive` byte0）。
- 回滚是否需要显式清 `OTA_TEMP_EXEC_FLAG`（offset 0x4）。
- `CONFIG_TFM_FWU` 下 `psa_fwu_*` 的查询接口（镜像状态、待确认判定）与 `bk_ota_accept_image()` 的调用时机。
- `CONFIG_OTA_HASH_FUNCTION` 的 `ota_do_hash_check()` 只覆盖 RBL 格式，对裸 `all-app.bin` 不可用；量产镜像格式与校验链需对齐。
- XR872 `image_get_size()` / `image_set_cfg()` 在该 SDK 中的链接来源（ROM 或库）及可用性；压缩模式（`__CONFIG_OTA_POLICY=0x01`）下 `ota_push_*` 的 skip 与校验行为。
- 两个平台真实掉电测试：写到 37% 掉电、`verify_and_switch` 后立即掉电、confirm 前掉电，各跑若干次确认不变砖。
- BK7258 不同分区表（`primary_ap_app` / `s_app` 大小不等）下写入容量边界与失败返回码。

---

## 9. port 实现检查清单

- [ ] `begin` / `write` / `verify_and_switch` 不修改引导元数据以外的持久状态；失败不把旧槽标成无效
- [ ] `begin` 重复调用返回 `VB_ERR_BUSY`；`image_size == 0` 拒绝；累计写入不越界
- [ ] `write` 只在任务上下文运行（阻塞、可能数秒）；不做 malloc 或整镜像缓存（BK 1K/5K 缓冲由 SDK 分配）
- [ ] `verify_and_switch` 失败路径不写 OTA 头 / `image_cfg_t`；`XR` 无论成败都 `ota_push_stop()`
- [ ] `confirm` 幂等；XR 返回 `VB_OK`；BK 仅当 `custm == 0x1` 才写确认
- [ ] `rollback` 在不支持时（XR、未开 A/B 的 BK）不调用或返回 `VB_ERR_NOT_SUPPORTED`；`get_info.rollback_supported` 与之一致
- [ ] `abort` 幂等且不动引导元数据；释放 SDK 分配的 OTA 上下文
- [ ] `get_info` 不分配内存、不阻塞、完整填充 `out`；不可读的 `version`/`image_size` 置空/0
- [ ] 所有平台错误码翻译为 `VB_ERR_*`（可用 `VB_ERR_OTA_BASE - n`），不把 `bk_err_t` / `OTA_STATUS_*` 原值透传给上层
- [ ] 不在 ops 内调用 `bk_reboot()` / `ota_reboot()`；重启由应用在 `OTA_DONE` 后执行
- [ ] 在 host-buddy `tests/test_ota_sm.c` 等价用例（待确认恢复、确认超时回滚、37% 掉电重试、校验失败）上先跑通，再上真机做掉电矩阵

> host 回归现状（2026-12-26）：`make -C products/host-buddy test` 的 `tests/test_ota_sm.c` 已覆盖上述等价用例并通过（`ota_mock` 模拟 XR 型与 BK A/B 型两种持久语义；ARM GCC `-mcpu=cortex-m33 -Werror` 编译 `vb_ota_sm.c` 通过）。清单其余项待 `products/bk-buddy/port/ota.c`、`products/xr-buddy/port/ota.c` 实现时逐项勾选。
