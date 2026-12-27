#include "xr872_wifi_qemu.h"
#include "qemu/wific.h"
#include <string.h>

static int init(void *ctx)
{
    (void)ctx;
    return vb_wific_init() == 0 ? VB_OK : VB_ERR_IO;
}
static int scan(void *ctx)
{
    vb_xr872_wifi_qemu_t *q = ctx;
    if (vb_wific_cmd_scan() != 0) return VB_ERR_IO;
    q->scan_valid = true;
    q->scan_done = true;
    return VB_OK;
}
static int result(void *ctx, vb_wifi_scan_ap_t *out, uint8_t cap, uint8_t *count)
{
    vb_xr872_wifi_qemu_t *q = ctx;
    if (!q->scan_valid) return VB_ERR_STATE;
    *count = vb_wific_link_up() ? 1 : 0;
    if (*count && out && cap) {
        memset(out, 0, sizeof(*out));
        strcpy(out->ssid, VB_XR872_QEMU_SSID);
        memcpy(out->bssid, vb_wific_mac(), 6);
        out->channel = 1;
        out->rssi = -30;
        out->security = VB_WIFI_SEC_OPEN;
    }
    return VB_OK;
}
static int connect_ap(void *ctx, const char *ssid, const char *pass)
{
    (void)ctx;
    if (strcmp(ssid, VB_XR872_QEMU_SSID) != 0) return VB_ERR_INVALID_ARG;
    if (pass && pass[0]) return VB_ERR_NOT_SUPPORTED;
    if (!vb_wific_link_up()) return VB_ERR_NOT_READY;
    return vb_wific_cmd_connect() == 0 ? VB_OK : VB_ERR_IO;
}
static int disconnect_ap(void *ctx)
{
    (void)ctx;
    return vb_wific_cmd_disconnect() == 0 ? VB_OK : VB_ERR_IO;
}
static int poll_link(void *ctx, vb_xr872_link_status_t *s)
{
    vb_xr872_wifi_qemu_t *q = ctx;
    s->associated = vb_wific_link_up() && vb_wific_connected();
    s->ipv4_ready = vb_wific_ipv4_ready();
    s->scan_done = q->scan_done;
    q->scan_done = false;
    return VB_OK;
}
const vb_xr872_wlan_ops_t *vb_xr872_wifi_qemu_backend(void)
{
    static const vb_xr872_wlan_ops_t ops = {
        init, scan, result, connect_ap, disconnect_ap, poll_link
    };
    return &ops;
}
