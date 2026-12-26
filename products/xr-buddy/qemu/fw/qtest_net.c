/*
 * qtest_net.c — virtual WIFIC / lwIP end-to-end check.
 *
 * Brings up the virtual WIFIC driver (DHCP on QEMU user net, static
 * 10.0.2.15 fallback), exercises the scan/connect control plane and
 * performs a TCP/HTTP POST to 10.0.2.2:18080, where the QEMU user-mode
 * network forwards to the host's mock AI service started by run-qtest.*.
 * This proves the full path: WIFIC rings + IRQ, lwIP DHCP/ARP/IP/TCP,
 * sockets and an HTTP request/response round trip.
 */
#include <stdio.h>
#include <string.h>

#include "kernel/os/os.h"
#include "lwip/sockets.h"
#include "lwip/ip_addr.h"

#include "qtest.h"
#include "wific.h"

#define VB_NET_SERVER_IP    "10.0.2.2"
#define VB_NET_SERVER_PORT  18080

static char net_req[512];
static char net_resp[1024];

int vb_qtest_net_run(void)
{
    const char *body =
        "{\"model\":\"xr872\",\"messages\":[{\"role\":\"user\","
        "\"content\":\"ping\"}]}";
    struct sockaddr_in addr;
    struct timeval tv;
    struct netif *nif;
    const uint8_t *mac;
    int s, n, total, r;

    if (vb_wific_init() != 0) {
        printf("[qtest] net: virtual WIFIC not found (start QEMU with "
               "-netdev user,id=net0)\n");
        return -1;
    }
    nif = vb_wific_netif();
    mac = vb_wific_mac();

    /* control plane: scan and connect always succeed on the virtual WIFIC */
    if (vb_wific_cmd_scan() != 0 || vb_wific_cmd_connect() != 0 ||
        !vb_wific_connected()) {
        printf("[qtest] net: scan/connect command failed\n");
        return -1;
    }
    OS_MSleep(20);

    printf("[qtest] net: wl up=%d link=%d connected=%d "
           "mac=%02x:%02x:%02x:%02x:%02x:%02x ip=%s\n",
           netif_is_up(nif) ? 1 : 0, vb_wific_link_up(),
           vb_wific_connected(),
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
           ipaddr_ntoa(&nif->ip_addr));

    if (!vb_wific_link_up() || nif->ip_addr.addr == 0) {
        printf("[qtest] net: link down or no IP address\n");
        return -1;
    }

    n = snprintf(net_req, sizeof(net_req),
                 "POST /v1/chat HTTP/1.0\r\n"
                 "Host: ai.local\r\n"
                 "Content-Type: application/json\r\n"
                 "Content-Length: %u\r\n"
                 "\r\n%s",
                 (unsigned)strlen(body), body);
    if (n <= 0 || n >= (int)sizeof(net_req)) {
        printf("[qtest] net: request too long\n");
        return -1;
    }

    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        printf("[qtest] net: socket failed (%d)\n", s);
        return -1;
    }
    tv.tv_sec = 0;
    tv.tv_usec = 100000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(VB_NET_SERVER_PORT);
    addr.sin_addr.s_addr = ipaddr_addr(VB_NET_SERVER_IP);

    r = connect(s, (struct sockaddr *)&addr, sizeof(addr));
    if (r != 0) {
        printf("[qtest] net: connect %s:%u failed (%d)\n",
               VB_NET_SERVER_IP, (unsigned)VB_NET_SERVER_PORT, r);
        close(s);
        return -1;
    }
    printf("[qtest] net: tcp connected to %s:%u, irqs=%u\n",
           VB_NET_SERVER_IP, (unsigned)VB_NET_SERVER_PORT,
           vb_wific_irq_count());

    r = send(s, net_req, (size_t)n, 0);
    if (r != n) {
        printf("[qtest] net: send failed (%d of %d)\n", r, n);
        close(s);
        return -1;
    }

    total = 0;
    {
        int waited = 0;
        while (total < (int)sizeof(net_resp) - 1) {
            r = recv(s, net_resp + total, sizeof(net_resp) - 1 - total, 0);
            if (r > 0) {
                total += r;
                waited = 0;
                continue;
            }
            if (r == 0 || waited >= 5000) {
                break;
            }
            waited += 100;
            OS_MSleep(10);
        }
    }
    net_resp[total] = '\0';
    close(s);

    printf("[qtest] net: http response %d bytes: %.96s\n", total, net_resp);
    if (strstr(net_resp, "200 OK") == NULL || strstr(net_resp, "pong") == NULL) {
        printf("[qtest] net: unexpected HTTP response\n");
        return -1;
    }
    if (vb_wific_irq_count() == 0) {
        printf("[qtest] net: no WIFIC IRQ seen\n");
        return -1;
    }
    printf("[qtest] net ok: %s:%u HTTP 200, irqs=%u\n",
           VB_NET_SERVER_IP, (unsigned)VB_NET_SERVER_PORT,
           vb_wific_irq_count());
    return 0;
}
