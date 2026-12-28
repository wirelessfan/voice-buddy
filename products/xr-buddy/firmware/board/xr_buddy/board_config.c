/*
 * board_config.c — XR-BUDDY board (XR872AT, EVT V2 / DBG or PROD).
 *
 * The SDK's project/common/board/board.c and platform_init() ask board_ioctl()
 * for pinmux, clock and snd-card config.  This file answers those requests
 * from the numeric facts frozen in products/xr-buddy/config/board_resources.h
 * (single source for pins/clocks) and board_dbg.h / board_prod.h (per-profile
 * interface differences).
 *
 * Differences against the SDK's xr872_evb_ai board (source of the reference):
 *   - PA enable moved from PA23 to PA15 (report.md §3.1); PA23 is TEST_PD and
 *     is never configured or driven by this file.
 *   - SWD disabled by default: PB02/PB03 stay QSPI IO2/IO3 (report.md §3.2).
 *   - I2C0 (J7: PA19/PA20) pinmux provided for the expansion header.
 *   - No SD, camera, IR, matrix key or external codec.
 *
 * Untested on silicon: everything in this file is compiled/linked against the
 * SDK HAL and the values come from the board review, but reset levels, pinmux
 * conflicts and the Codec/PA timing still need the EVT V2 sample (待样机验证).
 */
#include <string.h>
#include "common/board/board_debug.h"
#include "common/board/board_common.h"
#include "board_config.h"
#include "driver/chip/hal_snd_card.h"

#define BOARD_SWD_EN	VB_BOARD_SWD_ENABLED

/* The crystal is a board fact (board_dbg.h / board_prod.h); the SDK's
 * __CONFIG_HOSC_TYPE must be the same value or the clock init uses the wrong
 * PLL. firmware/gcc/Makefile sets it from VB_BOARD; a mismatch stops here. */
#if defined(__CONFIG_HOSC_TYPE) && (__CONFIG_HOSC_TYPE != VB_BOARD_HOSC_TYPE)
#error "SDK __CONFIG_HOSC_TYPE does not match the board profile (use VB_BOARD=dbg|prod|evb or pass the matching __CONFIG_HOSC_TYPE)"
#endif

/* UART0: console and flash download (J6, PB00 TX / PB01 RX) */
static const GPIO_PinMuxParam g_pinmux_uart0[] = {
	{ (GPIO_Port)VB_BOARD_UART_TX_PORT, (GPIO_Pin)VB_BOARD_UART_TX_PIN,
	  { GPIOB_P0_F2_UART0_TX, GPIO_DRIVING_LEVEL_1, GPIO_PULL_UP } },
	{ (GPIO_Port)VB_BOARD_UART_RX_PORT, (GPIO_Pin)VB_BOARD_UART_RX_PIN,
	  { GPIOB_P1_F2_UART0_RX, GPIO_DRIVING_LEVEL_1, GPIO_PULL_UP } },
};

/* QSPI flash: PB02/PB03 are IO2/IO3 when SWD is off (report.md §3.2) */
static const GPIO_PinMuxParam g_pinmux_flashc[] = {
	{ GPIO_PORT_B, GPIO_PIN_4, { GPIOB_P4_F5_FLASH_MOSI, GPIO_DRIVING_LEVEL_3, GPIO_PULL_NONE } },
	{ GPIO_PORT_B, GPIO_PIN_5, { GPIOB_P5_F5_FLASH_MISO, GPIO_DRIVING_LEVEL_3, GPIO_PULL_NONE } },
	{ GPIO_PORT_B, GPIO_PIN_6, { GPIOB_P6_F5_FLASH_CS,   GPIO_DRIVING_LEVEL_3, GPIO_PULL_UP   } },
	{ GPIO_PORT_B, GPIO_PIN_7, { GPIOB_P7_F5_FLASH_CLK,  GPIO_DRIVING_LEVEL_3, GPIO_PULL_NONE } },
#if (!BOARD_SWD_EN)
	{ GPIO_PORT_B, GPIO_PIN_2, { GPIOB_P2_F5_FLASH_WP,   GPIO_DRIVING_LEVEL_3, GPIO_PULL_UP   } },
	{ GPIO_PORT_B, GPIO_PIN_3, { GPIOB_P3_F5_FLASH_HOLD, GPIO_DRIVING_LEVEL_3, GPIO_PULL_UP   } },
#endif
};

/* Flash: W25Q64JVSSIQ (0xEF4017). Follows the EVB reference (Dual-O at 96 MHz)
 * for initial bring-up; switching to 4-line QSPI (board_resources.h) and
 * verifying the flash clock eye / XIP stability are sample-validation items. */
