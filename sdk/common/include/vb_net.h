/* vb_net.h — lwIP 之上的基础网络抽象（XR872 / BK7258 均基于 lwIP，公共度最高） */
#ifndef VB_NET_H
#define VB_NET_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 轻量句柄语义由实现端定义；sdk 只传递不解释。连接关闭与资源释放归实现端负责。 */
typedef struct vb_net_conn vb_net_conn_t;

typedef struct vb_net_ops {
    /* DNS 解析：out 由调用方提供，out_cap 为字节数；成功返回 VB_OK。 */
    int (*dns_resolve)(void *ctx, const char *host, char *out, uint16_t out_cap, uint32_t timeout_ms);

    /* TCP 连接：connect 成功后由调用方持有返回的 conn，直到 close。 */
    int (*tcp_connect)(void *ctx, const char *host, uint16_t port,
                       uint32_t timeout_ms, vb_net_conn_t **out_conn);
    /* Send all len bytes within the connection's configured I/O timeout.
     * Returns VB_OK or a negative vb_status_t, never a partial byte count.
     * On failure callers must close: an unspecified prefix may be on the wire.
     */
    int (*tcp_send)(void *ctx, vb_net_conn_t *conn, const void *data, uint16_t len);
    /* recv 返回实际字节数或负值 vb_status_t；无数据且 timeout_ms>0 时等待。 */
    int (*tcp_recv)(void *ctx, vb_net_conn_t *conn, void *buf, uint16_t cap, uint32_t timeout_ms);
    void (*tcp_close)(void *ctx, vb_net_conn_t *conn);
} vb_net_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_NET_H */
