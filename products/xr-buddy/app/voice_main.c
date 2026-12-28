/* voice_main.c — shared voice conversation entry (VB_APP=voice).
 *
 * HW and QEMU run this exact file: platform_init() -> network/audio/cloud port
 * registration (vb_xr872_network_init_extra) -> Wi-Fi connect -> SNTP time
 * (HTTPS only) -> vb_voice_app (audio capture -> vb_pipe -> vb_session ->
 * cloud upload -> voice_result) -> answer callback -> next round.
 *
 * Triggering: QEMU (no VB_BOARD_* profile) auto-triggers every round so the
 * regression can run the 100-round loop; hardware profiles trigger on a
 * debounced TALK key edge (xr872_board.c).
 *
 * Output (UART0 / QEMU stdout), one line per event:
 *   [voice] config url=... device=... session=... rounds=... tls=...
 *   [voice] wifi online
 *   [voice] round=N samples=N bytes=N
 *   [voice] answer round=N seq=N text=...
 *   [voice] error round=N status=N
 *   [voice] summary answers=N errors=N canceled=N captured=N ...
 *   [voice] result=0
 */
#include "voice_app.h"
#include "voice_config.h"
#include "xr872_audio.h"
#include "xr872_network.h"
#include "xr872_cloud.h"
#include "xr872_osal.h"

/* PM integration (sleep caps, sleep locks, idle sleep) is built for hardware
 * profiles always and for QEMU builds only when VB_VOICE_IDLE_SLEEP_MS > 0:
 * the 456 KiB SRAM QEMU image needs every KiB for the TLS handshake. */
#if (VB_VOICE_IDLE_SLEEP_MS > 0u) || defined(VB_BOARD_DBG) || defined(VB_BOARD_EVB)
#include "xr872_pm.h"
#include "vb_pm_sm.h"
#define VB_VOICE_PM_APP 1
#endif

#include "common/framework/platform_init.h"
#include "kernel/os/os.h"
#include <stdio.h>
#include <string.h>

#if defined(VB_BOARD_DBG) || defined(VB_BOARD_EVB)
#include "xr872_board.h"
#define VB_VOICE_USE_KEYS 1
#endif

#ifdef VB_VOICE_CA_HEADER
#include VB_VOICE_CA_HEADER
#endif
#ifndef VB_VOICE_CA_PEM
#define VB_VOICE_CA_PEM NULL
#define VB_VOICE_CA_LEN 0u
#endif

static vb_xr872_network_t network;
static vb_xr872_audio_t audio;
static vb_xr872_cloud_t cloud;
static vb_voice_app_t app;
static uint32_t g_errors;
static uint32_t g_round;
#ifdef VB_VOICE_PM_APP
static vb_xr872_pm_t pm_port;
static vb_pm_sm_t pm_sm;
static uint32_t g_pm_sleeps;
static uint32_t g_pm_locks;    /* lock bits currently held through vb_pm_sm */
#define VOICE_PM_SLEEPS g_pm_sleeps
#else
#define VOICE_PM_SLEEPS 0u
static void voice_pm_set_lock(uint32_t bit, int hold) { (void)bit; (void)hold; }
static void voice_pm_sync_locks(void) { }
static void voice_pm_idle_sleep(void) { }
#endif

/* Sleep-lock bits (vb_pm_sm lock_mask meaning is caller-defined). They are
 * held while the voice app captures, uploads/has a cloud request in flight,
 * brings up the network or runs an OTA flow; the idle sleep below then sees
 * VB_ERR_BUSY from vb_pm_sm instead of sleeping under an active operation. */
#define VB_VOICE_PM_LOCK_CAPTURE (1u << 0)
#define VB_VOICE_PM_LOCK_UPLOAD  (1u << 1)
#define VB_VOICE_PM_LOCK_NET     (1u << 2)
#define VB_VOICE_PM_LOCK_OTA     (1u << 3)

static uint32_t app_millis(void *ctx)
{
    (void)ctx;
    return (uint32_t)((uint64_t)OS_GetTicks() * 1000u / OS_TickRateHz);
}

