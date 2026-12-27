#ifndef VB_XR872_WIFI_HW_H
#define VB_XR872_WIFI_HW_H
#include "xr872_wifi.h"

/* RF backend requires SDK platform_init with PRJCONF_NET_EN and SYS_CTRL_EN.
 * The SDK owns the lwIP netif. This context/observer lives for the firmware
 * lifetime. System-event callbacks only latch state; poll delivers app events.
 */
typedef struct vb_xr872_wifi_hw {
    void *observer;
    bool initialized;
    bool scan_valid;
    bool scan_done;
    bool connecting;
    vb_wifi_reason_t reason;
} vb_xr872_wifi_hw_t;
const vb_xr872_wlan_ops_t *vb_xr872_wifi_hw_backend(void);
#endif
