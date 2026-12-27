#ifndef VB_XR872_WIFI_QEMU_H
#define VB_XR872_WIFI_QEMU_H
#include "xr872_wifi.h"
#define VB_XR872_QEMU_SSID "voice-buddy-qemu"
typedef struct vb_xr872_wifi_qemu {
    bool scan_valid;
    bool scan_done;
} vb_xr872_wifi_qemu_t;
/* Synthetic open AP is a control abstraction, not a host RF scan or WPA test.
 * Data frames pass through the real guest lwIP stack and QEMU network backend.
 */
const vb_xr872_wlan_ops_t *vb_xr872_wifi_qemu_backend(void);
#endif
