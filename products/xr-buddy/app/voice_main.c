/* voice_main.c — shared voice conversation entry (VB_APP=voice).
 *
 * HW and QEMU run this exact file: platform_init() -> network/audio/cloud port
 * registration (vb_xr872_network_init_extra) -> Wi-Fi connect -> SNTP time
 * (HTTPS only) -> vb_voice_app (audio capture -> vb_pipe -> vb_session ->
 * cloud upload -> voice_result) -> answer callback -> next round.
 *
 * Two transports (voice_app.h):
 *   VB_VOICE_TRANSPORT_WS_BUILD=0  HTTP /v1/audio baseline (default; 64 KiB
 *                                  batch ADPCM buffer)
 *   VB_VOICE_TRANSPORT_WS_BUILD=1  WS streaming /v1/ws (4 KiB ADPCM buffer,
 *                                  200 ms chunks, runtime switch commands)
 *
 * Console commands (WS build, UART0 line input):
 *   vb mode http | ws | status
 *   vb bargein
 *   vb mail send [target] | vb mail play
 *
 * Triggering: QEMU (no VB_BOARD_* profile) auto-triggers every round so the
 * regression can run the 100-round loop; hardware profiles trigger on a
 * debounced TALK key edge (xr872_board.c).
 *
 * Output (UART0 / QEMU stdout), one line per event:
 *   [voice] config url=... device=... session=... rounds=... tls=... transport=...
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
 * profiles always and for QEMU builds only when VB_VOICE_IDLE_SLEEP_MS > 0
 * (or in the WS streaming build, where the freed ADPCM buffer buys the SRAM
 * for the joint WSS/HTTPS + PM + OTA/Flash image). */
#if (VB_VOICE_IDLE_SLEEP_MS > 0u) || defined(VB_BOARD_DBG) || defined(VB_BOARD_EVB) || \
    VB_VOICE_WS_ENABLED
#include "xr872_pm.h"
#include "vb_pm_sm.h"
#define VB_VOICE_PM_APP 1
#endif

#if VB_VOICE_WS_ENABLED
#include "xr872_flash.h"
#include "xr872_ota.h"
#include "vb_cloud_ws.h"
#include "board_config.h"
#include "driver/chip/hal_uart.h"
#ifndef VB_VOICE_STORAGE_SELFTEST
#define VB_VOICE_STORAGE_SELFTEST 0
#endif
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

#if VB_VOICE_WS_ENABLED
static const char *transport_name(uint8_t mode)
{
    return mode == VB_TRANSPORT_WS ? "ws" : "http";
}

static void voice_on_mode_changed(void *ctx, uint8_t mode)
{
    (void)ctx;
    printf("[voice] mode=%s\n", transport_name(mode));
    fflush(stdout);
}

static void voice_on_turn_start(void *ctx, uint32_t round, uint16_t turn_id)
{
    (void)ctx;
    printf("[voice] ws turn=%u id=%u\n", (unsigned)round, (unsigned)turn_id);
    fflush(stdout);
}

static void voice_on_transcript(void *ctx, uint16_t turn_id, int is_final,
                                const char *text)
{
    (void)ctx;
    if (!is_final) return;
    printf("[voice] asr turn=%u text=%s\n", (unsigned)turn_id,
           text != NULL ? text : "");
    fflush(stdout);
}

static void voice_on_tts_start(void *ctx, uint16_t turn_id, uint32_t sample_rate)
{
    (void)ctx;
    printf("[voice] tts start turn=%u rate=%u\n", (unsigned)turn_id,
           (unsigned)sample_rate);
    fflush(stdout);
}

static void voice_on_tts_end(void *ctx, uint16_t turn_id, uint32_t chunks,
                             uint32_t bytes)
{
    (void)ctx;
    printf("[voice] tts end turn=%u chunks=%u bytes=%u\n", (unsigned)turn_id,
           (unsigned)chunks, (unsigned)bytes);
    fflush(stdout);
}

static void voice_on_turn_aborted(void *ctx, uint16_t turn_id)
{
    (void)ctx;
    printf("[voice] turn aborted id=%u\n", (unsigned)turn_id);
    fflush(stdout);
}

static void voice_play_flush_cb(void *ctx)
{
    vb_xr872_audio_play_flush((vb_xr872_audio_t *)ctx);
}

