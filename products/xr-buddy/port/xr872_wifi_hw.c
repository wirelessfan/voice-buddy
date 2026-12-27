/* API mapping: sdk/common/docs/wifi_port_mapping.md, XRadio wlan example.
 * Uses vendor headers/libraries by reference; no vendor implementation copied.
 */
#include "xr872_wifi_hw.h"
#include <string.h>
#include "common/framework/net_ctrl.h"
#include "kernel/os/os.h"

static void on_network(uint32_t event, uint32_t data, void *arg)
{
    vb_xr872_wifi_hw_t *h = arg;
    (void)data;
    switch (EVENT_SUBTYPE(event)) {
    case NET_CTRL_MSG_WLAN_CONNECTED:
        h->connecting = false;
        h->reason = VB_WIFI_REASON_NONE;
        break;
    case NET_CTRL_MSG_WLAN_SCAN_SUCCESS:
        h->scan_valid = true;
        h->scan_done = true;
        break;
    case NET_CTRL_MSG_WLAN_SCAN_FAILED:
        h->scan_valid = false;
        h->scan_done = true;
        break;
    case NET_CTRL_MSG_WLAN_4WAY_HANDSHAKE_FAILED:
        h->reason = VB_WIFI_REASON_AUTH_FAIL;
        break;
    case NET_CTRL_MSG_WLAN_CONNECT_FAILED:
        h->reason = VB_WIFI_REASON_NO_AP_FOUND;
        break;
    case NET_CTRL_MSG_CONNECTION_LOSS:
    case NET_CTRL_MSG_WLAN_DISCONNECTED:
    case NET_CTRL_MSG_NETWORK_DOWN:
        /* disable() during connect reconfiguration produces an old DOWN.
         * Explicit AUTH/CONNECT_FAILED events still fail the new attempt. */
        if (!h->connecting) h->reason = VB_WIFI_REASON_CONNECTION_LOST;
        break;
    default:
        break;
    }
}
static int init(void *ctx)
{
    vb_xr872_wifi_hw_t *h = ctx;
    observer_base *ob;
    if (h->initialized) return VB_OK;
    /* platform_init has already initialized TCP/IP and sys_ctrl. */
    if (net_switch_mode(WLAN_MODE_STA) != 0) return VB_ERR_IO;
    if (wlan_sta_set_autoconnect(0) != 0) return VB_ERR_IO;
    ob = sys_callback_observer_create(CTRL_MSG_TYPE_NETWORK,
                                     NET_CTRL_MSG_ALL, on_network, h);
    if (!ob) return VB_ERR_NO_MEM;
    if (sys_ctrl_attach(ob) != 0) {
        sys_callback_observer_destroy(ob);
        return VB_ERR_IO;
    }
    h->observer = ob;
    h->initialized = true;
    return VB_OK;
}
static int scan(void *ctx)
{
    vb_xr872_wifi_hw_t *h = ctx;
    h->scan_valid = false;
    h->scan_done = false;
    return wlan_sta_scan_once() == 0 ? VB_OK : VB_ERR_IO;
}
static int scan_result(void *ctx, vb_wifi_scan_ap_t *out, uint8_t cap,
                        uint8_t *count)
{
    vb_xr872_wifi_hw_t *h = ctx;
    /* Bounded stack storage; retrieve a prefix rather than heap-allocating all
     * nearby APs. Native level is dBm; native rssi uses half-dB units. */
    wlan_sta_ap_t native[8];
    wlan_sta_scan_results_t results;
    int total, i;
    if (!h->scan_valid) return VB_ERR_STATE;
    if (wlan_sta_get_scan_result_num(&total) != 0) return VB_ERR_IO;
    if (!out || !cap) {
        *count = (uint8_t)(total < 0 ? 0 : total > 255 ? 255 : total);
        return VB_OK;
    }
    memset(&results, 0, sizeof(results));
    results.ap = native;
    results.size = cap < 8 ? cap : 8;
    if (wlan_sta_scan_result(&results) != 0 || results.num < 0 ||
        results.num > results.size) return VB_ERR_IO;
    for (i = 0; i < results.num; ++i) {
        size_t n = native[i].ssid.ssid_len;
        if (n > VB_WIFI_SSID_MAX) n = VB_WIFI_SSID_MAX;
        memset(&out[i], 0, sizeof(out[i]));
        memcpy(out[i].ssid, native[i].ssid.ssid, n);
        memcpy(out[i].bssid, native[i].bssid, 6);
        out[i].channel = native[i].channel;
        out[i].rssi = (int8_t)(native[i].level < -128 ? -128 :
                               native[i].level > 0 ? 0 : native[i].level);
        out[i].security = native[i].wpa2_key_mgmt ? VB_WIFI_SEC_WPA2_PSK :
                          native[i].wpa_key_mgmt ? VB_WIFI_SEC_WPA_PSK :
                          native[i].wpa_flags ? VB_WIFI_SEC_OTHER : VB_WIFI_SEC_OPEN;
    }
    *count = (uint8_t)results.num;
    return VB_OK;
}
static int connect_ap(void *ctx, const char *ssid, const char *pass)
{
    vb_xr872_wifi_hw_t *h = ctx;
    h->reason = VB_WIFI_REASON_NONE;
    h->connecting = true;
    if (wlan_sta_disable() != 0 || wlan_sta_set_autoconnect(0) != 0 ||
        wlan_sta_set((uint8_t *)ssid, (uint8_t)strlen(ssid),
                     (uint8_t *)(pass ? pass : "")) != 0 ||
        wlan_sta_enable() != 0) return VB_ERR_IO;
    return VB_OK;
}
static int disconnect_ap(void *ctx)
{
    vb_xr872_wifi_hw_t *h = ctx;
    h->connecting = false;
    h->reason = VB_WIFI_REASON_NONE;
    return wlan_sta_disable() == 0 ? VB_OK : VB_ERR_IO;
}
static int poll_link(void *ctx, vb_xr872_link_status_t *s)
{
    vb_xr872_wifi_hw_t *h = ctx;
    wlan_sta_states_t state = WLAN_STA_STATE_DISCONNECTED;
    if (wlan_sta_state(&state) != 0) return VB_ERR_IO;
    s->associated = state == WLAN_STA_STATE_CONNECTED;
    s->ipv4_ready = s->associated && g_wlan_netif && NET_IS_IP4_VALID(g_wlan_netif);
    /* sys_ctrl and this task share these latches on a single-core CPU. */
    OS_ThreadSuspendScheduler();
    s->scan_done = h->scan_done;
    s->reason = h->reason;
    if (h->scan_done && !h->scan_valid) s->scan_reason = VB_WIFI_REASON_OTHER;
    h->scan_done = false;
    h->reason = VB_WIFI_REASON_NONE;
    OS_ThreadResumeScheduler();
    return VB_OK;
}
const vb_xr872_wlan_ops_t *vb_xr872_wifi_hw_backend(void)
{
    static const vb_xr872_wlan_ops_t ops = {
        init, scan, scan_result, connect_ap, disconnect_ap, poll_link
    };
    return &ops;
}
