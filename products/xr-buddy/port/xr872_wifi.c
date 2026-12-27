#include "xr872_wifi.h"
#include <string.h>

static void emit(vb_xr872_wifi_t *w, vb_event_t ev, vb_wifi_reason_t reason,
                  uint8_t count)
{
    vb_wifi_event_info_t info = {0};
    info.reason = reason;
    info.scan_count = count;
    if (w->event) w->event(w->event_ctx, ev, &info);
}

int vb_xr872_wifi_setup(vb_xr872_wifi_t *w,
                        const vb_xr872_wlan_ops_t *ops, void *ctx)
{
    if (!w || !ops || !ops->init || !ops->scan || !ops->connect ||
        !ops->disconnect || !ops->poll) return VB_ERR_INVALID_ARG;
    memset(w, 0, sizeof(*w));
    w->backend = ops;
    w->backend_ctx = ctx;
    return VB_OK;
}

static int init(void *ctx, void (*cb)(void *, vb_event_t, const void *), void *arg)
{
    vb_xr872_wifi_t *w = ctx;
    int rc;
    if (w->initialized) {
        /* Early network bring-up may precede application callback binding. */
        if (cb && !w->event) { w->event = cb; w->event_ctx = arg; }
        return VB_OK;
    }
    rc = w->backend->init(w->backend_ctx);
    if (rc != VB_OK) return rc;
    w->event = cb;
    w->event_ctx = arg;
    w->initialized = true;
    return VB_OK;
}

static int scan(void *ctx)
{
    vb_xr872_wifi_t *w = ctx;
    int rc;
    if (!w->initialized) return VB_ERR_NOT_READY;
    if (w->scanning) return VB_ERR_BUSY;
    rc = w->backend->scan(w->backend_ctx);
    if (rc == VB_OK) {
        w->scanning = true;
        if (w->state != VB_WIFI_CONNECTED) w->state = VB_WIFI_SCANNING;
    }
    return rc;
}

static int scan_result(void *ctx, vb_wifi_scan_ap_t *out, uint8_t cap,
                        uint8_t *count)
{
    vb_xr872_wifi_t *w = ctx;
    if (!count) return VB_ERR_INVALID_ARG;
    if (!w->initialized) return VB_ERR_NOT_READY;
    if (w->scanning) return VB_ERR_BUSY;
    if (!w->backend->scan_result) return VB_ERR_NOT_SUPPORTED;
    return w->backend->scan_result(w->backend_ctx, out, cap, count);
}

static int connect_ap(void *ctx, const vb_wifi_cfg_t *cfg)
{
    vb_xr872_wifi_t *w = ctx;
    int rc;
    if (!w->initialized) return VB_ERR_NOT_READY;
    if (!cfg || !cfg->ssid || !cfg->ssid[0] ||
        strlen(cfg->ssid) > VB_WIFI_SSID_MAX ||
        (cfg->pass && strlen(cfg->pass) > VB_WIFI_PASS_MAX))
        return VB_ERR_INVALID_ARG;
    rc = w->backend->connect(w->backend_ctx, cfg->ssid, cfg->pass);
    if (rc == VB_OK) {
        w->connecting = true;
        w->state = VB_WIFI_CONNECTING;
    }
    return rc;
}

static int disconnect_ap(void *ctx)
{
    vb_xr872_wifi_t *w = ctx;
    int rc;
    if (!w->initialized) return VB_ERR_NOT_READY;
    rc = w->backend->disconnect(w->backend_ctx);
    if (rc != VB_OK) return rc;
    /* The policy state machine handles its own USER_DISCONNECT event. */
    w->connecting = false;
    w->associated = false;
    w->scanning = false;
    w->state = VB_WIFI_DISCONNECTED;
    return VB_OK;
}

static vb_wifi_state_t get_state(void *ctx)
{
    return ((vb_xr872_wifi_t *)ctx)->state;
}

int vb_xr872_wifi_poll(vb_xr872_wifi_t *w)
{
    vb_xr872_link_status_t s = {0};
    uint8_t count = 0;
    bool was_online;
    int rc;
    if (!w || !w->initialized) return VB_ERR_NOT_READY;
    rc = w->backend->poll(w->backend_ctx, &s);
    if (rc != VB_OK) return rc;
    was_online = w->state == VB_WIFI_CONNECTED;
    if (s.scan_done && w->scanning) {
        w->scanning = false;
        if (w->state == VB_WIFI_SCANNING) w->state = VB_WIFI_IDLE;
        if (s.scan_reason == VB_WIFI_REASON_NONE && w->backend->scan_result)
            w->backend->scan_result(w->backend_ctx, NULL, 0, &count);
        emit(w, VB_EVENT_WIFI_SCAN_DONE, s.scan_reason, count);
    }
    if (s.associated && s.ipv4_ready && w->connecting) {
        w->state = VB_WIFI_CONNECTED;
        w->connecting = false;
        emit(w, VB_EVENT_WIFI_CONNECTED, VB_WIFI_REASON_NONE, 0);
    } else if ((was_online && (!s.associated || !s.ipv4_ready)) ||
               (w->connecting &&
                (s.reason != VB_WIFI_REASON_NONE ||
                 (w->associated && !s.associated)))) {
        w->state = VB_WIFI_DISCONNECTED;
        w->connecting = false;
        emit(w, VB_EVENT_WIFI_DISCONNECTED,
             s.reason == VB_WIFI_REASON_NONE ?
             VB_WIFI_REASON_CONNECTION_LOST : s.reason, 0);
    }
    w->associated = s.associated;
    return VB_OK;
}

const vb_wifi_ops_t *vb_xr872_wifi_ops(void)
{
    static const vb_wifi_ops_t ops = {
        .init = init, .scan = scan, .get_scan_result = scan_result,
        .connect = connect_ap, .disconnect = disconnect_ap,
        .get_state = get_state
    };
    /* Immutable function table, no per-device global state. */
    return &ops;
}
