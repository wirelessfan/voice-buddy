#ifndef VB_XR872_HW_PRJ_CONFIG_H
#define VB_XR872_HW_PRJ_CONFIG_H
#define PRJCONF_MSP_STACK_SIZE 1024
#define PRJCONF_MAIN_THREAD_PRIO OS_THREAD_PRIO_APP
#ifdef VB_APP_VOICE
#define PRJCONF_MAIN_THREAD_STACK_SIZE 6144
#else
#define PRJCONF_MAIN_THREAD_STACK_SIZE 4096
#endif
#define PRJCONF_IMG_FLASH 0
#define PRJCONF_IMG_ADDR 0
#define PRJCONF_SYSINFO_SAVE_TO_FLASH 0
#define PRJCONF_WDG_EN 0
#define PRJCONF_UART_EN 1
#define PRJCONF_CE_EN 0
#define PRJCONF_SPI_EN 0
#define PRJCONF_MMC_EN 0
#ifdef VB_APP_VOICE
/* The voice app uses the built-in codec sound card (snd_pcm on the internal
 * ADC/DAC); board_config.c registers the card only when this is enabled. */
#define PRJCONF_INTERNAL_SOUNDCARD_EN 1
#else
#define PRJCONF_INTERNAL_SOUNDCARD_EN 0
#endif
#define PRJCONF_AC107_SOUNDCARD_EN 0
#define PRJCONF_I2S_NULL_SOUNDCARD_EN 0
#define PRJCONF_CONSOLE_EN 0
#define PRJCONF_PM_EN 0
#ifdef VB_APP_BRINGUP
/* Board bring-up app (VB_APP=bringup): no network stack, WDG driven by the
 * board helper (PRJCONF_WDG_EN stays 0 so platform_init does not own it). */
#define PRJCONF_NET_EN 0
#define PRJCONF_SYS_CTRL_EN 0
#else
#define PRJCONF_NET_EN 1
#define PRJCONF_SYS_CTRL_EN 1
#endif
#endif