static int url_is_tls(const char *url)
{
    return url != NULL && strncmp(url, "https://", 8) == 0;
}

static int cloud_busy_cb(void *ctx)
{
    return vb_xr872_cloud_busy(ctx);
}

#ifdef VB_VOICE_PM_APP
static void voice_pm_event(void *ctx, vb_event_t ev, const void *data)
{
    (void)ctx;
    if (ev == VB_EVENT_PM_WAKE && data != NULL) {
        uint32_t wake = *(const uint32_t *)data;

        printf("[voice] wake=0x%x\n", (unsigned)wake);
        fflush(stdout);
    }
}

/* Set or clear one sleep-lock bit through the PM state machine. */
static void voice_pm_set_lock(uint32_t bit, int hold)
{
    if (pm_sm.ops == NULL || bit == 0u) return;
    if (hold) {
        if ((g_pm_locks & bit) == 0u) {
            if (vb_pm_sm_lock(&pm_sm, bit) == VB_OK) g_pm_locks |= bit;
        }
    } else if ((g_pm_locks & bit) != 0u) {
        if (vb_pm_sm_unlock(&pm_sm, bit) == VB_OK) g_pm_locks &= ~bit;
    }
}

/* Derive the capture/upload sleep locks from the voice app state at every
 * owner-loop iteration: capturing and submitting keep CAPTURE; an upload in
 * flight (including a canceled slot being torn down) keeps UPLOAD. Once the
 * app is READY with no cloud slot busy, both are released so the idle sleep
 * can proceed. */
static void voice_pm_sync_locks(void)
{
    vb_voice_app_state_t st = vb_voice_app_state(&app);
    int capture = (st == VB_VOICE_APP_CAPTURING || st == VB_VOICE_APP_SUBMITTING);
    int upload = (st == VB_VOICE_APP_UPLOADING) || cloud_busy_cb(&cloud) != 0;

    voice_pm_set_lock(VB_VOICE_PM_LOCK_CAPTURE, capture);
    voice_pm_set_lock(VB_VOICE_PM_LOCK_UPLOAD, upload);
}

/* Idle sleep (owner task, after poll returned READY): LIGHT_SLEEP with the
 * wakeup timer and the TALK wake GPIO. Sleep is only attempted when no lock
 * is held (vb_pm_sm refuses with VB_ERR_BUSY otherwise) and the app is not
 * finished. QEMU simulates the enter; hardware runs the SDK suspend path. */
static void voice_pm_idle_sleep(void)
{
    uint32_t wake = 0u;
    int rc;

    if (pm_sm.ops == NULL || VB_VOICE_IDLE_SLEEP_MS == 0u) return;
    if (vb_voice_app_state(&app) != VB_VOICE_APP_READY) return;
    if (cloud_busy_cb(&cloud) != 0 || g_pm_locks != 0u) return;
    if (vb_voice_app_finished(&app)) return;
    if (VB_VOICE_TARGET_ANSWERS != 0u) {
        const vb_voice_app_stats_t *st = vb_voice_app_stats(&app);

        if (st != NULL && st->answers >= VB_VOICE_TARGET_ANSWERS) return;
    }
    rc = vb_pm_sm_sleep(&pm_sm, VB_PM_LIGHT_SLEEP,
                        VB_PM_WAKE_RTC | VB_PM_WAKE_GPIO,
                        VB_VOICE_IDLE_SLEEP_MS, &wake);
    if (rc == VB_OK) {
        g_pm_sleeps++;
    } else if (rc != VB_ERR_BUSY) {
        printf("[voice] idle sleep rc=%d\n", rc);
        fflush(stdout);
    }
}

#endif

static void voice_on_capture(void *ctx, uint32_t round, uint32_t samples, uint32_t bytes)
{
    (void)ctx;
    printf("[voice] round=%u samples=%u bytes=%u\n",
           (unsigned)round, (unsigned)samples, (unsigned)bytes);
    fflush(stdout);
}

static void voice_on_answer(void *ctx, uint32_t round, uint32_t seq, uint32_t samples,
                            uint32_t bytes, const char *answer)
{
    (void)ctx; (void)samples; (void)bytes;
    g_round = round;
    printf("[voice] answer round=%u seq=%u text=%s\n",
           (unsigned)round, (unsigned)seq, answer != NULL ? answer : "");
    fflush(stdout);
}