static void voice_on_play_flush(void *ctx, uint16_t turn_id)
{
    (void)ctx;
    printf("[voice] play flush turn=%u\n", (unsigned)turn_id);
    fflush(stdout);
}

static void voice_on_ws_error(void *ctx, uint16_t turn_id, const char *error,
                              const char *detail)
{
    (void)ctx;
    printf("[voice] ws error turn=%u error=%s detail=%s\n", (unsigned)turn_id,
           error != NULL ? error : "", detail != NULL ? detail : "");
    fflush(stdout);
}

static void voice_on_mail_sent(void *ctx, uint16_t turn_id, const char *msg_id,
                               const char *target, int pushed)
{
    (void)ctx;
    printf("[voice] mail sent turn=%u msg_id=%s target=%s pushed=%d\n",
           (unsigned)turn_id, msg_id != NULL ? msg_id : "",
           target != NULL ? target : "", pushed);
    fflush(stdout);
}

static void voice_on_mail_notify(void *ctx, uint32_t unread_count,
                                 const char *msg_id, const char *sender,
                                 const char *transcript)
{
    (void)ctx;
    printf("[voice] mail notify unread=%u msg_id=%s sender=%s text=%s\n",
           (unsigned)unread_count, msg_id != NULL ? msg_id : "",
           sender != NULL ? sender : "", transcript != NULL ? transcript : "");
    fflush(stdout);
}

static void voice_on_mail_empty(void *ctx, uint16_t turn_id)
{
    (void)ctx;
    printf("[voice] mail empty turn=%u\n", (unsigned)turn_id);
    fflush(stdout);
}

static void voice_print_status(void)
{
    vb_voice_app_ws_info_t wi;
    const vb_voice_app_stats_t *st = vb_voice_app_stats(&app);

    vb_voice_app_ws_info(&app, &wi);
    printf("[voice] mode status mode=%s connected=%u ws_state=%u turn=%u "
           "connects=%u connect_failures=%u bargeins=%u stale_frames=%u "
           "stale_events=%u answers=%u errors=%u\n",
           transport_name(wi.mode), (unsigned)wi.connected,
           (unsigned)wi.ws_state, (unsigned)wi.active_turn_id,
           (unsigned)wi.connects, (unsigned)wi.connect_failures,
           (unsigned)wi.bargeins, (unsigned)wi.dropped_stale_frames,
           (unsigned)wi.dropped_stale_events,
           st != NULL ? (unsigned)st->answers : 0u,
           st != NULL ? (unsigned)st->errors : 0u);
    fflush(stdout);
}

static void voice_handle_cmd(const char *line)
{
    vb_ws_cmd_kind_t cmd;
    uint16_t tid = 0u;
    int rc;

    if (line == NULL) return;
    while (*line == ' ' || *line == '\t') line++;
    if (strcmp(line, "vb mail play") == 0) {
        rc = vb_voice_app_play_mail(&app, &tid);
        printf("[voice] mail play turn=%u rc=%d\n", (unsigned)tid, rc);
        fflush(stdout);
        return;
    }
    if (strcmp(line, "vb mail send") == 0 ||
        strncmp(line, "vb mail send ", 13) == 0) {
        const char *target = NULL;
        if (line[12] == ' ') {
            const char *p = line + 13;
            while (*p == ' ' || *p == '\t') p++;
            if (*p != '\0') target = p;
        }
        rc = vb_voice_app_send_mail(&app, target, &tid);
        printf("[voice] mail send target=%s turn=%u rc=%d\n",
               target != NULL ? target : "", (unsigned)tid, rc);
        fflush(stdout);
        return;
    }

    cmd = vb_cloud_ws_parse_cmd(line);
    switch (cmd) {
    case VB_WS_CMD_MODE_HTTP:
        rc = vb_voice_app_set_mode(&app, VB_TRANSPORT_HTTP);
        printf("[voice] cmd mode http rc=%d\n", rc);
        break;
    case VB_WS_CMD_MODE_WS:
        rc = vb_voice_app_set_mode(&app, VB_TRANSPORT_WS);
        printf("[voice] cmd mode ws rc=%d\n", rc);
        break;
    case VB_WS_CMD_MODE_STATUS:
        voice_print_status();
        break;
    case VB_WS_CMD_BARGE_IN:
        rc = vb_voice_app_barge_in(&app, "cmd");
        printf("[voice] bargein rc=%d\n", rc);
        break;
    default:
        return;
    }
    fflush(stdout);
}

