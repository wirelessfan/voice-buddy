#include "xr872_network.h"
#include <string.h>

static void merge_extra(vb_xr872_hooks_t *hooks, const vb_xr872_hooks_t *extra)
{
    if (extra == NULL) return;
    if (extra->audio.ops != NULL) hooks->audio = extra->audio;
    if (extra->aec.ops != NULL) hooks->aec = extra->aec;
    if (extra->pm.ops != NULL) hooks->pm = extra->pm;
    if (extra->ota.ops != NULL) hooks->ota = extra->ota;
    if (extra->cloud.ops != NULL) hooks->cloud = extra->cloud;
}

int vb_xr872_network_init(vb_xr872_network_t *ctx)
{
    return vb_xr872_network_init_extra(ctx, NULL);
}

int vb_xr872_network_init_extra(vb_xr872_network_t *ctx, const vb_xr872_hooks_t *extra)
{
    vb_xr872_hooks_t hooks;
    int rc;
    memset(ctx, 0, sizeof(*ctx));
    memset(&hooks, 0, sizeof(hooks));
    vb_xr872_osal_init(&ctx->osal);
    rc = vb_xr872_network_backend_setup(ctx);
    if (rc != VB_OK) return rc;
    /* Start the selected backend before allocating DNS synchronization. */
    rc = vb_xr872_wifi_ops()->init(&ctx->wifi, NULL, NULL);
    if (rc != VB_OK) return rc;
    rc = vb_xr872_net_init(&ctx->net);
    if (rc != VB_OK) return rc;
    hooks.osal.ops = vb_xr872_osal_ops();
    hooks.osal.ctx = &ctx->osal;
    hooks.wifi.ops = vb_xr872_wifi_ops();
    hooks.wifi.ctx = &ctx->wifi;
    hooks.net.ops = vb_xr872_net_ops();
    hooks.net.ctx = &ctx->net;
    merge_extra(&hooks, extra);
    rc = vb_xr872_port_init(&ctx->port, &hooks);
    if (rc != VB_OK) return rc;
    rc = vb_xr872_platform_register(&ctx->port);
    if (rc == VB_OK) {
        vb_wifi_sm_cfg_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.ops = vb_platform_ops()->wifi;
        cfg.ops_ctx = &ctx->port;
        cfg.osal = vb_platform_ops()->osal;
        cfg.osal_ctx = &ctx->port;
        cfg.backoff_min_ms = 500;
        cfg.backoff_max_ms = 4000;
        rc = vb_wifi_sm_init(&ctx->wifi_sm, &cfg);
    }
    return rc;
}

int vb_xr872_network_poll(vb_xr872_network_t *ctx)
{
    vb_xr872_osal_poll(&ctx->osal);
    return vb_xr872_wifi_poll(&ctx->wifi);
}
