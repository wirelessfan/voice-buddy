/* platform_mock.c — 组装 host mock 的 vb_platform_ops_t 并注册（net/cloud 暂为 NULL） */
#include "host_buddy.h"
#include <string.h>

static const vb_platform_ops_t g_host_ops = {
    .osal = &vb_host_osal_ops,
    .wifi = &vb_host_wifi_ops, /* M2：wifi mock 已接入 */
    .net = NULL,               /* M3 补齐 */
    .audio = &vb_host_audio_ops,
    .aec = &vb_host_aec_ops,
    .pm = &vb_host_pm_ops,   /* M2：pm mock 已接入 */
    .ota = &vb_host_ota_ops, /* M2：ota mock 已接入 */
    .cloud = NULL            /* M3 补齐 */
};

const vb_platform_ops_t *vb_host_platform_ops(void)
{
    return &g_host_ops;
}

void vb_host_ctx_init(vb_host_ctx_t *h)
{
    if (h == NULL) {
        return;
    }
    memset(h, 0, sizeof(*h));
    vb_host_osal_init(h);
    vb_host_ota_reset(h, VB_HOST_OTA_MODE_XR);
    vb_host_pm_reset(h, VB_HOST_PM_PROFILE_XR);
}

int vb_host_register(vb_host_ctx_t *h)
{
    if (h == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    return vb_platform_register(vb_host_platform_ops(), h);
}
