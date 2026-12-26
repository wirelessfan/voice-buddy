/* vb_ota.h — OTA 写入/校验/布防/确认/回滚能力抽象（对接 XR872 分区升级与 BK7258 A/B）
 *
 * v0.4.0 修订（依据 docs/ota_port_mapping.md 对两颗芯片实际 OTA API 的核对）：
 *   - vb_ota_state_t 只表达平台能从引导元数据读到的「持久状态」：IDLE / PENDING_CONFIRM；
 *     下载中/校验中/已布防等过程态归 vb_ota_sm_state_t。
 *   - begin 去掉 signature 参数：XR872 校验数据内嵌镜像尾部，BK7258 RBL 头/hash 或安全 OTA 头
 *     也随镜像携带；密钥与算法属 port/config，不进统一契约。
 *   - verify_and_switch 去掉 on_event 参数：事件与进度由 vb_ota_sm 依据返回码/字节数产生。
 *   - 新增 abort：放弃进行中的升级（XR872 ota_push_stop、BK7258 ota_do_deinit_operation）。
 *   - 明确：ops 不重启系统；verify_and_switch 只布防「下次启动运行新镜像」；
 *     confirm 在已永久或平台无待确认机制（XR872）时幂等返回 VB_OK。
 *
 * 语义边界（port 只做「能力翻译」，不做策略）：
 *   - 何时算下载完成、何时调 verify_and_switch、确认超时多久回滚，全部在 vb_ota_sm。
 *   - port 必须保证：verify_and_switch 返回错误时，引导元数据仍指向旧镜像（失败/掉电不变砖）。
 *   - 所有 ops 在任务上下文调用（非 ISR）；write/verify 可能阻塞数秒，不得从事件回调直接调用。
 */
#ifndef VB_OTA_H
#define VB_OTA_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 引导元数据状态（get_info 只返回平台能从 Flash / 引导标志读到的值）。
 * VB_OTA_PENDING_CONFIRM 仅平台支持「试运行 + 未确认回滚」时出现（如 BK7258 A/B）；
 * XR872 在 verify_and_switch 成功时即永久切换，始终返回 VB_OTA_IDLE。 */
typedef enum vb_ota_state {
    VB_OTA_IDLE = 0,       /* 启动目标为已永久生效镜像，无待确认切换 */
    VB_OTA_PENDING_CONFIRM /* 新镜像待确认（试运行/已布防待确认）；未 confirm 将回滚 */
} vb_ota_state_t;

typedef struct vb_ota_info {
    char version[32];        /* 当前运行镜像版本；平台不可读时为空串 */
    uint32_t image_size;     /* 当前运行镜像大小（字节）；不可读时为 0 */
    vb_ota_state_t state;    /* 引导元数据状态（vb_ota_sm_init 据此恢复 PENDING_CONFIRM） */
    bool rollback_supported; /* 支持「未确认则回滚到旧镜像」为 true；XR872 为 false */
} vb_ota_info_t;

/* 事件 data（仅回调期间有效）：VB_EVENT_OTA_DONE 与 VB_EVENT_OTA_FAILED 共用。 */
typedef struct vb_ota_event_info {
    int status;               /* DONE: VB_OK；FAILED: 负值 VB_ERR_* */
    uint8_t confirm_required; /* DONE: 重启进入新镜像后是否仍需 confirm（1 = 需要） */
    uint8_t reserved[3];
} vb_ota_event_info_t;

/* on_event 不在此 ops 内注册：事件统一由 vb_ota_sm 产生（见 vb_ota_sm.h）。 */
typedef struct vb_ota_ops {
    /* 开始升级：根据 image_size 选择非运行槽并擦除/准备写入；不改变当前启动目标。
     * image_size 必须等于随后通过 write 传入的总字节数（port 自行处理镜像头/跳过量/padding）。
     * image_size == 0 返回 VB_ERR_INVALID_ARG；升级进行中重复调用返回 VB_ERR_BUSY。 */
    int (*begin)(void *ctx, uint32_t image_size);

    /* 顺序追加镜像数据（chunk 归调用方，返回后不要求保持有效）。
     * vb_ota_sm 保证累计字节不超过 begin 的 image_size；port 仍须防御越界。
     * 失败返回错误后，port 侧状态未定义，调用方必须再调用 abort 复位。 */
    int (*write)(void *ctx, const uint8_t *chunk, uint16_t len);

    /* 校验已写入的镜像并布防切换（下次启动运行新镜像）；不重启系统。
     * 失败时必须保证旧镜像仍是启动目标（引导元数据未指向新镜像）。
     * 成功后由 vb_ota_sm 调 get_info 判断是否需要后续 confirm。 */
    int (*verify_and_switch)(void *ctx);

    /* 使当前运行的新镜像永久生效（清除 PENDING_CONFIRM）。
     * 已永久 / 平台无待确认机制（XR872）时幂等返回 VB_OK。 */
    int (*confirm)(void *ctx);

    /* 回滚到上一永久镜像（把启动目标改回旧槽）；不重启系统。
     * 仅当 rollback_supported 为 true 时可用；不支持时返回 VB_ERR_NOT_SUPPORTED（可为 NULL）。 */
    int (*rollback)(void *ctx);

    /* 放弃进行中的升级（释放 OTA 上下文/清进度）；不得改动引导元数据，
     * 已写了一半的非运行槽内容视为无效。无升级进行中时幂等返回 VB_OK。 */
    int (*abort)(void *ctx);

    /* 读引导元数据与当前运行镜像信息；out 必须完整填充，不可读字段置空/0，不得 malloc。
     * 必需：vb_ota_sm_init 用它在启动时恢复 PENDING_CONFIRM。 */
    int (*get_info)(void *ctx, vb_ota_info_t *out);
} vb_ota_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_OTA_H */
