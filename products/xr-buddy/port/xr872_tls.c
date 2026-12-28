/* xr872_tls.c — XR872 HTTP(S) transport on vb_net_ops + mbed TLS 2.16.
 *
 * See xr872_tls.h for the contract. Nothing here allocates after the first
 * TLS open: the mbed TLS contexts live in the caller's vb_xr872_tls_transport_t
 * and mbedtls_ssl_setup's record buffers are reused for every connection
 * (mbedtls_ssl_session_reset frees the per-session handshake data).
 *
 * Port note (mbedtls_hardware_poll): the symbol name is fixed by mbed TLS'
 * MBEDTLS_ENTROPY_HARDWARE_ALT; it is defined here so the rebuilt library
 * objects (built with xr872_mbedtls_config.h) resolve it.
 */
#include "xr872_tls.h"

#include "mbedtls/net_sockets.h" /* MBEDTLS_ERR_NET_* */

#include "kernel/os/os.h"
#include "driver/chip/hal_trng.h"
#include "net/sntp/sntp.h"

#include <string.h>
#include <sys/time.h>
#include <time.h>

#define VB_XR872_TLS_SLICE_MS 100u
#define VB_TIME_PLAUSIBLE_MIN 1577836800L /* 2020-01-01T00:00:00Z */

static uint32_t now_ms(const vb_xr872_tls_transport_t *t)
{
    if (t->millis != NULL) return t->millis(t->millis_ctx);
    return (uint32_t)((uint64_t)OS_GetTicks() * 1000u / OS_TickRateHz);
}

static int stop_requested(const vb_xr872_tls_transport_t *t)
{
    return t->should_stop != NULL && t->should_stop(t->stop_ctx) != 0;
}

/* ---- entropy for mbed TLS (MBEDTLS_ENTROPY_HARDWARE_ALT) ---- */
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    uint32_t rnd[4];
    size_t i = 0;

    (void)data;
    if (output == NULL || olen == NULL) return -1;
    while (i < len) {
        size_t n = len - i;

        if (n > sizeof(rnd)) n = sizeof(rnd);
        if (HAL_TRNG_Extract(0, rnd) == HAL_OK) {
            memcpy(output + i, rnd, n);
        } else {
            /* TRNG not available: mix the free-running tick counter and the
             * lwIP/SDK random source; enough for a transient handshake nonce */
            uint32_t v = OS_Rand32() ^ (uint32_t)OS_GetTicks();
            if (n > sizeof(v)) n = sizeof(v);
            memcpy(output + i, &v, n);
        }
        i += n;
    }
    *olen = len;
    return 0;
}

/* ---- SNTP time (certificate validity depends on the system clock) ---- */
int vb_xr872_tls_sync_time(const char *server_name, int timeout_ms)
{
    sntp_arg arg;
    struct timeval tv;
    int rc;

    memset(&arg, 0, sizeof(arg));
    memset(&tv, 0, sizeof(tv));
    /* sntp_arg.server_name is only read, the API takes char* */
    arg.server_name = (char *)(uintptr_t)server_name;
    arg.recv_timeout = timeout_ms > 0 ? timeout_ms : 3000;
    arg.retry_times = 2;
    rc = sntp_get_time(&arg, &tv);
    if (rc != 0) return VB_ERR_IO;
    if (settimeofday(&tv, NULL) != 0) return VB_ERR_IO;
    return VB_OK;
}

int vb_xr872_tls_time_plausible(void)
{
    time_t now = time(NULL);
    return now >= VB_TIME_PLAUSIBLE_MIN;
}

/* ---- UTC breakdown for mbed TLS certificate validity (no libc gmtime) ----
 * Howard Hinnant's civil-from-days algorithm; valid for the 32-bit time_t
 * range this firmware uses. Replaces newlib's gmtime, which would drag the
 * timezone/locale/stdio code into the image. */
struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *tt, struct tm *tm_buf)
{
    int64_t secs, days, rem;
    int64_t z, era, doe, yoe, y, doy, mp, d, m;
    unsigned wday;

    if (tt == NULL || tm_buf == NULL) return NULL;
    secs = (int64_t)*tt;
    days = secs / 86400;
    rem = secs % 86400;
    if (rem < 0) { rem += 86400; days -= 1; }
    wday = (unsigned)((days + 4) % 7);
    if ((int64_t)wday > 6) wday = (unsigned)(wday + 7);
    z = days + 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y += 1;

    memset(tm_buf, 0, sizeof(*tm_buf));
    tm_buf->tm_year = (int)(y - 1900);
    tm_buf->tm_mon = (int)(m - 1);
    tm_buf->tm_mday = (int)d;
    tm_buf->tm_hour = (int)(rem / 3600);
    tm_buf->tm_min = (int)((rem % 3600) / 60);
    tm_buf->tm_sec = (int)(rem % 60);
    tm_buf->tm_wday = (int)wday;
    tm_buf->tm_yday = 0;
    tm_buf->tm_isdst = 0;
    return tm_buf;
}

/* ---- mbed TLS context mount (once) ---- */
static void tls_unmount(vb_xr872_tls_transport_t *t)
{
    mbedtls_ssl_free(&t->ssl);
    mbedtls_ssl_config_free(&t->conf);
    mbedtls_ctr_drbg_free(&t->drbg);
    mbedtls_entropy_free(&t->entropy);
    mbedtls_x509_crt_free(&t->ca);
    t->mounted = 0;
    t->ca_loaded = 0;
}

static int tls_mount(vb_xr872_tls_transport_t *t)
{
    static const unsigned char pers[] = "vb-xr872-tls";
    int rc;

    if (t->mounted) return t->ca_loaded ? VB_OK : VB_ERR_NOT_READY;
    if (t->ca_pem == NULL || t->ca_len == 0u) return VB_ERR_NOT_READY;
    mbedtls_ssl_init(&t->ssl);
    mbedtls_ssl_config_init(&t->conf);
    mbedtls_ctr_drbg_init(&t->drbg);
    mbedtls_entropy_init(&t->entropy);
    mbedtls_x509_crt_init(&t->ca);
    rc = mbedtls_ctr_drbg_seed(&t->drbg, mbedtls_entropy_func, &t->entropy,
                               pers, sizeof(pers) - 1u);
    if (rc == 0) {
        /* the bundle is NUL-terminated PEM text; parse reports the number of
         * failed certificates as a positive value. Reject when every cert
         * failed (empty chain). */
        rc = mbedtls_x509_crt_parse(&t->ca, (const unsigned char *)t->ca_pem, t->ca_len);
        if (rc > 0) rc = (t->ca.raw.p != NULL) ? 0 : MBEDTLS_ERR_X509_BAD_INPUT_DATA;
        if (rc < 0) rc = MBEDTLS_ERR_X509_BAD_INPUT_DATA;
    }
    if (rc == 0) {
        rc = mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_CLIENT,
                                         MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT);
        mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&t->conf, &t->ca, NULL);
        mbedtls_ssl_conf_rng(&t->conf, mbedtls_ctr_drbg_random, &t->drbg);
        if (rc == 0) rc = mbedtls_ssl_setup(&t->ssl, &t->conf);
    }
    if (rc != 0) {
        tls_unmount(t);
        return VB_ERR_IO;
    }
    t->mounted = 1;
    t->ca_loaded = 1;
    return VB_OK;
}

/* ---- mbed TLS BIO callbacks over vb_net_ops ---- */
static int tls_bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    vb_xr872_tls_transport_t *t = ctx;
    size_t sent = 0;

    if (t->net_conn == NULL) return MBEDTLS_ERR_NET_CONN_RESET;
    while (sent < len) {
        size_t chunk = len - sent;
        int rc;

        if (chunk > 0xffffu) chunk = 0xffffu;
        rc = t->net->tcp_send(t->net_ctx, t->net_conn, buf + sent, (uint16_t)chunk);
        if (rc != VB_OK) return MBEDTLS_ERR_NET_SEND_FAILED;
        sent += chunk;
    }
    return (int)len;
}

static int tls_bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    vb_xr872_tls_transport_t *t = ctx;
    uint32_t start;

    if (t->net_conn == NULL) return MBEDTLS_ERR_NET_CONN_RESET;
    if (len > 0xffffu) len = 0xffffu;
    start = now_ms(t);
    for (;;) {
        int rc;

        if (stop_requested(t)) return MBEDTLS_ERR_NET_RECV_FAILED;
        rc = t->net->tcp_recv(t->net_ctx, t->net_conn, buf, (uint16_t)len,
                              VB_XR872_TLS_SLICE_MS);
        if (rc > 0) return rc;
        if (rc == 0) return 0; /* orderly EOF */
        if (rc != VB_ERR_TIMEOUT) return MBEDTLS_ERR_NET_RECV_FAILED;
        if (t->io_timeout_ms != 0u && now_ms(t) - start >= t->io_timeout_ms)
            return MBEDTLS_ERR_SSL_TIMEOUT;
    }
}

