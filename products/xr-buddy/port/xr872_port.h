/* xr872_port.h — XR872 adapter boundary
 *
 * The XR872 vendor SDK is intentionally not copied into this repository.  The
 * adapter accepts vendor-facing ops tables and translates their context and
 * callback ownership to sdk/common's single platform context.
 */
#ifndef VB_XR872_PORT_H
#define VB_XR872_PORT_H

#include "vb_platform.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vb_xr872_hook {
    const void *ops;
    void *ctx;
} vb_xr872_hook_t;

typedef struct vb_xr872_hooks {
    vb_xr872_hook_t osal;
    vb_xr872_hook_t wifi;
    vb_xr872_hook_t net;
    vb_xr872_hook_t audio;
    vb_xr872_hook_t aec;
    vb_xr872_hook_t pm;
    vb_xr872_hook_t ota;
    vb_xr872_hook_t cloud;
} vb_xr872_hooks_t;

typedef struct vb_xr872_port {
    vb_xr872_hooks_t hooks;
    vb_platform_ops_t platform_ops;

    void (*wifi_event)(void *ctx, vb_event_t ev, const void *data);
    void *wifi_event_ctx;
    void (*audio_frame)(void *ctx, const vb_audio_frame_t *frame);
    void *audio_frame_ctx;
    void (*aec_event)(void *ctx, vb_event_t ev, const void *data);
    void *aec_event_ctx;
    void (*cloud_event)(void *ctx, vb_event_t ev, const void *data);
    void *cloud_event_ctx;
} vb_xr872_port_t;

/* hooks are vendor SDK adapters owned by the caller and must outlive port. */
int vb_xr872_port_init(vb_xr872_port_t *port, const vb_xr872_hooks_t *hooks);
int vb_xr872_platform_register(vb_xr872_port_t *port);

#ifdef __cplusplus
}
#endif

#endif /* VB_XR872_PORT_H */
