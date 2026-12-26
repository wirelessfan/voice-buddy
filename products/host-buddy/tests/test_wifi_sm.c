/* test_wifi_sm.c — host-buddy M2：vb_wifi_sm 契约与状态机回归
 *
 * 覆盖：初始化校验与默认值、扫描（成功/截断/仅查总数/错误注入/超时/孤立事件）、
 *       连接（参数校验/成功/重复事件/幂等/换目标）、掉线退避与指数增长封顶、
 *       连接超时与取消尝试、同步 connect 失败、手动断开（在线与连接中）、AP 配网模式、
 *       抖动范围与多样性。全程单线程 + 虚拟时钟（osal_mock），不依赖任何硬件。 */
#include "host_buddy.h"
#include "vb_wifi_sm.h"
#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            return 1;                                                            \
        }                                                                        \
    } while (0)

#define MAX_EVENTS 128

typedef struct evlog {
    vb_event_t ev[MAX_EVENTS];
    vb_wifi_event_info_t info[MAX_EVENTS];
    uint32_t n;
} evlog_t;

static void on_sm_event(void *ctx, vb_event_t ev, const vb_wifi_event_info_t *info)
{
    evlog_t *log = (evlog_t *)ctx;

    if (log->n >= MAX_EVENTS) {
        return;
    }
    log->ev[log->n] = ev;
    if (info != NULL) {
        log->info[log->n] = *info;
    } else {
        memset(&log->info[log->n], 0, sizeof(log->info[log->n]));
    }
    log->n++;
}

static vb_wifi_sm_cfg_t make_cfg(vb_host_ctx_t *h, evlog_t *log)
{
    vb_wifi_sm_cfg_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.ops = &vb_host_wifi_ops;
    cfg.ops_ctx = h;
    cfg.osal = &vb_host_osal_ops;
    cfg.osal_ctx = h;
    cfg.on_event = on_sm_event;
    cfg.cb_ctx = log;
    cfg.connect_timeout_ms = 3000;
    cfg.scan_timeout_ms = 2000;
    cfg.backoff_min_ms = 1000;
    cfg.backoff_max_ms = 8000;
    cfg.backoff_jitter_pct = 0;
    cfg.rng_seed = 12345;
    return cfg;
}