/* ---- vb_http_transport_t ---- */
static int tr_open(void *ctx, const char *host, uint16_t port, int tls,
                   uint32_t timeout_ms, void **conn)
{
    vb_xr872_tls_transport_t *t = ctx;
    int rc;

    if (t == NULL || host == NULL || port == 0u || timeout_ms == 0u || conn == NULL)
        return VB_ERR_INVALID_ARG;
    *conn = NULL;
    if (t->used) return VB_ERR_BUSY;
    if (strlen(host) >= sizeof(t->host)) return VB_ERR_INVALID_ARG;
    if (t->net == NULL || t->net->tcp_connect == NULL) return VB_ERR_NOT_READY;
    if (tls) {
        rc = tls_mount(t);
        if (rc != VB_OK) return rc;
    }
    rc = t->net->tcp_connect(t->net_ctx, host, port, timeout_ms, &t->net_conn);

    if (rc != VB_OK) {
        t->net_conn = NULL;
        return rc;
    }
    strcpy(t->host, host);
    t->timeout_ms = timeout_ms;
    if (!tls) {
        t->used = 1u;
        t->tls_active = 0u;
        *conn = t;
        return VB_OK;
    }
    {
        const char *name = t->server_name != NULL ? t->server_name : t->host;
        uint32_t start = now_ms(t);

        rc = mbedtls_ssl_session_reset(&t->ssl);
        if (rc == 0) rc = mbedtls_ssl_set_hostname(&t->ssl, name);
        if (rc == 0) {
            mbedtls_ssl_set_bio(&t->ssl, t, tls_bio_send, tls_bio_recv, NULL);
            for (;;) {
                uint32_t elapsed = now_ms(t) - start;
                if (stop_requested(t) || elapsed >= timeout_ms) {
                    rc = MBEDTLS_ERR_SSL_TIMEOUT;
                    break;
                }
                t->io_timeout_ms = timeout_ms - elapsed;
                rc = mbedtls_ssl_handshake(&t->ssl);
                if (rc == 0) break;
                if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE)
                    break;
            }
            if (rc == 0 && mbedtls_ssl_get_verify_result(&t->ssl) != 0u)
                rc = MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
        }
        if (rc != 0) {
            if (t->net_conn != NULL) {
                t->net->tcp_close(t->net_ctx, t->net_conn);
                t->net_conn = NULL;
            }
            if (stop_requested(t)) return VB_ERR_CANCELED;
            if (rc == MBEDTLS_ERR_SSL_TIMEOUT) return VB_ERR_TIMEOUT;
            return VB_ERR_IO;
        }
    }
    t->used = 1u;
    t->tls_active = 1u;
    *conn = t;
    return VB_OK;
}

static int tr_write(void *ctx, void *conn, const void *data, uint16_t len)
{
    vb_xr872_tls_transport_t *t = ctx;
    const unsigned char *p = data;

    (void)conn;
    if (t == NULL || data == NULL || !t->used || t->net_conn == NULL)
        return VB_ERR_INVALID_ARG;
    if (!t->tls_active)
        return t->net->tcp_send(t->net_ctx, t->net_conn, data, len);
    {
        size_t sent = 0;
        uint32_t start = now_ms(t);

        while (sent < len) {
            uint32_t elapsed = now_ms(t) - start;
            int rc;

            if (stop_requested(t)) return VB_ERR_CANCELED;
            if (elapsed >= t->timeout_ms) return VB_ERR_TIMEOUT;
            t->io_timeout_ms = t->timeout_ms - elapsed;
            rc = mbedtls_ssl_write(&t->ssl, p + sent, (size_t)len - sent);

            if (rc > 0) {
                sent += (size_t)rc;
                continue;
            }
            if (rc == MBEDTLS_ERR_SSL_WANT_WRITE || rc == MBEDTLS_ERR_SSL_WANT_READ) {
                if (stop_requested(t)) return VB_ERR_CANCELED;
                if (now_ms(t) - start >= t->timeout_ms) return VB_ERR_TIMEOUT;
                continue;
            }
            if (stop_requested(t)) return VB_ERR_CANCELED;
            if (rc == MBEDTLS_ERR_SSL_TIMEOUT) return VB_ERR_TIMEOUT;
            return VB_ERR_IO;
        }
    }
    return VB_OK;
}