static const FlashBoardCfg g_flash_cfg[] = {
	{
		.type = FLASH_DRV_FLASHC,
		.mode = FLASH_READ_DUAL_O_MODE,
		.flashc.clk = (96 * 1000 * 1000),
	},
};

/* Expansion header J7: I2C0 on PA19/PA20 (no on-board pull-ups; the SDK
 * enables the chip pull-ups here so an external module without them works). */
static const GPIO_PinMuxParam g_pinmux_i2c0[] = {
	{ (GPIO_Port)VB_BOARD_I2C0_SCL_PORT, (GPIO_Pin)VB_BOARD_I2C0_SCL_PIN,
	  { GPIOA_P19_F3_I2C0_SCL, GPIO_DRIVING_LEVEL_1, GPIO_PULL_UP } },
	{ (GPIO_Port)VB_BOARD_I2C0_SDA_PORT, (GPIO_Pin)VB_BOARD_I2C0_SDA_PIN,
	  { GPIOA_P20_F3_I2C0_SDA, GPIO_DRIVING_LEVEL_1, GPIO_PULL_UP } },
};

/* PA enable: AMP_EN = PA15, active high, hardware 100k pull-down keeps the PA
 * off until snd_pcm_open(PCM_OUT) drives it (PAM8302A). PA23 stays untouched. */
__xip_rodata
static const GPIO_PinMuxParam g_pinmux_pa_switch[] = {
	{ (GPIO_Port)VB_BOARD_PA_PORT, (GPIO_Pin)VB_BOARD_PA_PIN,
	  { GPIOx_Pn_F1_OUTPUT, GPIO_DRIVING_LEVEL_1, GPIO_PULL_NONE } },
};

__xip_rodata
static const Pa_Switch_Ctl pa_switch_ctl = {
	.on_state  = GPIO_PIN_HIGH,
	.on_delay_before = VB_BOARD_PA_ON_DELAY_MS,
	.on_delay_after  = VB_BOARD_PA_OFF_DELAY_MS,
	.pin_param = g_pinmux_pa_switch,
	.pin_param_cnt = HAL_ARRAY_SIZE(g_pinmux_pa_switch),
};

#if PRJCONF_INTERNAL_SOUNDCARD_EN
__xip_rodata const static struct snd_card_board_config xradio_internal_codec_snd_card = {
	.card_num = SND_CARD_0,
	.card_name = HAL_SND_CARD_NAME(XRADIO_INTERNAL_CODEC_NAME, SND_CARD_SUFFIX),
	.codec_link = XRADIO_CODEC_INTERNAL,
	.platform_link = XRADIO_PLATFORM_NULL,

	.pa_switch_ctl = &pa_switch_ctl,

	.codec_sysclk_src = SYSCLK_SRC_PLL,
	.codec_pllclk_src = 0,
	.codec_pll_freq_in = 0,
	.i2s_fmt = 0,
};
#endif

const static struct snd_card_board_config *snd_cards_board_cfg[] = {
#if PRJCONF_INTERNAL_SOUNDCARD_EN
	&xradio_internal_codec_snd_card,
#endif
};

struct board_pinmux_info {
	const GPIO_PinMuxParam *pinmux;
	uint32_t count;
};

#define BOARD_PINMUX_INFO_MAX	2

static HAL_Status board_get_pinmux_info(uint32_t major, uint32_t minor, uint32_t param,
                                        struct board_pinmux_info info[])
{
	HAL_Status ret = HAL_OK;

	(void)param;
	switch (major) {
	case HAL_DEV_MAJOR_UART:
		if (minor == UART0_ID) {
			info[0].pinmux = g_pinmux_uart0;
			info[0].count = HAL_ARRAY_SIZE(g_pinmux_uart0);
		} else {
			ret = HAL_INVALID;
		}
		break;
	case HAL_DEV_MAJOR_I2C:
		if (minor == I2C0_ID) {
			info[0].pinmux = g_pinmux_i2c0;
			info[0].count = HAL_ARRAY_SIZE(g_pinmux_i2c0);
		} else {
			ret = HAL_INVALID;
		}
		break;
	case HAL_DEV_MAJOR_FLASHC:
		if (board_get_flashc_sip_pinmux_cfg(&info[0].pinmux,
		                                    &info[0].count) != HAL_OK) {
			info[0].pinmux = g_pinmux_flashc;
			info[0].count = HAL_ARRAY_SIZE(g_pinmux_flashc);
		}
		break;
	case HAL_DEV_MAJOR_AUDIO_CODEC:
		info[0].pinmux = pa_switch_ctl.pin_param;
		info[0].count = pa_switch_ctl.pin_param_cnt;
		break;
#if BOARD_SWD_EN
	case HAL_DEV_MAJOR_SWD:
		/* SWD shares PB02/PB03 with the QSPI IO2/IO3: enabling it here makes
		 * flash access fail (report.md §3.2). BOARD_SWD_EN is 0 for EVT V2. */
		ret = HAL_INVALID;
		break;
#endif
	default:
		BOARD_ERR("unknown major %u\n", major);
		ret = HAL_INVALID;
	}