int main(void)
{
    static vb_host_ctx_t h;
    static vb_wifi_sm_t sm;
    static vb_wifi_sm_t sm_def;
    static evlog_t log;
    vb_wifi_sm_cfg_t cfg;
    vb_wifi_scan_ap_t aps[4];
    vb_wifi_ap_cfg_t apcfg;
    uint8_t count = 0;
    uint32_t ign;
    char long_ssid[40];
    char long_pass[80];

    memset(&log, 0, sizeof(log));
    memset(&cfg, 0, sizeof(cfg));
    vb_host_ctx_init(&h);
    cfg = make_cfg(&h, &log);

    /* ---------- A. 初始化校验与默认值 ---------- */
    CHECK(vb_wifi_sm_init(NULL, &cfg) == VB_ERR_INVALID_ARG);
    CHECK(vb_wifi_sm_init(&sm, NULL) == VB_ERR_INVALID_ARG);
    {
        vb_wifi_sm_cfg_t bad;

        bad = cfg;
        bad.ops = NULL;
        CHECK(vb_wifi_sm_init(&sm, &bad) == VB_ERR_INVALID_ARG);
        bad = cfg;
        bad.osal = NULL;
        CHECK(vb_wifi_sm_init(&sm, &bad) == VB_ERR_INVALID_ARG);
        bad = cfg;
        bad.backoff_jitter_pct = 51u;
        CHECK(vb_wifi_sm_init(&sm, &bad) == VB_ERR_INVALID_ARG);
        bad = cfg;
        bad.backoff_min_ms = 2000u;
        bad.backoff_max_ms = 1000u;
        CHECK(vb_wifi_sm_init(&sm, &bad) == VB_ERR_INVALID_ARG);
    }
    {
        vb_wifi_sm_cfg_t def = cfg;

        def.connect_timeout_ms = 0u;
        def.scan_timeout_ms = 0u;
        def.backoff_min_ms = 0u;
        def.backoff_max_ms = 0u;
        def.on_event = NULL;
        def.cb_ctx = NULL;
        def.rng_seed = 0u;
        CHECK(vb_wifi_sm_init(&sm_def, &def) == VB_OK);
        CHECK(sm_def.connect_timeout_ms == VB_WIFI_SM_DEFAULT_CONNECT_TIMEOUT_MS);
        CHECK(sm_def.scan_timeout_ms == VB_WIFI_SM_DEFAULT_SCAN_TIMEOUT_MS);
        CHECK(sm_def.backoff_min_ms == VB_WIFI_SM_DEFAULT_BACKOFF_MIN_MS);
        CHECK(sm_def.backoff_max_ms == VB_WIFI_SM_DEFAULT_BACKOFF_MAX_MS);
        CHECK(vb_wifi_sm_state(&sm_def) == VB_WIFI_SM_IDLE);
    }
    CHECK(vb_wifi_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE);
    CHECK(vb_wifi_sm_state(NULL) == VB_WIFI_SM_IDLE);
    CHECK(h.wifi.inited && h.wifi.on_event != NULL);
    CHECK(log.n == 0u);

    /* ---------- B. 扫描：成功、截断读取、仅查总数、错误与超时 ---------- */
    CHECK(vb_wifi_sm_get_scan_result(&sm, aps, 4, &count) == VB_ERR_STATE); /* 无扫描结果 */
    CHECK(vb_wifi_sm_get_scan_result(&sm, aps, 4, NULL) == VB_ERR_INVALID_ARG);
    CHECK(vb_wifi_sm_get_scan_result(&sm, NULL, 2, &count) == VB_ERR_INVALID_ARG);

    memset(&h.wifi.aps, 0, sizeof(h.wifi.aps));
    strcpy(h.wifi.aps[0].ssid, "HomeAP");
    h.wifi.aps[0].bssid[0] = 0xAAu;
    h.wifi.aps[0].channel = 6u;
    h.wifi.aps[0].rssi = -45;
    h.wifi.aps[0].security = VB_WIFI_SEC_WPA2_PSK;
    strcpy(h.wifi.aps[1].ssid, "Guest");
    h.wifi.aps[1].channel = 11u;
    h.wifi.aps[1].rssi = -70;
    h.wifi.aps[1].security = VB_WIFI_SEC_OPEN;
    h.wifi.ap_count = 2u;

    CHECK(vb_wifi_sm_scan(&sm) == VB_OK);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_SCANNING);
    CHECK(h.wifi.scan_calls == 1u && h.wifi.state == VB_WIFI_SCANNING);
    CHECK(vb_wifi_sm_scan(&sm) == VB_ERR_BUSY);
    CHECK(vb_wifi_sm_connect(&sm, "HomeAP", "secret", true) == VB_ERR_BUSY); /* 扫描中拒绝连接 */
    CHECK(vb_wifi_sm_get_scan_result(&sm, aps, 4, &count) == VB_ERR_BUSY);
    CHECK(log.n == 0u);

    vb_host_wifi_emit_scan_done(&h, VB_WIFI_REASON_NONE);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE);
    CHECK(log.n == 1u && log.ev[0] == VB_EVENT_WIFI_SCAN_DONE);
    CHECK(log.info[0].reason == VB_WIFI_REASON_NONE && log.info[0].scan_count == 2u);
    CHECK(sm.stats.scan_requests == 1u && sm.stats.scan_done_events == 1u);

    count = 0u;
    memset(aps, 0, sizeof(aps));
    CHECK(vb_wifi_sm_get_scan_result(&sm, aps, 1, &count) == VB_OK); /* cap 截断 */
    CHECK(count == 1u && strcmp(aps[0].ssid, "HomeAP") == 0 && aps[0].channel == 6u &&
          aps[0].rssi == -45 && aps[0].security == VB_WIFI_SEC_WPA2_PSK && aps[0].bssid[0] == 0xAAu);
    count = 0u;
    CHECK(vb_wifi_sm_get_scan_result(&sm, aps, 4, &count) == VB_OK);
    CHECK(count == 2u && strcmp(aps[1].ssid, "Guest") == 0 && aps[1].security == VB_WIFI_SEC_OPEN);
    count = 0u;
    CHECK(vb_wifi_sm_get_scan_result(&sm, NULL, 0, &count) == VB_OK); /* 仅查总数 */
    CHECK(count == 2u);

    ign = sm.stats.events_ignored;
    vb_host_wifi_emit_scan_done(&h, VB_WIFI_REASON_NONE); /* 孤立事件：IDLE 下忽略 */
    CHECK(sm.stats.events_ignored == ign + 1u && log.n == 1u);

    /* ops->scan 同步失败：返回错误, 状态回 IDLE, 不发事件 */
    h.wifi.scan_rc = VB_ERR_IO;
    CHECK(vb_wifi_sm_scan(&sm) == VB_ERR_IO);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE);
    CHECK(sm.stats.scan_requests == 1u);
    h.wifi.scan_rc = VB_OK;
    h.wifi.scan_done = false;

    /* 扫描超时（2000 ms） */
    CHECK(vb_wifi_sm_scan(&sm) == VB_OK);
    CHECK(sm.stats.scan_requests == 2u);
    {
        uint32_t i;

        for (i = 0u; i < 19u; i++) {
            vb_host_osal_advance(&h, 100u);
        }
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_SCANNING); /* 1900 ms 未超时 */
        CHECK(log.n == 1u);
        vb_host_osal_advance(&h, 100u); /* 2000 ms 超时 */
    }
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE);
    CHECK(sm.stats.scan_timeouts == 1u);
    CHECK(log.n == 2u && log.ev[1] == VB_EVENT_WIFI_SCAN_DONE);
    CHECK(log.info[1].reason == VB_WIFI_REASON_TIMEOUT && log.info[1].scan_count == 0u);
    ign = sm.stats.events_ignored;
    vb_host_wifi_emit_scan_done(&h, VB_WIFI_REASON_NONE); /* 超时后迟到的 SCAN_DONE 被忽略 */
    CHECK(sm.stats.events_ignored == ign + 1u && log.n == 2u);
    h.wifi.scan_done = false;
    h.wifi.state = VB_WIFI_IDLE;

    /* ---------- C. 连接：参数校验、成功、重复事件、幂等、换目标 ---------- */
    memset(long_ssid, 'a', sizeof(long_ssid));
    long_ssid[33] = '\0'; /* 33 字符 > 32 */
    memset(long_pass, 'p', sizeof(long_pass));
    long_pass[65] = '\0'; /* 65 字符 > 64 */
    CHECK(vb_wifi_sm_connect(&sm, NULL, "x", true) == VB_ERR_INVALID_ARG);
    CHECK(vb_wifi_sm_connect(&sm, "", "x", true) == VB_ERR_INVALID_ARG);
    CHECK(vb_wifi_sm_connect(&sm, long_ssid, "x", true) == VB_ERR_INVALID_ARG);
    CHECK(vb_wifi_sm_connect(&sm, "HomeAP", long_pass, true) == VB_ERR_INVALID_ARG);
    CHECK(log.n == 2u && h.wifi.connect_calls == 0u);

    CHECK(vb_wifi_sm_connect(&sm, "HomeAP", "secret", true) == VB_OK);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_CONNECTING);
    CHECK(h.wifi.connect_calls == 1u);
    CHECK(strcmp(h.wifi.last_ssid, "HomeAP") == 0 && strcmp(h.wifi.last_pass, "secret") == 0);
    CHECK(h.wifi.last_connect_timeout_ms == 3000u && h.wifi.last_auto_reconnect);
    CHECK(log.n == 2u);
    CHECK(vb_wifi_sm_connect(&sm, "HomeAP", "secret", true) == VB_ERR_BUSY); /* CONNECTING 中拒绝 */
    CHECK(vb_wifi_sm_scan(&sm) == VB_ERR_BUSY);
    CHECK(sm.stats.connect_calls == 1u);

    vb_host_wifi_emit_connected(&h);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_ONLINE);
    CHECK(log.n == 3u && log.ev[2] == VB_EVENT_WIFI_CONNECTED && log.info[2].reason == VB_WIFI_REASON_NONE);
    CHECK(sm.stats.connected_events == 1u);

    ign = sm.stats.events_ignored;
    vb_host_wifi_emit_connected(&h); /* 重复 CONNECTED 忽略 */
    CHECK(sm.stats.events_ignored == ign + 1u && log.n == 3u);

    /* 在线且凭据相同：幂等，不打扰驱动 */
    CHECK(vb_wifi_sm_connect(&sm, "HomeAP", "secret", true) == VB_OK);
    CHECK(h.wifi.connect_calls == 1u && h.wifi.disconnect_calls == 0u);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_ONLINE);

    /* 在线换目标（pass=NULL → 开放网络）：先断开再连新 AP */
    CHECK(vb_wifi_sm_connect(&sm, "Guest", NULL, true) == VB_OK);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_CONNECTING);
    CHECK(h.wifi.disconnect_calls == 1u && h.wifi.connect_calls == 2u);
    CHECK(strcmp(h.wifi.last_ssid, "Guest") == 0 && strcmp(h.wifi.last_pass, "") == 0);
    vb_host_wifi_emit_connected(&h);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_ONLINE);

    /* 切回 HomeAP */
    CHECK(vb_wifi_sm_connect(&sm, "HomeAP", "secret", true) == VB_OK);
    CHECK(h.wifi.disconnect_calls == 2u && h.wifi.connect_calls == 3u);
    CHECK(strcmp(h.wifi.last_ssid, "HomeAP") == 0 && strcmp(h.wifi.last_pass, "secret") == 0);
    vb_host_wifi_emit_connected(&h);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_ONLINE);
    CHECK(log.n == 5u);
    CHECK(sm.stats.connect_calls == 3u && sm.stats.connected_events == 3u);

    /* ---------- D. 在线掉线 → 退避 1000ms → 重连；成功后退避重置 ---------- */
    {
        uint32_t base_ev = log.n;
        uint32_t base_calls = h.wifi.connect_calls;

        vb_host_wifi_emit_disconnected(&h, VB_WIFI_REASON_CONNECTION_LOST);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_BACKOFF);
        CHECK(log.n == base_ev + 1u && log.ev[base_ev] == VB_EVENT_WIFI_DISCONNECTED);
        CHECK(log.info[base_ev].reason == VB_WIFI_REASON_CONNECTION_LOST);
        CHECK(sm.stats.backoff_starts == 1u);
        CHECK(h.wifi.connect_calls == base_calls);

        vb_host_osal_advance(&h, 900u);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_BACKOFF);
        vb_host_osal_advance(&h, 100u);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_CONNECTING);
        CHECK(h.wifi.connect_calls == base_calls + 1u);
        CHECK(sm.stats.retries == 1u);

        vb_host_wifi_emit_connected(&h);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_ONLINE);
        CHECK(log.n == base_ev + 2u && log.ev[base_ev + 1u] == VB_EVENT_WIFI_CONNECTED);

        /* 再次掉线：退避应回到 min（1000），证明成功已重置基数 */
        vb_host_wifi_emit_disconnected(&h, VB_WIFI_REASON_CONNECTION_LOST);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_BACKOFF);
        vb_host_osal_advance(&h, 1000u);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_CONNECTING);
    }

    /* ---------- E. 连接超时 + 指数退避 2000/4000/8000/8000（封顶） ---------- */
    {
        uint32_t base_ev = log.n;
        uint32_t dcalls = h.wifi.disconnect_calls;
        uint32_t ccalls = h.wifi.connect_calls;

        vb_host_osal_advance(&h, 2900u); /* 距上次 CONNECTING 2900ms */
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_CONNECTING);
        vb_host_osal_advance(&h, 100u); /* 3000ms 超时 */
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_BACKOFF);
        CHECK(log.n == base_ev + 1u && log.ev[base_ev] == VB_EVENT_WIFI_DISCONNECTED);
        CHECK(log.info[base_ev].reason == VB_WIFI_REASON_TIMEOUT);
        CHECK(sm.stats.connect_timeouts == 1u);
        CHECK(h.wifi.disconnect_calls == dcalls + 1u); /* 超时后尽力取消驱动侧尝试 */
        CHECK(h.wifi.connect_calls == ccalls);

        vb_host_osal_advance(&h, 1900u); /* 退避基数 2000（1000 已在上次使用后翻倍） */
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_BACKOFF);
        vb_host_osal_advance(&h, 100u);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_CONNECTING);
        CHECK(h.wifi.connect_calls == ccalls + 1u);
    }
    {
        static const uint32_t delays[3] = {4000u, 8000u, 8000u};
        uint32_t k;

        for (k = 0u; k < 3u; k++) {
            uint32_t dcalls = h.wifi.disconnect_calls;
            uint32_t ccalls = h.wifi.connect_calls;

            vb_host_osal_advance(&h, 3000u);
            CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_BACKOFF);
            CHECK(h.wifi.disconnect_calls == dcalls + 1u);

            vb_host_osal_advance(&h, delays[k] - 100u);
            CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_BACKOFF);
            vb_host_osal_advance(&h, 100u);
            CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_CONNECTING);
            CHECK(h.wifi.connect_calls == ccalls + 1u);
        }
        CHECK(sm.stats.connect_timeouts == 4u);
    }

    /* 连接失败原因透传：认证失败（BACKOFF 仍保持 auto_reconnect 策略） */
    {
        uint32_t base_ev = log.n;

        vb_host_wifi_emit_disconnected(&h, VB_WIFI_REASON_AUTH_FAIL);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_BACKOFF);
        CHECK(log.n == base_ev + 1u && log.info[base_ev].reason == VB_WIFI_REASON_AUTH_FAIL);
        vb_host_osal_advance(&h, 8000u); /* 基数已封顶 8000 */
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_CONNECTING);
    }

    /* ---------- F. 手动断开（连接中 / 空闲） ---------- */
    {
        uint32_t base_ev = log.n;
        uint32_t dcalls = h.wifi.disconnect_calls;
        uint32_t ccalls = h.wifi.connect_calls;

        CHECK(vb_wifi_sm_connect(&sm, "Other", "pw", false) == VB_ERR_BUSY); /* CONNECTING 中拒绝 */
        CHECK(vb_wifi_sm_disconnect(&sm) == VB_OK);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE);
        CHECK(h.wifi.disconnect_calls == dcalls + 1u);
        CHECK(log.n == base_ev); /* 从未 ONLINE，不补发 DISCONNECTED */

        ign = sm.stats.events_ignored;
        vb_host_wifi_emit_disconnected(&h, VB_WIFI_REASON_OTHER); /* 迟到事件忽略 */
        CHECK(sm.stats.events_ignored == ign + 1u && log.n == base_ev);

        vb_host_osal_advance(&h, 5000u); /* 超时器已停，不再重试 */
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE && h.wifi.connect_calls == ccalls);

        dcalls = h.wifi.disconnect_calls;
        CHECK(vb_wifi_sm_disconnect(&sm) == VB_OK); /* IDLE 幂等，不打扰驱动 */
        CHECK(h.wifi.disconnect_calls == dcalls);
    }

    /* ---------- G. 在线手动断开：补发 USER_DISCONNECT 且不自动重连 ---------- */
    CHECK(vb_wifi_sm_connect(&sm, "HomeAP", "secret", true) == VB_OK);
    vb_host_wifi_emit_connected(&h);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_ONLINE);
    {
        uint32_t base_ev = log.n;
        uint32_t dcalls = h.wifi.disconnect_calls;

        CHECK(vb_wifi_sm_disconnect(&sm) == VB_OK);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE);
        CHECK(h.wifi.disconnect_calls == dcalls + 1u);
        CHECK(log.n == base_ev + 1u && log.ev[base_ev] == VB_EVENT_WIFI_DISCONNECTED);
        CHECK(log.info[base_ev].reason == VB_WIFI_REASON_USER_DISCONNECT);

        vb_host_osal_advance(&h, 10000u);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE);

        ign = sm.stats.events_ignored;
        vb_host_wifi_emit_disconnected(&h, VB_WIFI_REASON_OTHER);
        CHECK(sm.stats.events_ignored == ign + 1u && log.n == base_ev + 1u);
    }

    /* ---------- H. ops->connect 同步失败：返回码、事件与重试 ---------- */
    h.wifi.connect_rc = VB_ERR_IO;
    {
        uint32_t base_ev = log.n;

        CHECK(vb_wifi_sm_connect(&sm, "HomeAP", "secret", false) == VB_ERR_IO);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE);
        CHECK(log.n == base_ev + 1u && log.ev[base_ev] == VB_EVENT_WIFI_DISCONNECTED);
        CHECK(log.info[base_ev].reason == VB_WIFI_REASON_OTHER);
    }
    {
        uint32_t ccalls = h.wifi.connect_calls;

        CHECK(vb_wifi_sm_connect(&sm, "HomeAP", "secret", true) == VB_ERR_IO);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_BACKOFF);
        h.wifi.connect_rc = VB_OK;
        vb_host_osal_advance(&h, 1000u);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_CONNECTING);
        CHECK(h.wifi.connect_calls == ccalls + 2u);
        vb_host_wifi_emit_connected(&h);
        CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_ONLINE);
    }

    /* ---------- I. SoftAP 配网模式 ---------- */
    CHECK(vb_wifi_sm_disconnect(&sm) == VB_OK);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE);

    memset(&apcfg, 0, sizeof(apcfg));
    apcfg.ssid = "VB-Setup";
    apcfg.pass = "12345678";
    apcfg.channel = 0u;
    CHECK(vb_wifi_sm_stop_ap(&sm) == VB_ERR_STATE);
    CHECK(vb_wifi_sm_start_ap(&sm, NULL) == VB_ERR_INVALID_ARG);
    CHECK(vb_wifi_sm_start_ap(&sm, &apcfg) == VB_OK);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_AP);
    CHECK(h.wifi.start_ap_calls == 1u && strcmp(h.wifi.last_ap_ssid, "VB-Setup") == 0);
    CHECK(h.wifi.state == VB_WIFI_AP_ACTIVE);
    CHECK(vb_wifi_sm_connect(&sm, "HomeAP", "secret", true) == VB_ERR_BUSY);
    CHECK(vb_wifi_sm_scan(&sm) == VB_ERR_BUSY);
    CHECK(vb_wifi_sm_disconnect(&sm) == VB_ERR_STATE);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_AP);
    ign = sm.stats.events_ignored;
    vb_host_wifi_emit_disconnected(&h, VB_WIFI_REASON_OTHER); /* AP 模式下忽略 STA 事件 */
    CHECK(sm.stats.events_ignored == ign + 1u);
    CHECK(vb_wifi_sm_stop_ap(&sm) == VB_OK);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE);
    CHECK(h.wifi.stop_ap_calls == 1u);
    CHECK(vb_wifi_sm_stop_ap(&sm) == VB_ERR_STATE);

    h.wifi.start_ap_rc = VB_ERR_IO;
    CHECK(vb_wifi_sm_start_ap(&sm, &apcfg) == VB_ERR_IO);
    CHECK(vb_wifi_sm_state(&sm) == VB_WIFI_SM_IDLE);
    h.wifi.start_ap_rc = VB_OK;

    /* ---------- J. 抖动：范围 [900,1100]ms 且多次取值不全相同 ---------- */
    {
        static vb_host_ctx_t h2;
        static vb_wifi_sm_t sm2;
        static evlog_t log2;
        vb_wifi_sm_cfg_t cfg2;
        uint32_t delays[6];
        uint32_t distinct = 0u;
        uint32_t i;
        uint32_t j;

        memset(&log2, 0, sizeof(log2));
        vb_host_ctx_init(&h2);
        cfg2 = make_cfg(&h2, &log2);
        cfg2.connect_timeout_ms = 60000u;
        cfg2.backoff_min_ms = 1000u;
        cfg2.backoff_max_ms = 1000u; /* 基数固定，单测抖动分布 */
        cfg2.backoff_jitter_pct = 20u;
        CHECK(vb_wifi_sm_init(&sm2, &cfg2) == VB_OK);
        CHECK(vb_wifi_sm_connect(&sm2, "HomeAP", "secret", true) == VB_OK);
        CHECK(vb_wifi_sm_state(&sm2) == VB_WIFI_SM_CONNECTING);

        for (i = 0u; i < 6u; i++) {
            vb_host_wifi_emit_disconnected(&h2, VB_WIFI_REASON_CONNECTION_LOST);
            CHECK(vb_wifi_sm_state(&sm2) == VB_WIFI_SM_BACKOFF);
            delays[i] = 0u;
            while (vb_wifi_sm_state(&sm2) == VB_WIFI_SM_BACKOFF && delays[i] < 3000u) {
                vb_host_osal_advance(&h2, 100u);
                delays[i] += 100u;
            }
            CHECK(vb_wifi_sm_state(&sm2) == VB_WIFI_SM_CONNECTING);
            CHECK(delays[i] >= 900u && delays[i] <= 1100u);
        }
        for (i = 0u; i < 6u; i++) {
            uint32_t dup = 0u;

            for (j = i + 1u; j < 6u; j++) {
                if (delays[i] == delays[j]) {
                    dup = 1u;
                }
            }
            if (!dup) {
                distinct++;
            }
        }
        CHECK(distinct >= 2u); /* 确实应用了抖动，而非固定 1000ms */
        printf("wifi_sm jitter delays(ms): %u %u %u %u %u %u\n",
               (unsigned)delays[0], (unsigned)delays[1], (unsigned)delays[2],
               (unsigned)delays[3], (unsigned)delays[4], (unsigned)delays[5]);
    }

    printf("PASS: vb_wifi_sm (events %u, connect_calls %u, retries %u, timeouts %u, ignored %u)\n",
           (unsigned)log.n, (unsigned)sm.stats.connect_calls, (unsigned)sm.stats.retries,
           (unsigned)sm.stats.connect_timeouts, (unsigned)sm.stats.events_ignored);
    return 0;
}