static int tr_read(void *ctx, void *conn, void *buf, uint16_t cap, uint32_t timeout_ms, int *eof)
{
    vb_xr872_tls_transport_t *t = ctx;
    uint32_t start;

    (void)conn;
    if (t == NULL || buf == NULL || cap == 0u || eof == NULL || !t->used)
        return VB_ERR_INVALID_ARG;
    *eof = 0;
    if (stop_requested(t)) return VB_ERR_CANCELED;
    start = now_ms(t);
    if (!t->tls_active) {
        /* wait in slices so a cancel request is noticed within ~100 ms */
        for (;;) {
            uint32_t used = now_ms(t) - start;
            uint32_t left = used >= timeout_ms ? 0u : timeout_ms - used;
            int rc;

            if (left == 0u) return VB_ERR_TIMEOUT;
            rc = t->net->tcp_recv(t->net_ctx, t->net_conn, buf, cap,
                                  left < VB_XR872_TLS_SLICE_MS ? left : VB_XR872_TLS_SLICE_MS);
            if (rc > 0) return rc;
            if (rc == 0) { *eof = 1; return 0; }
            if (rc != VB_ERR_TIMEOUT) return rc;
            if (stop_requested(t)) return VB_ERR_CANCELED;
        }
    }
    t->io_timeout_ms = timeout_ms;
    for (;;) {
        int rc = mbedtls_ssl_read(&t->ssl, (unsigned char *)buf, cap);

        if (rc > 0) return rc;
        if (rc == 0 || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
            *eof = 1;
            return 0;
        }
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (stop_requested(t)) return VB_ERR_CANCELED;
            if (now_ms(t) - start >= timeout_ms) return VB_ERR_TIMEOUT;
            continue;
        }
        if (stop_requested(t)) return VB_ERR_CANCELED;
        if (rc == MBEDTLS_ERR_SSL_TIMEOUT) return VB_ERR_TIMEOUT;
        return VB_ERR_IO;
    }
}

static void tr_close(void *ctx, void *conn)
{
    vb_xr872_tls_transport_t *t = ctx;

    (void)conn;
    if (t == NULL || !t->used) return;
    if (t->tls_active) {
        t->io_timeout_ms = VB_XR872_TLS_SLICE_MS;
        (void)mbedtls_ssl_close_notify(&t->ssl);
        t->tls_active = 0u;
    }
    if (t->net_conn != NULL) {
        t->net->tcp_close(t->net_ctx, t->net_conn);
        t->net_conn = NULL;
    }
    t->used = 0u;
}

static const vb_http_transport_t g_tls_transport = {
    tr_open, tr_write, tr_read, tr_close
};

const vb_http_transport_t *vb_xr872_tls_transport_ops(void)
{
    return &g_tls_transport;
}

void vb_xr872_tls_transport_init(vb_xr872_tls_transport_t *t,
                                 const vb_net_ops_t *net, void *net_ctx)
{
    if (t == NULL) return;
    memset(t, 0, sizeof(*t));
    t->net = net;
    t->net_ctx = net_ctx;
}

void vb_xr872_tls_transport_deinit(vb_xr872_tls_transport_t *t)
{
    if (t == NULL) return;
    if (t->used) tr_close(t, t);
    if (t->mounted) tls_unmount(t);
}

int vb_xr872_tls_set_ca(vb_xr872_tls_transport_t *t, const char *server_name,
                        const char *ca_pem, uint32_t ca_len)
{
    if (t == NULL) return VB_ERR_INVALID_ARG;
    if (t->mounted) return VB_ERR_STATE; /* policy is fixed once TLS was mounted */
    if (ca_pem == NULL || ca_len == 0u) {
        t->ca_pem = NULL;
        t->ca_len = 0u;
        t->server_name = server_name;
        return VB_ERR_INVALID_ARG;
    }
    t->server_name = server_name;
    t->ca_pem = ca_pem;
    t->ca_len = ca_len;
    return VB_OK;
}
