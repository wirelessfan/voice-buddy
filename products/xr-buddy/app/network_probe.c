#include "network_probe.h"
#include <stdio.h>
#include <string.h>

int vb_xr872_network_probe(vb_xr872_network_t *n, const vb_xr872_probe_cfg_t *cfg)
{
    const vb_platform_ops_t *p = vb_platform_ops();
    void *ctx = vb_platform_ctx();
    vb_net_conn_t *conn = NULL;
    char request[384], response[128];
    uint32_t start;
    int rc, len, total = 0;
    if (!p || !cfg || !cfg->ssid || !cfg->host || !cfg->path ||
        !cfg->timeout_ms) return VB_ERR_INVALID_ARG;
    rc = vb_wifi_sm_connect(&n->wifi_sm, cfg->ssid, cfg->pass, true);
    if (rc != VB_OK) return rc;
    start = p->osal->millis(ctx);
    while (vb_wifi_sm_state(&n->wifi_sm) != VB_WIFI_SM_ONLINE) {
        rc = vb_xr872_network_poll(n);
        if (rc != VB_OK) return rc;
        if (vb_wifi_sm_state(&n->wifi_sm) == VB_WIFI_SM_IDLE) return VB_ERR_IO;
        if (p->osal->millis(ctx) - start >= cfg->timeout_ms) {
            vb_wifi_sm_disconnect(&n->wifi_sm);
            return VB_ERR_TIMEOUT;
        }
        p->osal->sleep_ms(ctx, 10);
    }
    printf("[network] L3 ready; connecting %s:%u\n", cfg->host, cfg->port);
    rc = p->net->tcp_connect(ctx, cfg->host, cfg->port, cfg->timeout_ms, &conn);
    if (rc != VB_OK) return rc;
    len = snprintf(request, sizeof(request),
                   "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n",
                   cfg->path, cfg->host);
    if (len <= 0 || len >= (int)sizeof(request)) rc = VB_ERR_INVALID_ARG;
    else rc = p->net->tcp_send(ctx, conn, request, (uint16_t)len);
    start = p->osal->millis(ctx);
    while (rc == VB_OK && total < (int)sizeof(response) - 1) {
        uint32_t elapsed = p->osal->millis(ctx) - start;
        int received;
        if (elapsed >= cfg->timeout_ms) { rc = VB_ERR_TIMEOUT; break; }
        received = p->net->tcp_recv(ctx, conn, response + total,
                    (uint16_t)(sizeof(response) - 1 - total), cfg->timeout_ms - elapsed);
        if (received < 0) { rc = received; break; }
        if (!received) break;
        total += received;
        response[total] = '\0';
        /* This diagnostic needs just the status line, possibly split across
         * TCP reads. A cloud transport must parse the entire bounded body. */
        if (strstr(response, "\r\n")) break;
    }
    p->net->tcp_close(ctx, conn);
    if (rc != VB_OK) return rc;
    response[total] = '\0';
    if (strncmp(response, "HTTP/1.0 200 ", 13) != 0 &&
        strncmp(response, "HTTP/1.1 200 ", 13) != 0) return VB_ERR_IO;
    printf("[network] direct HTTP health probe passed\n");
    return VB_OK;
}
