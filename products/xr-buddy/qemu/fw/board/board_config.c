/*
 * Copyright (C) 2017 XRADIO TECHNOLOGY CO., LTD. All rights reserved.
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions
 *  are met:
 *    1. Redistributions of source code must retain the above copyright
 *       notice, this list of conditions and the following disclaimer.
 *    2. Redistributions in binary form must reproduce the above copyright
 *       notice, this list of conditions and the following disclaimer in the
 *       documentation and/or other materials provided with the
 *       distribution.
 *    3. Neither the name of XRADIO TECHNOLOGY CO., LTD. nor the names of
 *       its contributors may be used to endorse or promote products derived
 *       from this software without specific prior written permission.
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 *  "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 *  LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 *  A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 *  OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 *  SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 *  LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 *  DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 *  THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 *  (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 *  OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */


/*
 * Board configuration of the QEMU "xr872" machine: UART0 as console, the
 * flash behind the machine's flash controller, and the internal codec with
 * the PA switch of the XR872_EVB_AI board. Derived from the SDK's
 * xr872_evb_ai board; everything the machine does not model (SD card,
 * buttons, camera, external codecs) is left out.
 */

#include <string.h>
#include "common/board/board_debug.h"
#include "common/board/board_common.h"
#include "board_config.h"
#include "driver/chip/hal_snd_card.h"

/* Note: Default SWD pins are multiplexing with flash pins.
 *       Using/Enabling SWD may cause flash read/write error.
 */
#define BOARD_SWD_EN	PRJCONF_SWD_EN

static const GPIO_PinMuxParam g_pinmux_uart0[] = {
	{ GPIO_PORT_B, GPIO_PIN_0,  { GPIOB_P0_F2_UART0_TX,   GPIO_DRIVING_LEVEL_1, GPIO_PULL_UP } }, /* TX */
	{ GPIO_PORT_B, GPIO_PIN_1,  { GPIOB_P1_F2_UART0_RX,   GPIO_DRIVING_LEVEL_1, GPIO_PULL_UP } }, /* RX */
};

static const GPIO_PinMuxParam g_pinmux_flashc[] = {
	{ GPIO_PORT_B, GPIO_PIN_4,  { GPIOB_P4_F5_FLASH_MOSI, GPIO_DRIVING_LEVEL_3, GPIO_PULL_NONE } },
	{ GPIO_PORT_B, GPIO_PIN_5,  { GPIOB_P5_F5_FLASH_MISO, GPIO_DRIVING_LEVEL_3, GPIO_PULL_NONE } },
	{ GPIO_PORT_B, GPIO_PIN_6,  { GPIOB_P6_F5_FLASH_CS,   GPIO_DRIVING_LEVEL_3, GPIO_PULL_UP   } },
	{ GPIO_PORT_B, GPIO_PIN_7,  { GPIOB_P7_F5_FLASH_CLK,  GPIO_DRIVING_LEVEL_3, GPIO_PULL_NONE } },
#if (!BOARD_SWD_EN)
	{ GPIO_PORT_B, GPIO_PIN_2,  { GPIOB_P2_F5_FLASH_WP,   GPIO_DRIVING_LEVEL_3, GPIO_PULL_UP   } },
	{ GPIO_PORT_B, GPIO_PIN_3,  { GPIOB_P3_F5_FLASH_HOLD, GPIO_DRIVING_LEVEL_3, GPIO_PULL_UP   } },
#endif
};

/* flash */
static const FlashBoardCfg g_flash_cfg[] = {
	{
		.type = FLASH_DRV_FLASHC,
		.mode = FLASH_READ_DUAL_O_MODE,
		.flashc.clk = (96 * 1000 * 1000),
	},
};

#define BOARD_PA_PORT           	GPIO_PORT_A
#define BOARD_PA_PIN            	GPIO_PIN_23
#define BOARD_PA_ON_DELAY_BEFORE	5
#define BOARD_PA_ON_DELAY_AFTER		100

__xip_rodata
static const GPIO_PinMuxParam g_pinmux_pa_switch[] = {
	{ BOARD_PA_PORT, BOARD_PA_PIN, { GPIOx_Pn_F1_OUTPUT,   GPIO_DRIVING_LEVEL_1, GPIO_PULL_NONE } },
};

__xip_rodata
static const Pa_Switch_Ctl pa_switch_ctl = {
	.on_state  = GPIO_PIN_HIGH,
	.on_delay_before = BOARD_PA_ON_DELAY_BEFORE,
	.on_delay_after  = BOARD_PA_ON_DELAY_AFTER,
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
	.codec_pllclk_src = 0,	//xradio_internal_codec not use
	.codec_pll_freq_in = 0,	//xradio_internal_codec not use
	.i2s_fmt = 0,			//xradio_internal_codec not use
};
#endif

