#include "xr872_wifi.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct fixture {
    vb_xr872_link_status_t status;
    int inits, connects, scans, events[VB_EVENT_CLOUD_MESSAGE + 1];
    int connect_rc;
    vb_wifi_event_info_t last;
} fixture_t;
static int init(void *ctx) { ((fixture_t *)ctx)->inits++; return VB_OK; }
static int scan(void *ctx) { ((fixture_t *)ctx)->scans++; return VB_OK; }
static int result(void *ctx, vb_wifi_scan_ap_t *out, uint8_t cap, uint8_t *count)
{
    (void)ctx; (void)out; (void)cap; *count = 2; return VB_OK;
}
static int connect_ap(void *ctx, const char *ssid, const char *pass)
{
    fixture_t *f = ctx;
    assert(strcmp(ssid, "test") == 0);
    assert(pass == NULL);
    f->connects++;
    return f->connect_rc;
}
static int disconnect_ap(void *ctx)
{
    ((fixture_t *)ctx)->status.associated = false;
    return VB_OK;
}
static int poll_link(void *ctx, vb_xr872_link_status_t *s)
{
    fixture_t *f = ctx;
    *s = f->status;
    f->status.scan_done = false;
    f->status.reason = VB_WIFI_REASON_NONE;
    return VB_OK;
}
static void event(void *ctx, vb_event_t ev, const void *info)
{
    fixture_t *f = ctx;
    f->events[ev]++;
    f->last = *(const vb_wifi_event_info_t *)info;
}
int main(void)
{
    const vb_xr872_wlan_ops_t backend = {
        init, scan, result, connect_ap, disconnect_ap, poll_link
    };
    const vb_wifi_ops_t *ops = vb_xr872_wifi_ops();
    vb_wifi_cfg_t cfg = {0};
    vb_xr872_wifi_t w;
    fixture_t f = {0};
    cfg.ssid = "test";
    assert(vb_xr872_wifi_setup(&w, &backend, &f) == VB_OK);
    assert(ops->connect(&w, &cfg) == VB_ERR_NOT_READY);
    /* Bootstrap with no callback, then bind the application after register. */
    assert(ops->init(&w, NULL, NULL) == VB_OK);
    assert(ops->init(&w, event, &f) == VB_OK && f.inits == 1);
    assert(ops->scan(&w) == VB_OK && ops->scan(&w) == VB_ERR_BUSY);
    f.status.scan_done = true;
    assert(vb_xr872_wifi_poll(&w) == VB_OK);
    assert(f.events[VB_EVENT_WIFI_SCAN_DONE] == 1 && f.last.scan_count == 2);
    assert(vb_xr872_wifi_poll(&w) == VB_OK && f.events[VB_EVENT_WIFI_SCAN_DONE] == 1);
    assert(ops->connect(&w, &cfg) == VB_OK);
    f.status.associated = true;
    assert(vb_xr872_wifi_poll(&w) == VB_OK && f.events[VB_EVENT_WIFI_CONNECTED] == 0);
    f.status.ipv4_ready = true;
    assert(vb_xr872_wifi_poll(&w) == VB_OK && f.events[VB_EVENT_WIFI_CONNECTED] == 1);
    assert(vb_xr872_wifi_poll(&w) == VB_OK && f.events[VB_EVENT_WIFI_CONNECTED] == 1);
    /* Scan failure is independent from an established IP link. */
    assert(ops->scan(&w) == VB_OK);
    f.status.scan_done = true;
    f.status.scan_reason = VB_WIFI_REASON_OTHER;
    assert(vb_xr872_wifi_poll(&w) == VB_OK && ops->get_state(&w) == VB_WIFI_CONNECTED);
    /* Carrier loss with a stale IP is still a disconnect, exactly once. */
    f.status.associated = false;
    assert(vb_xr872_wifi_poll(&w) == VB_OK && f.events[VB_EVENT_WIFI_DISCONNECTED] == 1);
    assert(vb_xr872_wifi_poll(&w) == VB_OK && f.events[VB_EVENT_WIFI_DISCONNECTED] == 1);
    f.status.associated = true;
    assert(vb_xr872_wifi_poll(&w) == VB_OK && f.events[VB_EVENT_WIFI_CONNECTED] == 1);
    /* No hidden reconnect: only an explicit policy request starts a new round. */
    assert(f.connects == 1);
    assert(ops->connect(&w, &cfg) == VB_OK);
    assert(vb_xr872_wifi_poll(&w) == VB_OK && f.events[VB_EVENT_WIFI_CONNECTED] == 2);
    assert(ops->disconnect(&w) == VB_OK);
    assert(vb_xr872_wifi_poll(&w) == VB_OK && f.events[VB_EVENT_WIFI_DISCONNECTED] == 1);
    f.status.ipv4_ready = false;
    assert(ops->connect(&w, &cfg) == VB_OK);
    f.status.reason = VB_WIFI_REASON_AUTH_FAIL;
    assert(vb_xr872_wifi_poll(&w) == VB_OK && f.last.reason == VB_WIFI_REASON_AUTH_FAIL);
    puts("PASS: shared XR872 WiFi port (L2/L3, scan, disconnect, callback ownership, explicit reconnect)");
    return 0;
}
