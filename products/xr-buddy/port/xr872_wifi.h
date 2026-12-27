/* XR872 WLAN boundary: same controller for RF hardware and QEMU Ethernet.
 * Call all functions, including poll(), from one application task. Backend
 * callbacks must only latch status; application events are delivered by poll.
 * Instances, backend ops and callback contexts belong to the caller and must
 * outlive the controller. No reconnection policy is implemented here.
 */
#ifndef VB_XR872_WIFI_H
#define VB_XR872_WIFI_H
#include "vb_wifi.h"

typedef struct vb_xr872_link_status {
    bool associated;
    bool ipv4_ready;
    bool scan_done; /* consumed once by backend poll */
    vb_wifi_reason_t scan_reason;
    vb_wifi_reason_t reason;
} vb_xr872_link_status_t;

typedef struct vb_xr872_wlan_ops {
    int (*init)(void *ctx);
    int (*scan)(void *ctx);
    int (*scan_result)(void *ctx, vb_wifi_scan_ap_t *out, uint8_t cap,
                       uint8_t *count);
    int (*connect)(void *ctx, const char *ssid, const char *pass);
    int (*disconnect)(void *ctx);
    int (*poll)(void *ctx, vb_xr872_link_status_t *status);
} vb_xr872_wlan_ops_t;

typedef struct vb_xr872_wifi {
    const vb_xr872_wlan_ops_t *backend;
    void *backend_ctx;
    void (*event)(void *, vb_event_t, const void *);
    void *event_ctx;
    vb_wifi_state_t state;
    bool initialized;
    bool scanning;
    bool connecting;
    bool associated;
} vb_xr872_wifi_t;

int vb_xr872_wifi_setup(vb_xr872_wifi_t *wifi,
                        const vb_xr872_wlan_ops_t *backend, void *backend_ctx);
/* Poll from the owning task (e.g. every 10 ms), also while disconnected. */
int vb_xr872_wifi_poll(vb_xr872_wifi_t *wifi);
const vb_wifi_ops_t *vb_xr872_wifi_ops(void);
#endif