static void voice_on_error(void *ctx, uint32_t round, int status)
{
    (void)ctx;
    g_errors++;
    printf("[voice] error round=%u status=%d\n", (unsigned)round, status);
    fflush(stdout);
}

static void voice_wifi_event(void *ctx, vb_event_t ev, const vb_wifi_event_info_t *info)
{
    (void)ctx;
    if (ev == VB_EVENT_WIFI_CONNECTED) {
        printf("[voice] wifi connected\n");
    } else if (ev == VB_EVENT_WIFI_DISCONNECTED) {
        printf("[voice] wifi disconnected reason=%u\n",
               info != NULL ? (unsigned)info->reason : 0u);
    }
    fflush(stdout);
}

#ifdef VB_VOICE_USE_KEYS
static int g_last_key;

static int voice_trigger(void *ctx)
{
    vb_board_key_state_t st;
    int pressed;

    (void)ctx;
    vb_board_keys_poll();
    pressed = vb_board_key_state(VB_BOARD_KEY_TALK, &st) == VB_OK && st.pressed != 0u;
    if (pressed && !g_last_key) {
        g_last_key = 1;
        return 1;
    }
    if (!pressed) g_last_key = 0;
    return 0;
}
#else
/* QEMU regression: free-running trigger with a small gap. */
static uint32_t g_next_try_ms;
static int voice_trigger(void *ctx)
{
    uint32_t now;

    (void)ctx;
    now = app_millis(NULL);
    if ((int32_t)(now - g_next_try_ms) < 0) return 0;
    g_next_try_ms = now + VB_VOICE_TRIGGER_GAP_MS;
    return 1;
}
#endif

static int wifi_bring_up(uint32_t timeout_ms)
{
    const vb_platform_ops_t *p = vb_platform_ops();
    void *ctx = vb_platform_ctx();
    uint32_t start;
    int rc;

    rc = vb_wifi_sm_connect(&network.wifi_sm, VB_VOICE_SSID, VB_VOICE_PASS, true);
    if (rc != VB_OK) return rc;
    start = p->osal->millis(ctx);
    while (vb_wifi_sm_state(&network.wifi_sm) != VB_WIFI_SM_ONLINE) {
        rc = vb_xr872_network_poll(&network);
        if (rc != VB_OK) return rc;
        if (vb_wifi_sm_state(&network.wifi_sm) == VB_WIFI_SM_IDLE) return VB_ERR_IO;
        if (p->osal->millis(ctx) - start >= timeout_ms) {
            vb_wifi_sm_disconnect(&network.wifi_sm);
            return VB_ERR_TIMEOUT;
        }
        p->osal->sleep_ms(ctx, 10);
    }
    return VB_OK;
}

