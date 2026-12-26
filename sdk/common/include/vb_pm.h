/* vb_pm.h — 低功耗状态机与唤醒源抽象 */
#ifndef VB_PM_H
#define VB_PM_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum vb_pm_mode {
    VB_PM_RUN = 0,     /* 全速运行，Wi-Fi/音频/云端在线 */
    VB_PM_STANDBY,     /* 轻睡眠，保持 Wi-Fi 关联或快速唤醒 */
    VB_PM_DEEP_SLEEP,  /* 深睡，仅保留唤醒源与必要 RAM 保持 */
    VB_PM_SHUTDOWN     /* 最低功耗，唤醒等同冷启动 */
} vb_pm_mode_t;

/* 唤醒源位图：由各平台将 GPIO/RTC/Wi-Fi/声音等私有源映射而来。 */
#define VB_PM_WAKE_GPIO   (1u << 0)
#define VB_PM_WAKE_RTC    (1u << 1)
#define VB_PM_WAKE_WIFI   (1u << 2)
#define VB_PM_WAKE_VOICE  (1u << 3) /* 本地 KWS / VAD 中断唤醒 */
#define VB_PM_WAKE_USB    (1u << 4)

/* on_wake 在唤醒任务中调用（非 ISR）；sleep_prepare 须挂起 Wi-Fi/音频/云连接。
 * 唤醒后的外设恢复（音频/Wi-Fi/云重连）由上层状态机负责，port 只负责硬件时钟与电源域。 */
typedef struct vb_pm_ops {
    int (*set_mode)(void *ctx, vb_pm_mode_t mode, uint32_t wake_mask, uint32_t timeout_ms);
    vb_pm_mode_t (*get_mode)(void *ctx);
    int (*sleep_prepare)(void *ctx, vb_pm_mode_t target);
    int (*wake_restore)(void *ctx, uint32_t *out_wake_reason);
} vb_pm_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_PM_H */
