/* xr872_cloud.h — vb_cloud_ops_t on the XR872 network port.
 *
 * Composition (no chip assumptions in sdk/common):
 *   vb_cloud_client (sdk/common)  — single upload slot, cancel, retry policy
 *     -> vb_cloud_http (sdk/common) — one HTTP transaction, streamed ADPCM body
 *        -> vb_http_transport_t = xr872_tls.c (TCP or mbed TLS over vb_net_ops)
 *   vb_xr872_cloud_t adds the worker task, a lock-protected wake semaphore,
 *   and the vb_cloud_ops_t vtable that is registered as the platform's cloud
 *   hook (xr872_network.h extra hooks).
 *
 * Context: one instance per firmware (caller-owned, firmware lifetime).
 * upload_audio/cancel_audio/connect/send are called from the application
 * task; the upload runs in the cloud worker task and invokes done_cb there
 * (exactly once). The worker is started by connect() and never stopped while
 * the firmware runs. Stack: the TLS handshake runs in the worker, hence the
 * 8 KiB stack; heap is allocated by mbed TLS on open and freed on close.
 */
#ifndef VB_XR872_CLOUD_H
#define VB_XR872_CLOUD_H

#include "vb_cloud.h"
#include "vb_cloud_client.h"
#include "vb_cloud_http.h"
#include "vb_net.h"
#include "xr872_tls.h"

#include "kernel/os/os.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_XR872_CLOUD_URL_MAX 128u
#define VB_XR872_CLOUD_TIMEOUT_MS 4000u
#define VB_XR872_CLOUD_WORKER_STACK 12288u /* TLS handshake stack depth */
#define VB_XR872_CLOUD_WORKER_PRIO OS_THREAD_PRIO_APP

typedef struct vb_xr872_cloud_stats {
    uint32_t uploads;
    uint32_t completed_ok;
    uint32_t completed_http;
    uint32_t completed_fail;
    uint32_t canceled;
    uint32_t retries;
} vb_xr872_cloud_stats_t;

typedef struct vb_xr872_cloud {
    vb_xr872_tls_transport_t tls;
    vb_cloud_client_t client;
    const vb_net_ops_t *net;
    void *net_ctx;
    OS_Mutex_t lock;
    OS_Semaphore_t wake;
    OS_Thread_t worker;
    volatile bool stop;
    volatile bool worker_exited;
    bool initialized;
    bool started;
    uint8_t time_synced;        /* SNTP attempt done for this firmware run */
    char url[VB_XR872_CLOUD_URL_MAX];
    char device_id[VB_CLOUD_DEVICE_ID_MAX + 1u];
    char server_name[VB_CLOUD_HTTP_HOST_MAX];
    const char *ca_pem;
    uint32_t ca_len;
    uint32_t timeout_ms;
} vb_xr872_cloud_t;

/* Configure and initialise the cloud port. net/net_ctx are the shared lwIP
 * socket ops (vb_xr872_net_ops() with &network.net). token may be NULL/"".
 * ca_pem/ca_len: PEM bundle for HTTPS (NUL-terminated text, length incl. NUL);
 * NULL/0 leaves HTTPS refused (HTTP-only builds). server_name: SNI/hostname
 * check override (NULL = the URL host). Does not start the worker; connect()
 * does. */
int vb_xr872_cloud_init(vb_xr872_cloud_t *cloud,
                        const vb_net_ops_t *net, void *net_ctx,
                        const char *token, const char *ca_pem, uint32_t ca_len,
                        const char *server_name, uint32_t timeout_ms);

/* The vb_cloud_ops_t view over this context (register as hooks.cloud). */
const vb_cloud_ops_t *vb_xr872_cloud_ops(void);

/* Stop the worker (bounded wait) and release RTOS objects. For tests/shutdown. */
void vb_xr872_cloud_deinit(vb_xr872_cloud_t *cloud);

void vb_xr872_cloud_stats(const vb_xr872_cloud_t *cloud,
                          vb_xr872_cloud_stats_t *stats);

/* 1 while an upload (including a canceled one being torn down) still owns
 * the single cloud slot. Used by the voice app to avoid overwriting the
 * ADPCM buffer that the transport may still be reading. */
int vb_xr872_cloud_busy(const vb_xr872_cloud_t *cloud);

/* Bytes left on the cloud worker's stack at its high-water mark (0 when not
 * running / unsupported). */
uint32_t vb_xr872_cloud_worker_stack_min_free(const vb_xr872_cloud_t *cloud);

#ifdef __cplusplus
}
#endif

#endif /* VB_XR872_CLOUD_H */
