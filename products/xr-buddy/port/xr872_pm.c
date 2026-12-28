/* xr872_pm.c — vb_pm_ops_t on the XR872 SDK PM core (see xr872_pm.h). */
#include "xr872_pm.h"

#include "vb_log.h"
#include "board_resources.h"
#include "board_config.h"

#include "driver/chip/hal_gpio.h"
#include "driver/chip/hal_prcm.h"
#include "driver/chip/hal_snd_card.h"
#include "driver/chip/hal_uart.h"
#include "driver/chip/hal_wakeup.h"
#include "driver/chip/hal_clock.h"
#include "pm/pm.h"

#include <string.h>

#ifdef __CONFIG_OS_FREERTOS
#include "FreeRTOS.h"
#include "task.h"
#endif

#define VB_PM_TAG "pm"

/* QEMU builds have no hardware board profile (firmware builds define
 * VB_BOARD_DBG / VB_BOARD_EVB): the machine does not model power domains or a
 * cold reset, so sleep is simulated and DEEP_SLEEP is not advertised. */
#if defined(VB_BOARD_DBG) || defined(VB_BOARD_EVB)
#define VB_PM_HW 1
#else
#define VB_PM_HW 0
#endif

#define VB_PM_TIMER_MIN_MS 10u /* WAKEUP_TIMER_MIN_TIME */

static const vb_pm_ops_t g_xr872_pm_ops;

void vb_xr872_pm_init(vb_xr872_pm_t *ctx)
{
    if (ctx == NULL) return;
    memset(ctx, 0, sizeof(*ctx));
    /* Board wake input: TALK key PA07 = WAKEUP_IO3 (arch v2 wake IO map). */
    ctx->wake_io = 3u;
    ctx->gpio_usable = (WakeIo_To_Gpio(ctx->wake_io) ==
                        (GPIO_Pin)VB_BOARD_KEY_TALK_PIN) ? 1u : 0u;
    ctx->wlan_ps_armed = 0u;
}

const vb_pm_ops_t *vb_xr872_pm_ops(void)
{
    return &g_xr872_pm_ops;
}

void vb_xr872_pm_stats(const vb_xr872_pm_t *ctx, vb_xr872_pm_stats_t *stats)
{
    if (stats == NULL) return;
    if (ctx == NULL) {
        memset(stats, 0, sizeof(*stats));
        return;
    }
    *stats = ctx->stats;
}

int vb_xr872_pm_wlan_ps_armed(vb_xr872_pm_t *ctx, int armed)
{
    if (ctx == NULL) return VB_ERR_INVALID_ARG;
    ctx->wlan_ps_armed = armed ? 1u : 0u;
    return VB_OK;
}

uint32_t vb_xr872_pm_map_event(uint32_t raw, vb_pm_mode_t mode)
{
    uint32_t w = 0u;

    if ((raw & 0x3FFu) != 0u) w |= VB_PM_WAKE_GPIO; /* WKIO0..9 */
    if ((raw & (PM_WAKEUP_SRC_WKTIMER | PM_WAKEUP_SRC_RTC_SEC |
                PM_WAKEUP_SRC_RTC_WDAY)) != 0u)
        w |= VB_PM_WAKE_RTC;
    if ((raw & PM_WAKEUP_SRC_WKSEV) != 0u) {
        /* In STANDBY/DEEP WKSEV is a WLAN/system-event wake; in LIGHT_SLEEP
         * the SDK uses WKSEV as the fallback when no specific wake flag is
         * pending (e.g. a device IRQ), which cannot be classified. */
        if (mode != VB_PM_LIGHT_SLEEP) w |= VB_PM_WAKE_WIFI;
    }
    if (w == 0u) w = VB_PM_WAKE_UNKNOWN;
    return w;
}

static uint32_t standby_wake_caps(void)
{
    uint32_t caps = VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC;

#if PRJCONF_NET_EN
    /* WLAN wake needs the SDK WLAN stack and PM keep-alive (STANDBY only). */
    caps |= VB_PM_WAKE_WIFI;
#endif
    return caps;
}

