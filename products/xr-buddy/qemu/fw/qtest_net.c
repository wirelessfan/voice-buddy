/*
 * qtest_net.c — virtual WIFIC / lwIP end-to-end check against the P0 gateway contract.
 *
 * Brings up the virtual WIFIC driver (DHCP on QEMU user net, static 10.0.2.15
 * fallback), exercises the scan/connect control plane and then talks to the
 * voice-buddy gateway exactly as the product will (docs/voice-buddy-p0-audio-protocol.md):
 *
 *   POST /v1/chat   P0 chat envelope                -> 200 chat_result
 *   POST /v1/audio  IMA ADPCM utterance (fixture)   -> 200 voice_result
 *   POST /v1/audio  with X-VB-Codec: pcm            -> 400 bad_audio_request
 *
 * The gateway sits on the host, which QEMU user-mode networking exposes as
 * 10.0.2.2. run-qtest.* start mock_ai.py on 127.0.0.1:18080; the VPS regression
 * builds this file with VB_NET_PORT=18082 so the firmware meets the real
 * gateway on its loopback port (VB_NET_PORT / VB_NET_DEVICE_TOKEN, gcc/Makefile).
 * This proves the whole path: WIFIC rings + IRQ, lwIP DHCP/ARP/IP/TCP, sockets,
 * HTTP round trips and the P0 contract seen from the device side.
 *
 * The utterance is carried pre-encoded (qtest_net_fixture.h, bytes per the
 * contract) because the device-side ADPCM encoder is a later milestone.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "kernel/os/os.h"
#include "lwip/sockets.h"
#include "lwip/ip_addr.h"

#include "qtest.h"
#include "wific.h"
#include "qtest_net_fixture.h"

/*
 * Where the gateway is (gcc/Makefile turns VB_NET_PORT / VB_NET_DEVICE_TOKEN into
 * these macros):
 *   VB_NET_PORT=18082                         the VPS gateway on loopback
 *   VB_NET_DEVICE_TOKEN="..."                 a token-protected gateway
 */
#ifndef VB_NET_SERVER_IP
#define VB_NET_SERVER_IP        "10.0.2.2"   /* the host, under QEMU user-mode networking */
#endif
#ifndef VB_NET_SERVER_PORT
#define VB_NET_SERVER_PORT      18080        /* where run-qtest.* start mock_ai.py */
#endif
#ifndef VB_NET_HAVE_TOKEN
#define VB_NET_HAVE_TOKEN       0
#endif
#ifndef VB_NET_DEVICE_TOKEN
#define VB_NET_DEVICE_TOKEN     ""
#endif
#define VB_NET_HOST             "voice-buddy"
#define VB_NET_DEVICE_ID        "qemu-0001"
#define VB_NET_SESSION_ID       "qemu-session-0001"
#if VB_NET_HAVE_TOKEN
#define VB_NET_AUTH_HEADER      "Authorization: Bearer " VB_NET_DEVICE_TOKEN "\r\n"
#else
#define VB_NET_AUTH_HEADER      ""
#endif

/*
 * Socket timeouts: every blocking call gives up after one tick without progress
 * and is retried until its limit. A real gateway may need a few seconds for ASR
 * and the model before the first byte of the answer, so receiving waits longer.
 */
#define VB_NET_IO_TICK_MS       100
#define VB_NET_SEND_LIMIT_MS    10000
#define VB_NET_RECV_LIMIT_MS    20000
#define VB_NET_SEND_CHUNK       1024     /* at most one TCP segment per send() */

static char net_req[768];
static char net_resp[1024];

/* "HTTP/1.0 200 OK" -> 200, -1 when the buffer does not start with a status line */
static int vb_net_status_code(const char *response)
{
    const char *space = strchr(response, ' ');

    if (strncmp(response, "HTTP/", 5) != 0 || space == NULL ||
        space[1] < '0' || space[1] > '9' || space[2] < '0' || space[2] > '9' ||
        space[3] < '0' || space[3] > '9') {
        return -1;
    }
    return (space[1] - '0') * 100 + (space[2] - '0') * 10 + (space[3] - '0');
}

static int vb_net_retryable(void)
{
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == ETIMEDOUT || errno == EINTR;
}

/* Print at most `cap` bytes of `text`, never cutting inside a UTF-8 character:
 * a line ending in a partial character is invalid UTF-8 and gets dropped by log tools. */