/* Poll the UART0 console for a line command (non-blocking; the owner task
 * calls this once per poll iteration). */
static void voice_poll_console(void)
{
    static char line[96];
    static uint32_t len;
    UART_T *uart = HAL_UART_GetInstance((UART_ID)BOARD_MAIN_UART_ID);

    if (uart == NULL) return;
    while (HAL_UART_IsRxReady(uart)) {
        uint8_t c = HAL_UART_GetRxData(uart);

        if (c == '\r' || c == '\n') {
            if (len > 0u) {
                line[len] = '\0';
                voice_handle_cmd(line);
                len = 0u;
            }
        } else if (len + 1u < sizeof(line)) {
            line[len++] = (char)c;
        } else {
            len = 0u; /* overlong line: drop it */
        }
    }
}

#if VB_VOICE_STORAGE_SELFTEST
/* Joint Phase 3 check on the QEMU 8 MiB flash fixture: probe, NV ping-pong,
 * scratch erase/program/read-back, OTA layout check and (when the fixture
 * carries the candidate image at 0x300000) one full vb_ota_ops apply. Uses
 * the same flash/ota port code compiled into this WSS/HTTPS + PM image. */
static uint8_t g_ota_chunk[512];

static int voice_storage_selftest(void)
{
    vb_xr872_flash_info_t fi;
    vb_xr872_ota_t ota;
    const vb_ota_ops_t *ops = vb_xr872_ota_ops();
    uint8_t nv_in[16], nv_out[16];
    uint32_t nv_len = 0u, img_len = 0u, off;
    uint8_t hdr[64];
    int rc, layout, nv = VB_ERR_NOT_READY, scratch = VB_ERR_NOT_READY;
    int ota_apply = -1;
    unsigned i;

    memset(&fi, 0, sizeof(fi));
    rc = vb_xr872_flash_probe(&fi);
    layout = vb_xr872_ota_layout_check();
    if (rc == VB_OK && fi.writable) {
        for (i = 0u; i < sizeof(nv_in); i++) nv_in[i] = (uint8_t)(0x30u + i);
        rc = vb_xr872_flash_nv_write(nv_in, sizeof(nv_in));
        if (rc == VB_OK)
            rc = vb_xr872_flash_nv_read(nv_out, sizeof(nv_out), &nv_len);
        if (rc == VB_OK && nv_len == sizeof(nv_in) &&
            memcmp(nv_in, nv_out, sizeof(nv_in)) == 0)
            nv = VB_OK;
        else if (nv == VB_ERR_NOT_READY)
            nv = rc != VB_OK ? rc : VB_ERR_IO;

        rc = vb_xr872_flash_scratch_erase();
        if (rc == VB_OK) rc = vb_xr872_flash_scratch_write(0x1000u, nv_in, sizeof(nv_in));
        if (rc == VB_OK) rc = vb_xr872_flash_scratch_read(0x1000u, nv_out, sizeof(nv_out));
        if (rc == VB_OK && memcmp(nv_in, nv_out, sizeof(nv_in)) == 0)
            scratch = VB_OK;
        else if (scratch == VB_ERR_NOT_READY)
            scratch = rc != VB_OK ? rc : VB_ERR_IO;
        (void)vb_xr872_flash_scratch_erase();

        /* full OTA apply when the fixture has the candidate image */
        if (vb_xr872_flash_read(0x300000u, hdr, sizeof(hdr)) == VB_OK &&
            hdr[0] == 'A' && hdr[1] == 'W' && hdr[2] == 'I' && hdr[3] == 'H') {
            uint32_t boot_next = 0u, app_size = 0u;
            uint8_t app_hdr[64];

            memcpy(&boot_next, hdr + 32u, 4u);
            if (boot_next == 0x8000u &&
                vb_xr872_flash_read(0x300000u + boot_next, app_hdr,
                                    sizeof(app_hdr)) == VB_OK) {
                memcpy(&app_size, app_hdr + 12u, 4u);
                img_len = boot_next + 64u + app_size;
            }
            if (img_len > 0u) {
                vb_xr872_ota_init(&ota);
                ota_apply = ops->begin(&ota, img_len);
                for (off = 0u; ota_apply == VB_OK && off < img_len; ) {
                    uint32_t n = img_len - off;

                    if (n > sizeof(g_ota_chunk)) n = sizeof(g_ota_chunk);
                    ota_apply = vb_xr872_flash_read(0x300000u + off, g_ota_chunk, n);
                    if (ota_apply == VB_OK)
                        ota_apply = ops->write(&ota, g_ota_chunk, (uint16_t)n);
                    off += n;
                }
                if (ota_apply == VB_OK) ota_apply = ops->verify_and_switch(&ota);
                (void)ops->abort(&ota);
            }
        }
    }
    printf("[voice] storage flash=%d cap=%u writable=%u layout=%d nv=%d "
           "scratch=%d ota_apply=%d\n",
           rc, (unsigned)fi.capacity, (unsigned)fi.writable, layout, nv,
           scratch, ota_apply);
    fflush(stdout);
    return rc;
}
#endif
#endif /* VB_VOICE_WS_ENABLED */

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

    printf("[voice] config url=%s device=%s session=%s rounds=%u tls=%d "
           "cancel_every=%u transport=%s\n",
           VB_VOICE_GATEWAY_URL, VB_VOICE_DEVICE_ID, VB_VOICE_SESSION_ID,
           (unsigned)VB_VOICE_TARGET_ANSWERS, url_is_tls(VB_VOICE_GATEWAY_URL),
           (unsigned)VB_VOICE_CANCEL_EVERY,
           VB_VOICE_WS_ENABLED
               ? (VB_VOICE_TRANSPORT == VB_TRANSPORT_WS ? "ws" : "http")
               : "http");
    fflush(stdout);