static int pm_get_info(void *c, vb_pm_info_t *out)
{
    vb_xr872_pm_t *ctx = (vb_xr872_pm_t *)c;

    if (ctx == NULL || out == NULL) return VB_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    out->mode_caps = (1u << VB_PM_LIGHT_SLEEP) | (1u << VB_PM_STANDBY);
#if VB_PM_HW
    out->mode_caps |= (1u << VB_PM_DEEP_SLEEP);
#endif
    out->wake_caps[VB_PM_RUN] = 0u;
    out->wake_caps[VB_PM_LIGHT_SLEEP] = VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC;
    out->wake_caps[VB_PM_STANDBY] = standby_wake_caps();
    out->wake_caps[VB_PM_DEEP_SLEEP] = VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC;
    /* The SDK pm_init() consumes the hibernation boot argument in
     * SystemInit() before main() and the PRCM wake registers are not proven
     * to survive the power-down: a deep-sleep cold boot cannot be told apart
     * from a normal power-on yet (待样机验证). */
    out->boot_wake = 0u;
    return VB_OK;
}

static int timer_count_for(uint32_t timeout_ms, uint32_t *count_out)
{
    uint64_t count;

    if (timeout_ms < VB_PM_TIMER_MIN_MS) return VB_ERR_INVALID_ARG;
    count = (uint64_t)timeout_ms * (uint64_t)HAL_GetLFClock() / 1000u;
    if (count < (uint64_t)(32u * VB_PM_TIMER_MIN_MS) || count > 0x7FFFFFFFu)
        return VB_ERR_INVALID_ARG;
    *count_out = (uint32_t)count;
    return VB_OK;
}

static void configure_sources(vb_xr872_pm_t *ctx, uint32_t wake_mask,
                              uint32_t timeout_ms, int *rc_out)
{
    uint32_t i;
    uint32_t count = 0u;
    int rc;

    *rc_out = VB_OK;
    /* Full reconfiguration on every enter: never inherit the previous set. */
    (void)HAL_Wakeup_ClrTimer();
    for (i = 0u; i < WAKEUP_IO_MAX; i++) {
        HAL_Wakeup_ClrIO(i);
    }
    if ((wake_mask & VB_PM_WAKE_RTC) != 0u) {
        rc = timer_count_for(timeout_ms, &count);
        if (rc != VB_OK) { *rc_out = rc; return; }
        if (HAL_Wakeup_SetTimer(count) != 0) {
            *rc_out = VB_ERR_INVALID_ARG;
            return;
        }
    }
    if ((wake_mask & VB_PM_WAKE_GPIO) != 0u) {
        if (!ctx->gpio_usable) { *rc_out = VB_ERR_NOT_SUPPORTED; return; }
        /* TALK key is active low with an external pull-up: wake on falling
         * edge; debounce clock LFCLK, 2 cycles (16+1 datasheet encoding). */
        HAL_PRCM_SetWakeupDebClk0(0u);
        HAL_PRCM_SetWakeupIOxDebSrc(ctx->wake_io, 0u);
        HAL_PRCM_SetWakeupIOxDebounce(ctx->wake_io, 1u);
        HAL_Wakeup_SetIO(ctx->wake_io, WKUPIO_WK_MODE_FALLING_EDGE,
                         GPIO_PULL_UP);
    }
}

static void clear_sources(void)
{
    uint32_t i;

    (void)HAL_Wakeup_ClrTimer();
    for (i = 0u; i < WAKEUP_IO_MAX; i++) {
        HAL_Wakeup_ClrIO(i);
    }
}