static void vb_net_print_prefix(const char *text, int cap)
{
    int len = (int)strlen(text);
    int end = (len < cap) ? len : cap;

    while (end > 0 && (((unsigned char)text[end]) & 0xC0) == 0x80) {
        end--;
    }
    printf("%.*s", end, text);
}

static int vb_net_send_all(int s, const char *data, int len)
{
    int sent = 0;
    int idle = 0;
    int chunk, r;

    while (sent < len) {
        chunk = len - sent;
        if (chunk > VB_NET_SEND_CHUNK) {
            chunk = VB_NET_SEND_CHUNK;
        }
        r = send(s, data + sent, chunk, 0);
        if (r > 0) {
            sent += r;
            idle = 0;
        } else if (r < 0 && vb_net_retryable()) {
            idle += VB_NET_IO_TICK_MS;
            if (idle >= VB_NET_SEND_LIMIT_MS) {
                break;
            }
        } else {
            break;
        }
    }
    return (sent == len) ? 0 : -1;
}

/* Reads until the gateway closes the connection (HTTP/1.0) or the limit passes. */
static int vb_net_receive(int s)
{
    int total = 0;
    int idle = 0;
    int r;

    while (total < (int)sizeof(net_resp) - 1) {
        r = recv(s, net_resp + total, sizeof(net_resp) - 1 - total, 0);
        if (r > 0) {
            total += r;
            idle = 0;
        } else if (r < 0 && vb_net_retryable()) {
            idle += VB_NET_IO_TICK_MS;
            if (idle >= VB_NET_RECV_LIMIT_MS) {
                break;
            }
        } else {
            break;
        }
    }
    net_resp[total] = '\0';
    return total;
}

/*
 * One HTTP/1.0 exchange: headers then body to the gateway, the whole reply into
 * net_resp. Returns the reply length, -1 when the exchange itself failed.
 */
static int vb_net_exchange(const char *headers, int headers_len, const char *body, int body_len)
{
    struct sockaddr_in addr;
    struct timeval tv;
    int s, total;

    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        printf("[qtest] net: socket failed (%d)\n", s);
        return -1;
    }
    tv.tv_sec = 0;
    tv.tv_usec = VB_NET_IO_TICK_MS * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(VB_NET_SERVER_PORT);
    addr.sin_addr.s_addr = ipaddr_addr(VB_NET_SERVER_IP);

    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        printf("[qtest] net: connect %s:%u failed (%d)\n",
               VB_NET_SERVER_IP, (unsigned)VB_NET_SERVER_PORT, errno);
        close(s);
        return -1;
    }
    if (vb_net_send_all(s, headers, headers_len) != 0 || vb_net_send_all(s, body, body_len) != 0) {
        printf("[qtest] net: send to %s:%u failed (%d)\n",
               VB_NET_SERVER_IP, (unsigned)VB_NET_SERVER_PORT, errno);
        close(s);
        return -1;
    }
    total = vb_net_receive(s);
    close(s);
    if (total <= 0) {
        printf("[qtest] net: no response from %s:%u\n", VB_NET_SERVER_IP, (unsigned)VB_NET_SERVER_PORT);
        return -1;
    }
    return total;
}

/* The reply must carry the status and (when given) a JSON fragment such as
 * "\"type\":\"chat_result\""; on mismatch it is printed, never the request. */
static int vb_net_expect(const char *what, int total, int want, const char *fragment)
{
    int code = vb_net_status_code(net_resp);

    if (total > 0 && code == want && (fragment == NULL || strstr(net_resp, fragment) != NULL)) {
        return 0;
    }
    printf("[qtest] net: %s: HTTP %d, want %d: ", what, code, want);
    vb_net_print_prefix(total > 0 ? net_resp : "(no response)", 96);
    printf("\n");
    return -1;
}