int main(void)
{
    const vb_platform_ops_t *p;
    vb_xr872_hooks_t extra;
    vb_voice_app_cfg_t cfg;
    uint32_t start;
    int rc;

    platform_init();
#ifdef VB_VOICE_USE_KEYS
    (void)vb_board_init();
#endif

    printf("[voice] config url=%s device=%s session=%s rounds=%u tls=%d cancel_every=%u\n",
           VB_VOICE_GATEWAY_URL, VB_VOICE_DEVICE_ID, VB_VOICE_SESSION_ID,
           (unsigned)VB_VOICE_TARGET_ANSWERS, url_is_tls(VB_VOICE_GATEWAY_URL),
           (unsigned)VB_VOICE_CANCEL_EVERY);
    fflush(stdout);

    /* Cloud port first: it only stores the net_ctx pointer (the network
     * context is zeroed and initialised next) and creates its RTOS objects. */
    rc = vb_xr872_cloud_init(&cloud, vb_xr872_net_ops(), &network.net,
                             VB_VOICE_DEVICE_TOKEN,
                             VB_VOICE_CA_PEM, VB_VOICE_CA_LEN,
                             VB_VOICE_SERVER_NAME, VB_VOICE_TIMEOUT_MS);
    if (rc != VB_OK) {
        printf("[voice] cloud init failed rc=%d\n", rc);
        goto out;
    }
    memset(&extra, 0, sizeof(extra));
    extra.audio.ops = vb_xr872_audio_ops();
    extra.audio.ctx = &audio;
    extra.cloud.ops = vb_xr872_cloud_ops();
    extra.cloud.ctx = &cloud;
    rc = vb_xr872_network_init_extra(&network, &extra);
    if (rc != VB_OK) {
        printf("[voice] network init failed rc=%d\n", rc);
        goto out;
    }
    network.wifi_sm.on_event = voice_wifi_event;

    /* PM state machine first: the sleep locks below need pm_sm->ops. */
#ifdef VB_VOICE_PM_APP
    /* PM state machine: capabilities + boot wake from the platform PM port. */
    vb_xr872_pm_init(&pm_port);
    {
        vb_pm_sm_cfg_t pcfg;

        memset(&pcfg, 0, sizeof(pcfg));
        pcfg.ops = vb_xr872_pm_ops();
        pcfg.ops_ctx = &pm_port;
        pcfg.on_event = voice_pm_event;
        rc = vb_pm_sm_init(&pm_sm, &pcfg);
        if (rc != VB_OK) {
            printf("[voice] pm init failed rc=%d\n", rc);
            fflush(stdout);
        } else {
            vb_pm_info_t pinfo;

            memset(&pinfo, 0, sizeof(pinfo));
            (void)vb_xr872_pm_ops()->get_info(&pm_port, &pinfo);
            printf("[voice] pm mode_caps=0x%x light=0x%x standby=0x%x boot=0x%x\n",
                   (unsigned)pinfo.mode_caps, (unsigned)pinfo.wake_caps[VB_PM_LIGHT_SLEEP],
                   (unsigned)pinfo.wake_caps[VB_PM_STANDBY], (unsigned)pinfo.boot_wake);
            fflush(stdout);
        }
    }
#endif

    /* network bring-up and session connect hold the NET sleep lock */
    voice_pm_set_lock(VB_VOICE_PM_LOCK_NET, 1);
    rc = wifi_bring_up(20000);
    if (rc != VB_OK) {
        voice_pm_set_lock(VB_VOICE_PM_LOCK_NET, 0);
        printf("[voice] wifi connect failed rc=%d\n", rc);
        goto out;
    }
    printf("[voice] wifi online\n");
    fflush(stdout);

    if (url_is_tls(VB_VOICE_GATEWAY_URL)) {
        rc = vb_xr872_tls_sync_time(VB_VOICE_NTP_SERVER, 2000);
        printf("[voice] sntp rc=%d time_plausible=%d\n",
               rc, vb_xr872_tls_time_plausible());
        fflush(stdout);
        if (rc != VB_OK && !vb_xr872_tls_time_plausible()) {
            printf("[voice] no trusted time: certificate validation cannot pass\n");
            fflush(stdout);
        }
        rc = VB_OK;
    }

    p = vb_platform_ops();

    memset(&cfg, 0, sizeof(cfg));
    cfg.audio = p->audio;
    cfg.audio_ctx = vb_platform_ctx();
    cfg.osal = p->osal;
    cfg.osal_ctx = vb_platform_ctx();
    cfg.cloud = p->cloud;
    cfg.cloud_ctx = vb_platform_ctx();
    memset(&cfg.audio_cfg, 0, sizeof(cfg.audio_cfg));
    cfg.audio_cfg.route = VB_AUDIO_ROUTE_ADC;
    cfg.audio_cfg.sample_rate = VB_VOICE_SAMPLE_RATE;
    cfg.audio_cfg.channels = 1;
    cfg.audio_cfg.bits = 16;
    cfg.audio_cfg.frame_samples = (uint16_t)(VB_VOICE_SAMPLE_RATE / 100u);
    memset(&cfg.vad_cfg, 0, sizeof(cfg.vad_cfg));
    cfg.vad_cfg.sample_rate = VB_VOICE_SAMPLE_RATE;
    cfg.vad_cfg.rms_threshold = VB_VOICE_VAD_RMS;
    cfg.vad_cfg.start_frames = 2;
    cfg.vad_cfg.end_silence_frames = 10;
    cfg.vad_cfg.max_frames = VB_VOICE_MAX_FRAMES;
    cfg.gateway_url = VB_VOICE_GATEWAY_URL;
    cfg.device_id = VB_VOICE_DEVICE_ID;
    cfg.session_id = VB_VOICE_SESSION_ID;
    cfg.ping_interval_ms = 0u;
    cfg.cloud_busy = cloud_busy_cb;
    cfg.cloud_busy_ctx = &cloud;
    cfg.cancel_every = VB_VOICE_CANCEL_EVERY;
    cfg.target_answers = VB_VOICE_TARGET_ANSWERS;
    cfg.on_capture = voice_on_capture;
    cfg.on_answer = voice_on_answer;
    cfg.on_error = voice_on_error;
    rc = vb_voice_app_init(&app, &cfg);
    if (rc != VB_OK) {
        voice_pm_set_lock(VB_VOICE_PM_LOCK_NET, 0);
        printf("[voice] app init failed rc=%d\n", rc);
        goto out;
    }
    rc = vb_voice_app_start(&app);
    voice_pm_set_lock(VB_VOICE_PM_LOCK_NET, 0);
    if (rc != VB_OK) {
        printf("[voice] app start failed rc=%d\n", rc);
        goto out;
    }

    start = app_millis(NULL);
    for (;;) {
        (void)vb_xr872_network_poll(&network);
        rc = vb_voice_app_poll(&app, voice_trigger, NULL);
        if (rc != VB_OK) {
            printf("[voice] poll failed rc=%d\n", rc);
            break;
        }
        voice_pm_sync_locks();
        if (vb_voice_app_finished(&app)) break;
        voice_pm_idle_sleep();
        if (VB_VOICE_MAX_RUN_MS != 0u && app_millis(NULL) - start > VB_VOICE_MAX_RUN_MS) {
            printf("[voice] run timeout after %u ms\n", (unsigned)VB_VOICE_MAX_RUN_MS);
            rc = VB_ERR_TIMEOUT;
            break;
        }
        OS_MSleep(5);
    }
    {
        const vb_voice_app_stats_t *st = vb_voice_app_stats(&app);
        printf("[voice] summary answers=%u errors=%u canceled=%u captured=%u "
               "frames_in=%u frames_dropped=%u pipe_failures=%u bytes=%u "
               "last_seq=%u last_samples=%u last_bytes=%u pm_sleeps=%u\n",
               (unsigned)st->answers, (unsigned)st->errors, (unsigned)st->canceled,
               (unsigned)st->captures, (unsigned)st->frames_in,
               (unsigned)st->frames_dropped, (unsigned)st->pipe_failures,
               (unsigned)st->bytes_uploaded, (unsigned)st->last_seq,
               (unsigned)st->last_samples, (unsigned)st->last_bytes,
               (unsigned)VOICE_PM_SLEEPS);
        printf("[voice] cloud uploads=%u ok=%u http=%u fail=%u canceled=%u retries=%u\n",
               (unsigned)cloud.client.stats.uploads, (unsigned)cloud.client.stats.completed_ok,
               (unsigned)cloud.client.stats.completed_http,
               (unsigned)cloud.client.stats.completed_fail,
               (unsigned)cloud.client.stats.canceled, (unsigned)cloud.client.stats.retries);
        fflush(stdout);
        if (rc == VB_OK && st->answers == 0u && g_errors == 0u) rc = VB_ERR_IO;
    }
out:
    vb_voice_app_stop(&app);
    voice_pm_set_lock(VB_VOICE_PM_LOCK_CAPTURE, 0);
    voice_pm_set_lock(VB_VOICE_PM_LOCK_UPLOAD, 0);
    voice_pm_set_lock(VB_VOICE_PM_LOCK_NET, 0);
    voice_pm_set_lock(VB_VOICE_PM_LOCK_OTA, 0);
    printf("[voice] result=%d\n", rc);
    fflush(stdout);
    vb_xr872_network_finish(rc);
    while (1) OS_MSleep(1000);
}
