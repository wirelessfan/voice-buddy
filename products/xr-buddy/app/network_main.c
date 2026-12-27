/* Identical network bring-up entry for the HW and QEMU board compositions. */
#include "network_probe.h"
#include "network_config.h"
#include "common/framework/platform_init.h"
#include <stdio.h>

/* One application-owned runtime; callbacks/RTOS objects outlive main work. */
static vb_xr872_network_t network;
extern void vb_xr872_network_finish(int result);

static void wifi_event(void *ctx, vb_event_t ev, const vb_wifi_event_info_t *info)
{
    (void)ctx;
    if (ev == VB_EVENT_WIFI_CONNECTED) printf("[network] Wi-Fi connected (L3)\n");
    if (ev == VB_EVENT_WIFI_DISCONNECTED)
        printf("[network] Wi-Fi disconnected reason=%u\n",
               info ? (unsigned)info->reason : 0u);
}

int main(void)
{
    const vb_xr872_probe_cfg_t cfg = {
        VB_NETWORK_SSID, VB_NETWORK_PASS, VB_NETWORK_HOST,
        VB_NETWORK_PORT, VB_NETWORK_PATH, 10000
    };
    int rc;
    platform_init();
    rc = vb_xr872_network_init(&network);
    network.wifi_sm.on_event = wifi_event;
    if (rc == VB_OK) rc = vb_xr872_network_probe(&network, &cfg);
    printf("[network] result=%d\n", rc);
#if VB_NETWORK_HOLD_MS || VB_NETWORK_MONITOR_FOREVER
    if (rc == VB_OK) {
        const vb_osal_ops_t *osal = vb_platform_ops()->osal;
        void *ctx = vb_platform_ctx();
        uint32_t monitor_start = osal->millis(ctx);
        uint32_t online_count = network.wifi_sm.stats.connected_events;
        while (VB_NETWORK_MONITOR_FOREVER ||
               osal->millis(ctx) - monitor_start < VB_NETWORK_HOLD_MS) {
            (void)vb_xr872_network_poll(&network);
            if (network.wifi_sm.stats.connected_events != online_count) {
                online_count = network.wifi_sm.stats.connected_events;
                rc = vb_xr872_network_probe(&network, &cfg);
                if (rc != VB_OK)
                    printf("[network] recovered probe failed: %d\n", rc);
                else
                    printf("[network] recovered direct HTTP health probe\n");
            }
            osal->sleep_ms(ctx, 10);
        }
        if (vb_wifi_sm_state(&network.wifi_sm) != VB_WIFI_SM_ONLINE)
            rc = VB_ERR_NOT_READY;
    }
#endif
    vb_xr872_network_finish(rc);
    while (1) OS_MSleep(1000);
}
