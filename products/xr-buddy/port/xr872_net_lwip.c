/* Real DNS/TCP on the SDK lwIP stack, common to RF and virtual Ethernet. */
#define _WINSOCKAPI_ 1
#define _SYS_TYPES_FD_SET 1
#include "lwip/sockets.h"
#include "lwip/err.h"
#include "lwip/dns.h"
#include "lwip/tcpip.h"
#include "lwip/inet.h"
#include "xr872_net_lwip.h"
#include <errno.h>
#include <string.h>

static uint32_t now(void)
{
    return (uint32_t)((uint64_t)OS_GetTicks() * 1000u / OS_TickRateHz);
}
static uint32_t remaining(uint32_t start, uint32_t timeout)
{
    uint32_t elapsed = now() - start;
    return elapsed >= timeout ? 0 : timeout - elapsed;
}
static int transient(void)
{
    return errno == EWOULDBLOCK || errno == EAGAIN ||
           errno == EINPROGRESS || errno == EINTR;
}
static int wait_fd(int fd, bool writing, uint32_t ms)
{
    fd_set set;
    struct timeval tv;
    int rc;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    tv.tv_sec = (long)(ms / 1000u);
    tv.tv_usec = (long)(ms % 1000u) * 1000;
    rc = select(fd + 1, writing ? NULL : &set, writing ? &set : NULL, NULL, &tv);
    return rc > 0 ? VB_OK : rc == 0 ? VB_ERR_TIMEOUT : VB_ERR_IO;
}
static void dns_done(const char *name, ip_addr_t *ip, void *arg)
{
    vb_xr872_net_t *c = arg;
    (void)name;
    OS_ThreadSuspendScheduler();
    c->dns_ok = ip != NULL;
    if (ip) c->dns_addr = ip->addr;
    if (c->dns_abandoned) c->dns_pending = false;
    else OS_SemaphoreRelease(&c->dns_sem);
    OS_ThreadResumeScheduler();
}
static void dns_start(void *arg)
{
    vb_xr872_net_t *c = arg;
    ip_addr_t addr;
    err_t rc = dns_gethostbyname(c->dns_host, &addr, dns_done, c);
    if (rc != ERR_INPROGRESS) dns_done(c->dns_host, rc == ERR_OK ? &addr : NULL, c);
}
static int resolve(void *ctx, const char *host, char *out, uint16_t cap,
                     uint32_t ms)
{
    vb_xr872_net_t *c = ctx;
    ip_addr_t addr;
    int ok;
    if (!c->initialized) return VB_ERR_NOT_READY;
    if (!host || !out || cap < 16 || !ms || strlen(host) >= sizeof(c->dns_host))
        return VB_ERR_INVALID_ARG;
    if (ipaddr_aton(host, &addr)) {
        return ipaddr_ntoa_r(&addr, out, cap) ? VB_OK : VB_ERR_IO;
    }
    /* A timed-out asynchronous lookup owns the slot until its callback retires;
     * never reuse caller stack memory or destroy a still-referenced semaphore. */
    OS_ThreadSuspendScheduler();
    if (c->dns_pending) {
        OS_ThreadResumeScheduler();
        return VB_ERR_BUSY;
    }
    c->dns_pending = true;
    c->dns_abandoned = false;
    c->dns_ok = false;
    OS_ThreadResumeScheduler();
    while (OS_SemaphoreWait(&c->dns_sem, 0) == OS_OK) { }
    strcpy(c->dns_host, host);
    if (tcpip_callback(dns_start, c) != ERR_OK) {
        c->dns_pending = false;
        return VB_ERR_IO;
    }
    ok = OS_SemaphoreWait(&c->dns_sem, ms) == OS_OK;
    OS_ThreadSuspendScheduler();
    if (!ok) {
        /* A completion may have arrived just after the wait timed out. */
        if (OS_SemaphoreWait(&c->dns_sem, 0) == OS_OK) ok = 1;
        else c->dns_abandoned = true;
    }
    if (ok) c->dns_pending = false;
    addr.addr = c->dns_addr;
    OS_ThreadResumeScheduler();
    if (!ok) return VB_ERR_TIMEOUT;
    if (!c->dns_ok) return VB_ERR_IO;
    return ipaddr_ntoa_r(&addr, out, cap) ? VB_OK : VB_ERR_IO;
}
static int tcp_connect_port(void *ctx, const char *host, uint16_t port,
                             uint32_t ms, vb_net_conn_t **out)
{
    vb_xr872_net_t *c = ctx;
    struct sockaddr_in addr;
    char ip[16];
    uint32_t start = now();
    int i, fd, rc, err = 0;
    socklen_t size = sizeof(err);
    if (!out || !port) return VB_ERR_INVALID_ARG;
    *out = NULL;
    rc = resolve(ctx, host, ip, sizeof(ip), ms);
    if (rc != VB_OK) return rc;
    OS_ThreadSuspendScheduler();
    for (i = 0; i < VB_XR872_TCP_SLOTS && c->conn[i].used; ++i) { }
    if (i < VB_XR872_TCP_SLOTS) {
        c->conn[i].used = true;
        c->conn[i].fd = -1;
    }
    OS_ThreadResumeScheduler();
    if (i == VB_XR872_TCP_SLOTS) return VB_ERR_BUSY;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { c->conn[i].used = false; return VB_ERR_IO; }
    if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
        close(fd);
        c->conn[i].used = false;
        return VB_ERR_IO;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = ipaddr_addr(ip);
    rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc != 0) {
        if (!transient()) { close(fd); c->conn[i].used = false; return VB_ERR_IO; }
        rc = wait_fd(fd, true, remaining(start, ms));
        if (rc != VB_OK) { close(fd); c->conn[i].used = false; return rc; }
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &size) != 0 || err) {
            close(fd);
            c->conn[i].used = false;
            return VB_ERR_IO;
        }
    }
    c->conn[i].fd = fd;
    c->conn[i].timeout_ms = ms;
    *out = &c->conn[i];
    return VB_OK;
}
static int send_all(void *ctx, vb_net_conn_t *conn, const void *data, uint16_t len)
{
    const uint8_t *p = data;
    uint32_t start = now();
    uint16_t sent = 0;
    int n, rc;
    (void)ctx;
    if (!conn || !conn->used || (!data && len)) return VB_ERR_INVALID_ARG;
    while (sent < len) {
        rc = wait_fd(conn->fd, true, remaining(start, conn->timeout_ms));
        if (rc != VB_OK) return rc;
        n = send(conn->fd, p + sent, len - sent, 0);
        if (n > 0) sent = (uint16_t)(sent + n);
        else if (n == 0 || !transient()) return VB_ERR_IO;
        if (sent < len && !remaining(start, conn->timeout_ms)) return VB_ERR_TIMEOUT;
    }
    return VB_OK;
}
static int recv_some(void *ctx, vb_net_conn_t *conn, void *data,
                       uint16_t cap, uint32_t ms)
{
    uint32_t start = now();
    int rc, n;
    (void)ctx;
    if (!conn || !conn->used || !data || !cap) return VB_ERR_INVALID_ARG;
    do {
        rc = wait_fd(conn->fd, false, remaining(start, ms));
        if (rc != VB_OK) return rc;
        n = recv(conn->fd, data, cap, 0);
        if (n >= 0) return n; /* zero is orderly peer EOF */
        if (!transient()) return VB_ERR_IO;
    } while (remaining(start, ms));
    return VB_ERR_TIMEOUT;
}
static void close_conn(void *ctx, vb_net_conn_t *conn)
{
    (void)ctx;
    if (conn && conn->used) { close(conn->fd); conn->used = false; }
}
int vb_xr872_net_init(vb_xr872_net_t *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    if (OS_SemaphoreCreate(&ctx->dns_sem, 0, 1) != OS_OK) return VB_ERR_NO_MEM;
    ctx->initialized = true;
    return VB_OK;
}
const vb_net_ops_t *vb_xr872_net_ops(void)
{
    static const vb_net_ops_t ops = {
        resolve, tcp_connect_port, send_all, recv_some, close_conn
    };
    return &ops;
}