static int vb_net_check_chat(void)
{
    static const char body[] =
        "{\"version\":1,\"type\":\"chat\",\"device_id\":\"" VB_NET_DEVICE_ID "\","
        "\"session_id\":\"" VB_NET_SESSION_ID "\",\"seq\":1,\"text\":\"hello\"}";
    const char *answer;
    int n, total;

    n = snprintf(net_req, sizeof(net_req),
                 "POST /v1/chat HTTP/1.0\r\n"
                 "Host: " VB_NET_HOST "\r\n"
                 VB_NET_AUTH_HEADER
                 "Content-Type: application/json\r\n"
                 "Content-Length: %u\r\n"
                 "\r\n", (unsigned)(sizeof(body) - 1));
    if (n <= 0 || n >= (int)sizeof(net_req)) {
        printf("[qtest] net: request too long\n");
        return -1;
    }
    total = vb_net_exchange(net_req, n, body, (int)sizeof(body) - 1);
    if (vb_net_expect("POST /v1/chat", total, 200, "\"type\":\"chat_result\"") != 0 ||
        strstr(net_resp, "\"session_id\":\"" VB_NET_SESSION_ID "\"") == NULL) {
        return -1;
    }
    answer = strstr(net_resp, "\"answer\":\"");
    if (answer == NULL || answer[10] == '"') {
        printf("[qtest] net: chat_result carries no answer\n");
        return -1;
    }
    printf("[qtest] net ok: POST /v1/chat -> 200 chat_result, ");
    vb_net_print_prefix(answer, 72);
    printf("\n");
    return 0;
}

/* One /v1/audio request carrying the fixture; `codec` selects the contract case. */
static int vb_net_audio(const char *codec, int want, const char *fragment, const char *what)
{
    int n, total;

    n = snprintf(net_req, sizeof(net_req),
                 "POST /v1/audio HTTP/1.0\r\n"
                 "Host: " VB_NET_HOST "\r\n"
                 VB_NET_AUTH_HEADER
                 "Content-Type: audio/x-ima-adpcm\r\n"
                 "Content-Length: %u\r\n"
                 "X-VB-Version: 1\r\n"
                 "X-VB-Device-Id: " VB_NET_DEVICE_ID "\r\n"
                 "X-VB-Session-Id: " VB_NET_SESSION_ID "\r\n"
                 "X-VB-Seq: 2\r\n"
                 "X-VB-Codec: %s\r\n"
                 "X-VB-Profile: standard\r\n"
                 "X-VB-Sample-Rate: 16000\r\n"
                 "X-VB-Channels: 1\r\n"
                 "X-VB-Duration-Ms: %u\r\n"
                 "\r\n", VB_QTEST_ADPCM_BYTES, codec, VB_QTEST_ADPCM_DURATION_MS);
    if (n <= 0 || n >= (int)sizeof(net_req)) {
        printf("[qtest] net: request too long\n");
        return -1;
    }
    total = vb_net_exchange(net_req, n, (const char *)vb_qtest_adpcm, VB_QTEST_ADPCM_BYTES);
    return vb_net_expect(what, total, want, fragment);
}

static int vb_net_check_audio(void)
{
    if (vb_net_audio("ima_adpcm", 200, "\"type\":\"voice_result\"", "POST /v1/audio") != 0) {
        return -1;
    }
    printf("[qtest] net ok: POST /v1/audio -> 200 voice_result (%u bytes ADPCM, %u ms)\n",
           VB_QTEST_ADPCM_BYTES, VB_QTEST_ADPCM_DURATION_MS);
    /* the contract must also be enforced towards the device */
    if (vb_net_audio("pcm", 400, "\"error\":\"bad_audio_request\"", "POST /v1/audio, X-VB-Codec: pcm") != 0) {
        return -1;
    }
    printf("[qtest] net ok: X-VB-Codec: pcm rejected with 400 bad_audio_request\n");
    return 0;
}

int vb_qtest_net_run(void)
{
    struct netif *nif;
    const uint8_t *mac;
    int rc = -1;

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
    printf("[qtest] net: gateway %s:%u, device %s, session %s\n",
           VB_NET_SERVER_IP, (unsigned)VB_NET_SERVER_PORT, VB_NET_DEVICE_ID, VB_NET_SESSION_ID);

    if (vb_net_check_chat() == 0 && vb_net_check_audio() == 0) {
        rc = 0;
    }
    if (rc == 0 && vb_wific_irq_count() == 0) {
        printf("[qtest] net: no WIFIC IRQ seen\n");
        rc = -1;
    }
    printf("[qtest] net %s: %s:%u, irqs=%u\n", rc ? "FAILED" : "passed",
           VB_NET_SERVER_IP, (unsigned)VB_NET_SERVER_PORT, vb_wific_irq_count());
    return rc;
}