#if PRJCONF_I2S_NULL_SOUNDCARD_EN
__xip_rodata const static struct snd_card_board_config xradio_i2s_null_snd_card = {
	.card_num = SND_CARD_3,
	.card_name = HAL_SND_CARD_NAME(XRADIO_CODEC_NULL_NAME, SND_CARD_SUFFIX),
	.codec_link = XRADIO_CODEC_NULL,
	.platform_link = XRADIO_PLATFORM_I2S,

	.pa_switch_ctl = NULL,

	.codec_sysclk_src = 0,
	.codec_pllclk_src = 0,
	.codec_pll_freq_in = 0,
	.i2s_fmt = DAIFMT_CBS_CFS | DAIFMT_I2S | DAIFMT_NB_NF,
};
#endif

const static struct snd_card_board_config *snd_cards_board_cfg[] = {
#if PRJCONF_INTERNAL_SOUNDCARD_EN
	&xradio_internal_codec_snd_card,
#endif
#if PRJCONF_I2S_NULL_SOUNDCARD_EN
	&xradio_i2s_null_snd_card,
#endif
};

/*
 * Override the SDK's weak board_soundcard_init(): the SDK copy is built
 * into the scratch tree's board.o with its own snapshot of prj_config.h,
 * so registering the I2S platform here keeps the firmware self-contained
 * and independent of when the SDK libraries were last built.
 */
HAL_Status board_soundcard_init(void)
{
#if PRJCONF_INTERNAL_SOUNDCARD_EN
	HAL_SndCard_CodecRegisterInternal();
#endif
#if PRJCONF_PLATFORM_I2S_EN
	HAL_SndCard_PlatformRegisterI2S();
#endif
	HAL_SndCard_Register();
	return HAL_OK;
}

struct board_pinmux_info {
	const GPIO_PinMuxParam *pinmux;
	uint32_t count;
};

#define BOARD_PINMUX_INFO_MAX	2

static HAL_Status board_get_pinmux_info(uint32_t major, uint32_t minor, uint32_t param,
                                        struct board_pinmux_info info[])
{
	HAL_Status ret = HAL_OK;

	switch (major) {
	case HAL_DEV_MAJOR_UART:
		if (minor == UART0_ID) {
			info[0].pinmux = g_pinmux_uart0;
			info[0].count = HAL_ARRAY_SIZE(g_pinmux_uart0);
		} else {
			ret = HAL_INVALID;
		}
		break;
	case HAL_DEV_MAJOR_FLASHC:
		info[0].pinmux = g_pinmux_flashc;
		info[0].count = HAL_ARRAY_SIZE(g_pinmux_flashc);
		break;
	case HAL_DEV_MAJOR_AUDIO_CODEC:
		info[0].pinmux = pa_switch_ctl.pin_param;
		info[0].count = pa_switch_ctl.pin_param_cnt;
		break;
	default:
		BOARD_ERR("unknow major %u\n", major);
		ret = HAL_INVALID;
	}

	return ret;
}

static HAL_Status board_get_cfg(uint32_t major, uint32_t minor, uint32_t param)
{
	uint8_t i;
	HAL_Status ret = HAL_OK;

	switch (major) {
	case HAL_DEV_MAJOR_FLASH:
		if (minor <= (sizeof(g_flash_cfg) / sizeof(FlashBoardCfg)))
			*((FlashBoardCfg **)param) = (FlashBoardCfg *)&g_flash_cfg[minor];
		else
			*((FlashBoardCfg **)param) = NULL;
		break;
	case HAL_DEV_MAJOR_AUDIO_CODEC:
		for(i=0; i<HAL_ARRAY_SIZE(snd_cards_board_cfg); i++){
			if(snd_cards_board_cfg[i]->card_num == minor){
				*((const struct snd_card_board_config **)param) = snd_cards_board_cfg[i];
			}
		}
		break;
	default:
		BOARD_ERR("unknow major %u\n", major);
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
		if (major == HAL_DEV_MAJOR_FLASHC && req == HAL_BIR_PINMUX_DEINIT) {
#ifdef __CONFIG_PM
			for (i = 0; i < BOARD_PINMUX_INFO_MAX; ++i) {
				if (info[i].pinmux != NULL && info[i].count != 0) {
					board_flash_pinmux_deinit(info[i].pinmux, info[i].count);
				} else {
					break;
				}
			}
#endif
		} else {
			for (i = 0; i < BOARD_PINMUX_INFO_MAX; ++i) {
				if (info[i].pinmux != NULL && info[i].count != 0) {
					board_pinmux_cfg(req, info[i].pinmux, info[i].count);
				} else {
					break;
				}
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
		BOARD_ERR("req %d not suppport\n", req);
		ret = HAL_INVALID;
		break;
	}

	if (ret != HAL_OK) {
		BOARD_ERR("req %d, param0 %#x, param1 %#x, ret %d\n", req, param0, param1, ret);
	}

	return ret;
}
