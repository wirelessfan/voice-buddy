#ifndef VB_XR872_NET_LWIP_H
#define VB_XR872_NET_LWIP_H
#include "vb_net.h"
#include "kernel/os/os.h"

#define VB_XR872_TCP_SLOTS 4
/* Serialized network-worker use. init once after TCP/IP starts. Context lives
 * for the firmware lifetime, including any DNS callback after a timeout.
 * No RF/QEMU branches: both backends share this exact lwIP socket adapter.
 */
struct vb_net_conn {
    int fd;
    uint32_t timeout_ms;
    bool used;
};
typedef struct vb_xr872_net {
    struct vb_net_conn conn[VB_XR872_TCP_SLOTS];
    OS_Semaphore_t dns_sem;
    char dns_host[254];
    uint32_t dns_addr;
    bool dns_pending;
    bool dns_abandoned;
    bool dns_ok;
    bool initialized;
} vb_xr872_net_t;
int vb_xr872_net_init(vb_xr872_net_t *ctx);
const vb_net_ops_t *vb_xr872_net_ops(void);
#endif
