/* xr872_pm.h — vb_pm_ops_t on the XR872 SDK PM core (pm_enter_mode + HAL_Wakeup).
 *
 * Mapping (see sdk/common/docs/pm_port_mapping.md):
 *   VB_PM_LIGHT_SLEEP -> PM_MODE_SLEEP       (CPU WFI, devices powered)
 *   VB_PM_STANDBY     -> PM_MODE_STANDBY     (CPU/devices off, SRAM retained)
 *   VB_PM_DEEP_SLEEP  -> PM_MODE_HIBERNATION (cold reset on wake, never returns)
 *
 * Wake sources configured per call (never inherited):
 *   GPIO -> board wake IO 3 = PA07 (TALK key, falling edge, pull-up) via
 *           HAL_Wakeup_SetIO; all other wake IOs are cleared
 *   RTC  -> wakeup timer via HAL_Wakeup_SetTimer(count_32k) with timeout_ms
 *   WIFI -> STANDBY only, hardware WLAN build only: requires the WLAN PS
 *           keep-alive to be armed (vb_xr872_pm_wlan_ps_armed)
 * Result mapping from HAL_Wakeup_GetEvent():
 *   WKIO0..9 -> GPIO, WKTIMER -> RTC, RTC_SEC/WDAY -> RTC,
 *   WKSEV -> WIFI (STANDBY/DEEP) or UNKNOWN (LIGHT: the SDK fallback for
 *   "no specific event" is a device IRQ that cannot be classified),
 *   DEVICES / 0 -> UNKNOWN.
 *
 * boot_wake is reported 0: the SDK pm_init() consumes the boot argument
 * (PM_MODE_MAGIC|HIBERNATION) in SystemInit before main() runs and the PRCM
 * wake registers are not proven to survive the hibernation power-down, so a
 * cold-boot source cannot be told apart from a normal power-on (待样机验证).
 *
 * Automatic sleep gating: xr872_pm.c defines the strong
 * vPortSuppressTicksAndSleep() no-op; the SDK FreeRTOS tickless path must be
 * built from source (__CONFIG_ROM_FREERTOS=n, see qemu/fw/gcc/localconfig.mk)
 * so this definition wins over the weak port.c copy. Idle never enters WFI
 * on its own; all sleeps go through vb_pm_sm -> ops->enter.
 *
 * QEMU builds: the machine does not model power domains or a cold reset, so
 * DEEP_SLEEP is not advertised (mode_caps) and the wake registers read back
 * as written; LIGHT/STANDBY return immediately (WFE is a yield), which still
 * exercises the enter/return contract and the wake normalisation.
 *
 * Context: one instance per firmware (caller-owned, firmware lifetime);
 * enter() is called on the owner task, never an ISR, and does not call OTA
 * or change Wi-Fi/audio state.
 */
#ifndef VB_XR872_PM_H
#define VB_XR872_PM_H

#include "vb_pm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vb_xr872_pm_stats {
    uint32_t enters;
    uint32_t enter_failures;
    uint32_t wake_gpio;
    uint32_t wake_rtc;
    uint32_t wake_wifi;
    uint32_t wake_unknown;
    uint32_t last_event_raw;   /* HAL_Wakeup_GetEvent() of the last wake */
} vb_xr872_pm_stats_t;

typedef struct vb_xr872_pm {
    uint8_t wake_io;           /* board wake IO index (3 = PA07 TALK) */
    uint8_t gpio_usable;       /* wake IO maps to the board TALK pin */
    uint8_t wlan_ps_armed;     /* WLAN power-save keep-alive is armed */
    uint8_t in_enter;
    vb_xr872_pm_stats_t stats;
} vb_xr872_pm_t;

/* Reset the context (no SDK calls). */
void vb_xr872_pm_init(vb_xr872_pm_t *ctx);
/* The vb_pm_ops_t view over this context (register as hooks.pm). */
const vb_pm_ops_t *vb_xr872_pm_ops(void);
void vb_xr872_pm_stats(const vb_xr872_pm_t *ctx, vb_xr872_pm_stats_t *stats);

/* Mark the WLAN PS keep-alive (wlan_set_ps_mode(netif, 1)) as armed; required
 * before enter(STANDBY, wake_mask with WIFI) is accepted. Returns VB_OK. */
int vb_xr872_pm_wlan_ps_armed(vb_xr872_pm_t *ctx, int armed);

/* Translate a raw HAL_Wakeup_GetEvent() bitmap into VB_PM_WAKE_* bits (the
 * mode disambiguates WKSEV: WLAN wake vs the LIGHT_SLEEP fallback). Exposed
 * for the host/guest self-tests. */
uint32_t vb_xr872_pm_map_event(uint32_t raw, vb_pm_mode_t mode);

#ifdef __cplusplus
}
#endif

#endif /* VB_XR872_PM_H */