#if VB_VOICE_WS_ENABLED && VB_VOICE_STORAGE_SELFTEST
    (void)voice_storage_selftest();
#endif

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
#if VB_VOICE_WS_ENABLED
    cfg.ws_transport = vb_xr872_tls_transport_ops();
    cfg.ws_transport_ctx = &cloud.tls;
    cfg.token = VB_VOICE_DEVICE_TOKEN;
    cfg.ws_timeout_ms = VB_VOICE_TIMEOUT_MS;
    cfg.ws_reply_timeout_ms = VB_VOICE_WS_REPLY_TIMEOUT_MS;
    cfg.on_turn_start = voice_on_turn_start;
    cfg.on_transcript = voice_on_transcript;
    cfg.on_tts_start = voice_on_tts_start;
    cfg.on_tts_end = voice_on_tts_end;
    cfg.on_turn_aborted = voice_on_turn_aborted;
    cfg.on_mail_sent = voice_on_mail_sent;
    cfg.on_mail_notify = voice_on_mail_notify;
    cfg.on_mail_empty = voice_on_mail_empty;
    cfg.play_flush = voice_play_flush_cb;
    cfg.play_flush_ctx = &audio;
    cfg.on_play_flush = voice_on_play_flush;
    cfg.on_ws_error = voice_on_ws_error;
    cfg.on_mode_changed = voice_on_mode_changed;
#endif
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
#if VB_VOICE_WS_ENABLED
        voice_poll_console();
#endif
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
#if VB_VOICE_WS_ENABLED
        {
            vb_voice_app_ws_info_t wi;

            vb_voice_app_ws_info(&app, &wi);
            printf("[voice] ws chunks=%u connects=%u connect_failures=%u "
                   "bargeins=%u tts_chunks=%u tts_bytes=%u tts_dropped=%u "
                   "stale_frames=%u stale_events=%u\n",
                   (unsigned)st->ws_chunks, (unsigned)wi.connects,
                   (unsigned)wi.connect_failures, (unsigned)wi.bargeins,
                   (unsigned)st->ws_tts_chunks, (unsigned)st->ws_tts_bytes,
                   (unsigned)st->ws_tts_dropped, (unsigned)wi.dropped_stale_frames,
                   (unsigned)wi.dropped_stale_events);
        }
#endif
        fflush(stdout);
        if (rc == VB_OK && st->answers == 0u && g_errors == 0u) rc = VB_ERR_IO;
    }
out:
    voice_pm_set_lock(VB_VOICE_PM_LOCK_CAPTURE, 0);
    voice_pm_set_lock(VB_VOICE_PM_LOCK_UPLOAD, 0);
    voice_pm_set_lock(VB_VOICE_PM_LOCK_NET, 0);
    voice_pm_set_lock(VB_VOICE_PM_LOCK_OTA, 0);
    vb_voice_app_stop(&app);
    printf("[voice] result=%d\n", rc);
    fflush(stdout);
    vb_xr872_network_finish(rc);
    while (1) OS_MSleep(1000);
}
