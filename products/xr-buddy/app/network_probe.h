#ifndef VB_XR872_NETWORK_PROBE_H
#define VB_XR872_NETWORK_PROBE_H
#include "xr872_network.h"
/* Diagnostic HTTP health probe. No model/mock proxy and no audio/key data.
 * Caller supplies the endpoint for either hardware or QEMU. Plain HTTP here
 * is a transport smoke test; production voice traffic requires TLS support.
 */
typedef struct vb_xr872_probe_cfg {
    const char *ssid;
    const char *pass;
    const char *host;
    uint16_t port;
    const char *path;
    uint32_t timeout_ms;
} vb_xr872_probe_cfg_t;
int vb_xr872_network_probe(vb_xr872_network_t *network,
                           const vb_xr872_probe_cfg_t *cfg);
#endif
