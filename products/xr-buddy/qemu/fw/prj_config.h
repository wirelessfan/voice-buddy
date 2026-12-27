/*
 * voice-buddy xr-buddy QEMU bring-up firmware: project configuration.
 *
 * Values not set here come from the SDK defaults in
 * project/common/prj_conf_opt.h. The changes against those defaults keep the
 * image small enough for the non-XIP build (everything in 412 KB SRAM) and
 * leave out every device the QEMU machine does not model.
 */
#ifndef _PRJ_CONFIG_H_
#define _PRJ_CONFIG_H_

/* stack size for IRQ service */
#define PRJCONF_MSP_STACK_SIZE          (1 * 1024)

/* main thread priority */
#define PRJCONF_MAIN_THREAD_PRIO        OS_THREAD_PRIO_APP

/* main thread stack size */
#ifdef VB_APP_VOICE
/* the voice app owner loop keeps a 320-byte frame buffer, the pipe call
 * stack and printf; the cloud/TLS work runs in its own worker task */
#define PRJCONF_MAIN_THREAD_STACK_SIZE  (6 * 1024)
#else
#define PRJCONF_MAIN_THREAD_STACK_SIZE  (2 * 1024)
#endif

/* image flash ID */
#define PRJCONF_IMG_FLASH               0

/* image start address, including bootloader */
#define PRJCONF_IMG_ADDR                0x00000000

/* save sysinfo to flash or not: yes, it exercises the flash write path */
#define PRJCONF_SYSINFO_SAVE_TO_FLASH   1

#if PRJCONF_SYSINFO_SAVE_TO_FLASH

/* sysinfo flash ID */
#define PRJCONF_SYSINFO_FLASH           0

/* sysinfo start address */
#define PRJCONF_SYSINFO_ADDR            ((1024 - 4) * 1024)

/* sysinfo size */
#define PRJCONF_SYSINFO_SIZE            (4 * 1024)

/* enable/disable checking whether sysinfo is overlap with image */
#define PRJCONF_SYSINFO_CHECK_OVERLAP   1

#endif /* PRJCONF_SYSINFO_SAVE_TO_FLASH */

/* watchdog enable/disable: not modelled by the QEMU machine */
#define PRJCONF_WDG_EN                  0

/* uart enable/disable */
#define PRJCONF_UART_EN                 1

/* h/w crypto engine enable/disable: not modelled by the QEMU machine */
#define PRJCONF_CE_EN                   0

/* spi enable/disable */
#define PRJCONF_SPI_EN                  0

/* mmc enable/disable */
#define PRJCONF_MMC_EN                  0

/* Xradio internal codec sound card enable/disable */
#define PRJCONF_INTERNAL_SOUNDCARD_EN   1

/* AC107 sound card enable/disable */
#define PRJCONF_AC107_SOUNDCARD_EN      0

/* I2S null sound card (SND_CARD_3): exercises the I2S platform driver */
#define PRJCONF_I2S_NULL_SOUNDCARD_EN   1

/* console enable/disable: the test is the only user of the UART */
#define PRJCONF_CONSOLE_EN              0

/* app pm mode enable/disable: keep the tick source simple */
#define PRJCONF_PM_EN                   0

/* network and wlan enable/disable: 0 for every QEMU app. The virtual WIFIC
 * port (port/qemu/wific.c) starts lwIP itself; enabling the SDK WLAN stack
 * would pull the real RF driver into the image and overflow SRAM. */
#define PRJCONF_NET_EN                  0

/* sys ctrl thread: it only serves console commands */
#define PRJCONF_SYS_CTRL_EN             0

#endif /* _PRJ_CONFIG_H_ */