static int pm_enter(void *c, vb_pm_mode_t mode, uint32_t wake_mask,
                    uint32_t timeout_ms, uint32_t *out_wake)
{
    vb_xr872_pm_t *ctx = (vb_xr872_pm_t *)c;
    vb_pm_info_t info;
    uint32_t raw;
    int rc;

    if (out_wake == NULL) return VB_ERR_INVALID_ARG;
    *out_wake = 0u;
    if (ctx == NULL || mode == VB_PM_RUN || mode >= VB_PM_MODE_MAX)
        return VB_ERR_INVALID_ARG;
    if (ctx->in_enter) return VB_ERR_BUSY;
    if (wake_mask == 0u || (wake_mask & ~VB_PM_WAKE_SELECTABLE) != 0u)
        return VB_ERR_INVALID_ARG;
    if (((wake_mask & VB_PM_WAKE_RTC) != 0u) != (timeout_ms != 0u))
        return VB_ERR_INVALID_ARG;

    (void)pm_get_info(ctx, &info);
    if ((info.mode_caps & (1u << (uint32_t)mode)) == 0u)
        return VB_ERR_NOT_SUPPORTED;
    if ((wake_mask & ~info.wake_caps[mode]) != 0u)
        return VB_ERR_NOT_SUPPORTED;
    if ((wake_mask & VB_PM_WAKE_WIFI) != 0u && !ctx->wlan_ps_armed)
        return VB_ERR_STATE; /* WLAN power-save keep-alive not armed */
    if ((wake_mask & VB_PM_WAKE_GPIO) != 0u && !ctx->gpio_usable)
        return VB_ERR_NOT_SUPPORTED;
    if ((wake_mask & VB_PM_WAKE_RTC) != 0u) {
        uint32_t count = 0u;

        rc = timer_count_for(timeout_ms, &count);
        if (rc != VB_OK) return rc; /* platform timer range */
    }

    ctx->in_enter = 1u;
    configure_sources(ctx, wake_mask, timeout_ms, &rc);
    if (rc != VB_OK) {
        clear_sources();
        ctx->in_enter = 0u;
        ctx->stats.enter_failures++;
        return rc;
    }
    ctx->stats.enters++;

#if VB_PM_HW
    {
        enum suspend_state_t st;
        GPIO_InitParam pa_out;
        GPIO_PinState pa_mute = (VB_BOARD_PA_ON_LEVEL != 0u) ? GPIO_PIN_LOW
                                                             : GPIO_PIN_HIGH;
        GPIO_PinState pa_before = HAL_GPIO_ReadPin(BOARD_PA_PORT, BOARD_PA_PIN);

        memset(&pa_out, 0, sizeof(pa_out));
        pa_out.mode = GPIOx_Pn_F1_OUTPUT;
        pa_out.driving = GPIO_DRIVING_LEVEL_1;
        pa_out.pull = GPIO_PULL_NONE;

        /* Sleep entry sequence: mute the PA first (analog silence before the
         * codec/DMA are suspended by the SDK pm_register_ops callbacks);
         * the snd_card suspend callback deinitialises the codec and DMA and
         * the resume callback reinitialises them. */
        (void)HAL_SndCard_SetMute(SND_CARD_0, AUDIO_OUT_DEV_SPK, AUDIO_MUTE);
        if (mode == VB_PM_LIGHT_SLEEP) {
            st = PM_MODE_SLEEP;
            /* keep UART0 alive as a device wake source in SLEEP only */
            (void)HAL_UART_SetBypassPmMode(BOARD_MAIN_UART_ID, PM_SUPPORT_SLEEP);
        } else if (mode == VB_PM_STANDBY) {
            st = PM_MODE_STANDBY;
        } else {
            st = PM_MODE_HIBERNATION;
        }
        rc = pm_enter_mode(st);
        if (mode == VB_PM_LIGHT_SLEEP)
            (void)HAL_UART_SetBypassPmMode(BOARD_MAIN_UART_ID, 0u);
        if (rc != 0) {
            /* Platform veto (device suspend failed): drop the wake sources
             * first, then restore the PA pinmux and its pre-sleep level so a
             * refused sleep does not leave the speaker muted. */
            clear_sources();
            HAL_GPIO_Init(BOARD_PA_PORT, BOARD_PA_PIN, &pa_out);
            HAL_GPIO_WritePin(BOARD_PA_PORT, BOARD_PA_PIN, pa_before);
            ctx->in_enter = 0u;
            ctx->stats.enter_failures++;
            VB_LOG(VB_LOG_ERROR, VB_PM_TAG, "pm_enter_mode(%d) failed: %d",
                   (int)st, rc);
            return VB_ERR_IO;
        }
        raw = HAL_Wakeup_GetEvent();
        /* Drop the wake sources first (HAL_Wakeup_ClrSrc already deinit'ed
         * the wake IO), then restore the pins: the PA pinmux was deinit'ed by
         * the sound card suspend callback, re-select the output function and
         * keep the PA muted (the next stream open re-enables it through the
         * sound card path); restore the TALK key as EINT input with the board
         * pull-up. */
        clear_sources();
        HAL_GPIO_Init(BOARD_PA_PORT, BOARD_PA_PIN, &pa_out);
        HAL_GPIO_WritePin(BOARD_PA_PORT, BOARD_PA_PIN, pa_mute);
        if ((wake_mask & VB_PM_WAKE_GPIO) != 0u && ctx->gpio_usable) {
            GPIO_InitParam in_cfg;

            memset(&in_cfg, 0, sizeof(in_cfg));
            in_cfg.mode = GPIOx_Pn_F6_EINT;
            in_cfg.driving = GPIO_DRIVING_LEVEL_1;
            in_cfg.pull = GPIO_PULL_UP;
            HAL_GPIO_Init((GPIO_Port)VB_BOARD_KEY_TALK_PORT,
                          (GPIO_Pin)VB_BOARD_KEY_TALK_PIN, &in_cfg);
        }
    }
#else
    {
        /* QEMU: no power domains, no wake IRQ model and no cold reset. The
         * register-bank PRCM cannot raise an interrupt, so calling
         * pm_enter_mode() (WFI with no wake source) would hang the vCPU;
         * this branch validates and arms the SDK wake state, then synthesises
         * the event the requested source produces. It still exercises the
         * full enter/return contract and the wake normalisation. */
        uint32_t ev = 0u;

        if ((wake_mask & VB_PM_WAKE_GPIO) != 0u) ev |= (1u << ctx->wake_io);
        if ((wake_mask & VB_PM_WAKE_RTC) != 0u) ev |= PM_WAKEUP_SRC_WKTIMER;
        if ((wake_mask & VB_PM_WAKE_WIFI) != 0u) ev |= PM_WAKEUP_SRC_WKSEV;
        HAL_Wakeup_SetEvent(ev);
        raw = HAL_Wakeup_GetEvent();
        clear_sources();
        (void)rc;
    }
#endif
    ctx->stats.last_event_raw = raw;
    ctx->in_enter = 0u;

    *out_wake = vb_xr872_pm_map_event(raw, mode);
    {
        uint32_t w = *out_wake;

        if ((w & VB_PM_WAKE_GPIO) != 0u) ctx->stats.wake_gpio++;
        if ((w & VB_PM_WAKE_RTC) != 0u) ctx->stats.wake_rtc++;
        if ((w & VB_PM_WAKE_WIFI) != 0u) ctx->stats.wake_wifi++;
        if ((w & ~VB_PM_WAKE_SELECTABLE) != 0u ||
            (w & VB_PM_WAKE_SELECTABLE) == 0u)
            ctx->stats.wake_unknown++;
    }
    return VB_OK;
}

static const vb_pm_ops_t g_xr872_pm_ops = {
    pm_get_info,
    pm_enter
};

#ifdef __CONFIG_OS_FREERTOS
#if !defined(__CONFIG_ROM_FREERTOS)
/* Tickless-idle gate: the SDK FreeRTOS port's weak vPortSuppressTicksAndSleep
 * stops SysTick and executes WFI from the idle task without consulting
 * vb_pm_sm. All sleep must go through vb_pm_sm -> ops->enter, so this strong
 * definition turns the automatic path into a no-op (the build uses the SDK's
 * FreeRTOS sources: __CONFIG_ROM_FREERTOS=n in qemu/fw/gcc/localconfig.mk). */
void vPortSuppressTicksAndSleep(TickType_t xExpectedIdleTime)
{
    (void)xExpectedIdleTime;
}
#endif
#endif