	return ret;
}

static HAL_Status board_get_cfg(uint32_t major, uint32_t minor, uint32_t param)
{
	uint32_t i;
	HAL_Status ret = HAL_OK;

	switch (major) {
	case HAL_DEV_MAJOR_FLASH:
		if (minor < HAL_ARRAY_SIZE(g_flash_cfg))
			*((FlashBoardCfg **)param) = (FlashBoardCfg *)&g_flash_cfg[minor];
		else {
			*((FlashBoardCfg **)param) = NULL;
			ret = HAL_INVALID;
		}
		break;
	case HAL_DEV_MAJOR_AUDIO_CODEC:
		*((const struct snd_card_board_config **)param) = NULL;
		ret = HAL_INVALID;
		for (i = 0; i < HAL_ARRAY_SIZE(snd_cards_board_cfg); i++) {
			if (snd_cards_board_cfg[i]->card_num == minor) {
				*((const struct snd_card_board_config **)param) = snd_cards_board_cfg[i];
				ret = HAL_OK;
				break;
			}
		}
		break;
	default:
		BOARD_ERR("unknown major %u\n", major);
		ret = HAL_INVALID;
	}

	return ret;
}

#ifdef __CONFIG_PM
void board_flash_pinmux_deinit(const GPIO_PinMuxParam *pinmux, uint32_t count)
{
	uint32_t i;

	for (i = 0; i < count; ++i) {
		/* reset driving and mode, but keep pull to avoid current leakage */
		HAL_GPIO_SetDriving(pinmux[i].port, pinmux[i].pin, GPIO_DRIVING_LEVEL_1);
		HAL_GPIO_SetMode(pinmux[i].port, pinmux[i].pin, GPIOx_Pn_F7_DISABLE);
	}
}
#endif

HAL_Status board_ioctl(HAL_BoardIoctlReq req, uint32_t param0, uint32_t param1)
{
	HAL_Status ret = HAL_OK;
	uint32_t major, minor, i;
	struct board_pinmux_info info[BOARD_PINMUX_INFO_MAX];

	switch (req) {
	case HAL_BIR_PINMUX_INIT:
	case HAL_BIR_PINMUX_DEINIT:
		memset(info, 0, sizeof(info));
		major = HAL_DEV_MAJOR((HAL_Dev_t)param0);
		minor = HAL_DEV_MINOR((HAL_Dev_t)param0);
		ret = board_get_pinmux_info(major, minor, param1, info);
#ifdef __CONFIG_PM
		if (ret == HAL_OK && major == HAL_DEV_MAJOR_FLASHC &&
		    req == HAL_BIR_PINMUX_DEINIT) {
			for (i = 0; i < BOARD_PINMUX_INFO_MAX; ++i) {
				if (info[i].pinmux != NULL && info[i].count != 0)
					board_flash_pinmux_deinit(info[i].pinmux, info[i].count);
				else
					break;
			}
			break;
		}
#endif
		if (ret == HAL_OK) {
			for (i = 0; i < BOARD_PINMUX_INFO_MAX; ++i) {
				if (info[i].pinmux != NULL && info[i].count != 0)
					board_pinmux_cfg(req, info[i].pinmux, info[i].count);
				else
					break;
			}
		}
		break;
	case HAL_BIR_CHIP_CLOCK_INIT:
		board_chip_clock_init();
		break;
	case HAL_BIR_GET_CFG:
		major = HAL_DEV_MAJOR((HAL_Dev_t)param0);
		minor = HAL_DEV_MINOR((HAL_Dev_t)param0);
		ret = board_get_cfg(major, minor, param1);
		break;
	default:
		BOARD_ERR("req %d not supported\n", req);
		ret = HAL_INVALID;
		break;
	}

	if (ret != HAL_OK) {
		BOARD_ERR("req %d, param0 %#x, param1 %#x, ret %d\n", req, param0, param1, ret);
	}

	return ret;
}
