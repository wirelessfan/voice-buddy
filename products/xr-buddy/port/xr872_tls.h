/* xr872_tls.h — XR872 HTTP(S) transport callbacks for vb_cloud_http.
 *
 * Implements vb_http_transport_t over the shared vb_net_ops_t socket layer
 * (xr872_net_lwip.c, same lwIP sockets on RF and QEMU):
 *   - tls == 0: plain TCP through vb_net_ops.
 *   - tls == 1: mbed TLS 2.16 (SDK sources rebuilt with xr872_mbedtls_config.h
 *     so ECDHE + AES-GCM work; the SDK's prebuilt libmbedtls.a only has RSA
 *     key exchange). Certificate chain + hostname are verified with
 *     MBEDTLS_SSL_VERIFY_REQUIRED against the CA bundle set by the caller;
 *     the hostname is also sent as SNI unless server_name is overridden.
 *
 * One connection at a time (the cloud worker is serial); the transport
 * context lives for the firmware lifetime and is caller-owned. mbed TLS
 * context + record buffers are allocated on the first TLS open and reused
 * across connections (mbedtls_ssl_session_reset frees per-session data).
 */
#ifndef VB_XR872_TLS_H
#define VB_XR872_TLS_H

/* Compile xr872_tls.c and the mbedtls library objects with the same config
 * (the port Makefile passes -DMBEDTLS_CONFIG_FILE="xr872_mbedtls_config.h"
 * for both; the config header itself is only visible in port/). */
#ifndef MBEDTLS_CONFIG_FILE
#error "MBEDTLS_CONFIG_FILE must select xr872_mbedtls_config.h for the TLS port"
#endif

#include "vb_cloud_http.h"
#include "vb_net.h"

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vb_xr872_tls_transport {
    /* socket layer (vb_xr872_net_ops()) and its context */
    const vb_net_ops_t *net;
    void *net_ctx;
    /* optional hooks: clock for handshake deadline, abort between slices */
    uint32_t (*millis)(void *ctx);
    void *millis_ctx;
    int (*should_stop)(void *ctx);
    void *stop_ctx;

    /* TLS policy: server name for SNI + hostname check (NULL = connect host),
     * CA bundle as PEM text (NUL-terminated, ca_len includes the NUL) */
    const char *server_name;
    const char *ca_pem;
    uint32_t ca_len;

    /* runtime state (single connection) */
    uint8_t used;
    uint8_t tls_active;
    uint8_t mounted;     /* mbedtls contexts created (first TLS open) */
    uint8_t ca_loaded;
    vb_net_conn_t *net_conn;
    uint32_t timeout_ms;
    uint32_t io_timeout_ms;      /* current recv deadline inside mbed TLS BIO */
    char host[VB_CLOUD_HTTP_HOST_MAX];
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_context entropy;
    mbedtls_x509_crt ca;
} vb_xr872_tls_transport_t;

void vb_xr872_tls_transport_init(vb_xr872_tls_transport_t *t,
                                 const vb_net_ops_t *net, void *net_ctx);

/* Close any active socket and free mounted mbed TLS contexts/CA chain. */
void vb_xr872_tls_transport_deinit(vb_xr872_tls_transport_t *t);

/* Configure TLS: server_name (SNI/hostname; NULL = use the connect host),
 * ca_pem/ca_len: PEM bundle text incl. terminating NUL. Call before the first
 * TLS open; returns VB_ERR_INVALID_ARG if ca_pem is empty. */
int vb_xr872_tls_set_ca(vb_xr872_tls_transport_t *t, const char *server_name,
                        const char *ca_pem, uint32_t ca_len);

/* The vb_http_transport_t view over this context (open/write/read/close). */
const vb_http_transport_t *vb_xr872_tls_transport_ops(void);

/* Best-effort SNTP time sync (sets the system clock used by certificate
 * validity checks). server_name may be NULL for the SDK default
 * (pool.ntp.org). Returns VB_OK or VB_ERR_IO/VB_ERR_TIMEOUT. */
int vb_xr872_tls_sync_time(const char *server_name, int timeout_ms);

/* 1 when the system clock is past 2020-01-01 (a TLS certificate can only be
 * validated with a plausible time). */
int vb_xr872_tls_time_plausible(void);

#ifdef __cplusplus
}
#endif

#endif /* VB_XR872_TLS_H */
