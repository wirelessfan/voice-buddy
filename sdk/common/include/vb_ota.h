/* vb_ota.h — OTA 下载/校验/切换/确认/回滚抽象（对接 XR872 分区升级与 BK7258 A/B） */
#ifndef VB_OTA_H
#define VB_OTA_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum vb_ota_state {
    VB_OTA_IDLE = 0,
    VB_OTA_DOWNLOADING,
    VB_OTA_VERIFYING,
    VB_OTA_PENDING_CONFIRM, /* 已切换新分区，待应用确认；异常则回滚 */
    VB_OTA_COMMITTED,
    VB_OTA_ROLLED_BACK
} vb_ota_state_t;

typedef struct vb_ota_info {
    char version[32];
    uint32_t image_size;
    vb_ota_state_t state;
    bool rollback_supported;
} vb_ota_info_t;

/* on_event: VB_EVENT_OTA_DONE（确认成功）/ VB_EVENT_OTA_FAILED（含校验或回滚原因）。
 * 掉电安全由 port 与 bootloader 共同保证：未确认前不得永久标记新分区有效。 */
typedef struct vb_ota_ops {
    int (*begin)(void *ctx, uint32_t image_size, const uint8_t *signature, uint16_t sig_len);
    int (*write)(void *ctx, const uint8_t *chunk, uint16_t len);
    int (*verify_and_switch)(void *ctx,
                             void (*on_event)(void *ctx, vb_event_t ev, const void *data),
                             void *event_ctx);
    int (*confirm)(void *ctx);  /* 对应 BK7258 bk_ota_confirm_update_partition / accept_image */
    int (*rollback)(void *ctx);
    int (*get_info)(void *ctx, vb_ota_info_t *out);
} vb_ota_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_OTA_H */
