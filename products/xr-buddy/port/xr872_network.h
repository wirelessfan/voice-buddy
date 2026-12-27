#ifndef VB_XR872_NETWORK_H
#define VB_XR872_NETWORK_H
#include "xr872_port.h"
#include "xr872_osal.h"
#include "xr872_net_lwip.h"
#include "xr872_wifi.h"
#include "xr872_wifi_hw.h"
#include "xr872_wifi_qemu.h"
#include "vb_wifi_sm.h"

typedef struct vb_xr872_network {
    vb_xr872_port_t port;
    vb_xr872_osal_t osal;
    vb_xr872_net_t net;
    vb_xr872_wifi_t wifi;
    vb_wifi_sm_t wifi_sm;
    union {
        vb_xr872_wifi_hw_t hw;
        vb_xr872_wifi_qemu_t qemu;
    } wlan;
} vb_xr872_network_t;

/* Initialize after platform_init; register once. Context is caller-owned with
 * firmware lifetime. poll() remains owned by the application's service task.
 * The _init_extra() form merges additional hook tables (audio, cloud, ...)
 * into the same single platform registration before it is done; NULL extra is
 * the plain network composition. */
int vb_xr872_network_init(vb_xr872_network_t *ctx);
int vb_xr872_network_init_extra(vb_xr872_network_t *ctx, const vb_xr872_hooks_t *extra);
int vb_xr872_network_poll(vb_xr872_network_t *ctx);
/* Selected by linking exactly one backend_*.c, not by application branches. */
int vb_xr872_network_backend_setup(vb_xr872_network_t *ctx);
/* Ends the app for the selected backend (semihosting exit under QEMU; a no-op
 * on hardware, which keeps running). */
void vb_xr872_network_finish(int result);
#endif
