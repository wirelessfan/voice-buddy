/* wifi_mock.c — host 侧 vb_wifi_ops v0.3.0 mock
 *
 * 只做两件事：记录调用/参数（供断言）与接受测试注入的「驱动异步事件」。
 * 不模拟任何重连/超时策略（那是 vb_wifi_sm 的职责）；默认所有操作立即返回注入的 rc（0 = VB_OK）。 */
#include "host_buddy.h"
#include <string.h>

static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t n;

    if (dst == NULL || cap == 0u) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    n = strlen(src);
    if (n >= cap) {
        n = cap - 1u;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int mock_wifi_init(void *ctx, void (*on_event)(void *ctx, vb_event_t ev, const void *data), void *event_ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL || on_event == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->wifi.init_calls++;
    h->wifi.on_event = on_event;
    h->wifi.event_ctx = event_ctx;
    if (!h->wifi.inited) {
        h->wifi.inited = true;
        h->wifi.state = VB_WIFI_IDLE;
    }
    return VB_OK;
}

static int mock_wifi_scan(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->wifi.scan_calls++;
    if (h->wifi.scan_rc != VB_OK) {
        return h->wifi.scan_rc;
    }
    if (h->wifi.state == VB_WIFI_SCANNING) {
        return VB_ERR_BUSY;
    }
    h->wifi.state = VB_WIFI_SCANNING;
    h->wifi.scan_done = false;
    return VB_OK;
}

static int mock_wifi_get_scan_result(void *ctx, vb_wifi_scan_ap_t *out, uint8_t cap, uint8_t *out_count)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;
    uint8_t n;
    uint8_t i;

    if (h == NULL || out_count == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (out == NULL && cap != 0u) {
        return VB_ERR_INVALID_ARG;
    }
    h->wifi.get_result_calls++;
    if (h->wifi.get_result_rc != VB_OK) {
        return h->wifi.get_result_rc;
    }
    if (!h->wifi.scan_done) {
        return VB_ERR_STATE;
    }
    if (out == NULL || cap == 0u) {
        *out_count = h->wifi.ap_count; /* 仅查询总数 */
        return VB_OK;
    }
    n = (h->wifi.ap_count < cap) ? h->wifi.ap_count : cap;
    for (i = 0u; i < n; i++) {
        const vb_host_wifi_ap_t *src = &h->wifi.aps[i];
        memset(&out[i], 0, sizeof(out[i]));
        memcpy(out[i].ssid, src->ssid, sizeof(out[i].ssid));
        out[i].ssid[VB_WIFI_SSID_MAX] = '\0';
        memcpy(out[i].bssid, src->bssid, sizeof(out[i].bssid));
        out[i].channel = src->channel;
        out[i].rssi = src->rssi;
        out[i].security = src->security;
    }
    *out_count = n;
    return VB_OK;
}

static int mock_wifi_connect(void *ctx, const vb_wifi_cfg_t *cfg)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL || cfg == NULL || cfg->ssid == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->wifi.connect_calls++;
    copy_str(h->wifi.last_ssid, sizeof(h->wifi.last_ssid), cfg->ssid);
    copy_str(h->wifi.last_pass, sizeof(h->wifi.last_pass), cfg->pass);
    h->wifi.last_connect_timeout_ms = cfg->connect_timeout_ms;
    h->wifi.last_auto_reconnect = cfg->auto_reconnect;
    if (h->wifi.connect_rc != VB_OK) {
        return h->wifi.connect_rc;
    }
    h->wifi.state = VB_WIFI_CONNECTING;
    return VB_OK;
}

static int mock_wifi_disconnect(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->wifi.disconnect_calls++;
    if (h->wifi.disconnect_rc != VB_OK) {
        return h->wifi.disconnect_rc;
    }
    if (h->wifi.state != VB_WIFI_AP_ACTIVE) {
        h->wifi.state = VB_WIFI_IDLE;
    }
    return VB_OK;
}

static int mock_wifi_start_ap(void *ctx, const vb_wifi_ap_cfg_t *cfg)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL || cfg == NULL || cfg->ssid == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->wifi.start_ap_calls++;
    copy_str(h->wifi.last_ap_ssid, sizeof(h->wifi.last_ap_ssid), cfg->ssid);
    if (h->wifi.start_ap_rc != VB_OK) {
        return h->wifi.start_ap_rc;
    }
    h->wifi.state = VB_WIFI_AP_ACTIVE;
    return VB_OK;
}

static int mock_wifi_stop_ap(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->wifi.stop_ap_calls++;
    if (h->wifi.stop_ap_rc != VB_OK) {
        return h->wifi.stop_ap_rc;
    }
    if (h->wifi.state == VB_WIFI_AP_ACTIVE) {
        h->wifi.state = VB_WIFI_IDLE;
    }
    return VB_OK;
}

static vb_wifi_state_t mock_wifi_get_state(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    return (h == NULL) ? VB_WIFI_IDLE : h->wifi.state;
}

const vb_wifi_ops_t vb_host_wifi_ops = {
    .init = mock_wifi_init,
    .scan = mock_wifi_scan,
    .get_scan_result = mock_wifi_get_scan_result,
    .connect = mock_wifi_connect,
    .disconnect = mock_wifi_disconnect,
    .start_ap = mock_wifi_start_ap,
    .stop_ap = mock_wifi_stop_ap,
    .get_state = mock_wifi_get_state
};

void vb_host_wifi_emit(vb_host_ctx_t *h, vb_event_t ev, const vb_wifi_event_info_t *info)
{
    if (h == NULL || h->wifi.on_event == NULL) {
        return;
    }
    h->wifi.on_event(h->wifi.event_ctx, ev, info);
}

void vb_host_wifi_emit_connected(vb_host_ctx_t *h)
{
    vb_wifi_event_info_t info;

    if (h == NULL) {
        return;
    }
    memset(&info, 0, sizeof(info));
    info.reason = VB_WIFI_REASON_NONE;
    h->wifi.state = VB_WIFI_CONNECTED;
    vb_host_wifi_emit(h, VB_EVENT_WIFI_CONNECTED, &info);
}

void vb_host_wifi_emit_disconnected(vb_host_ctx_t *h, vb_wifi_reason_t reason)
{
    vb_wifi_event_info_t info;

    if (h == NULL) {
        return;
    }
    memset(&info, 0, sizeof(info));
    info.reason = reason;
    h->wifi.state = VB_WIFI_DISCONNECTED;
    vb_host_wifi_emit(h, VB_EVENT_WIFI_DISCONNECTED, &info);
}

void vb_host_wifi_emit_scan_done(vb_host_ctx_t *h, vb_wifi_reason_t reason)
{
    vb_wifi_event_info_t info;

    if (h == NULL) {
        return;
    }
    memset(&info, 0, sizeof(info));
    info.reason = reason;
    if (reason == VB_WIFI_REASON_NONE) {
        info.scan_count = h->wifi.ap_count;
        h->wifi.scan_done = true;
    }
    h->wifi.state = VB_WIFI_IDLE;
    vb_host_wifi_emit(h, VB_EVENT_WIFI_SCAN_DONE, &info);
}
