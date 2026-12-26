/* vb_platform.c — 平台能力注册表实现
 *
 * 单一实例说明：整个固件仅允许一次平台注册，因此 g_ops/g_ctx 是本模块唯一全局状态，
 * 生命周期覆盖系统启动到关机，注册后只读。除此之外所有状态均由调用方 ctx 持有。
 */
#include "vb_platform.h"

static const vb_platform_ops_t *g_ops;
static void *g_ctx;
static uint32_t g_caps;

static uint32_t compute_caps(const vb_platform_ops_t *ops)
{
    uint32_t caps = 0;
    if (ops->osal != NULL)  caps |= VB_CAP_OSAL;
    if (ops->wifi != NULL)  caps |= VB_CAP_WIFI;
    if (ops->net != NULL)   caps |= VB_CAP_NET;
    if (ops->audio != NULL) caps |= VB_CAP_AUDIO;
    if (ops->aec != NULL)   caps |= VB_CAP_AEC;
    if (ops->pm != NULL)    caps |= VB_CAP_PM;
    if (ops->ota != NULL)   caps |= VB_CAP_OTA;
    if (ops->cloud != NULL) caps |= VB_CAP_CLOUD;
    return caps;
}

int vb_platform_register(const vb_platform_ops_t *ops, void *ctx)
{
    if (ops == NULL || ops->osal == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (g_ops != NULL) {
        return VB_ERR_PLATFORM_ALREADY_REGISTERED;
    }
    g_ops = ops;
    g_ctx = ctx;
    g_caps = compute_caps(ops);
    return VB_OK;
}

uint32_t vb_platform_has(void)
{
    return g_caps;
}

const vb_platform_ops_t *vb_platform_ops(void)
{
    return g_ops;
}

void *vb_platform_ctx(void)
{
    return g_ctx;
}

const char *vb_common_version(void)
{
    return VB_COMMON_VERSION;
}

int vb_common_init(const vb_platform_ops_t *ops, void *ctx)
{
    return vb_platform_register(ops, ctx);
}
