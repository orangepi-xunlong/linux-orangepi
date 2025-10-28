/*
 * Copyright (c) 2025 HiSilicon (Shanghai) Technologies Co., Ltd.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see
 * <https://www.gnu.org/licenses/>.
 */

/* Host controller CRG */
#define EMMC_CRG_CLK_OFS        0x5e0

/* Host reset bits */
#define MMC_SRST_REQ        BIT(16)
#define MMC_RX_SRST_REQ     BIT(17)
#define MMC_TX_SRST_REQ     BIT(18)
#define CRG_SRST_REQ        (MMC_SRST_REQ | MMC_RX_SRST_REQ | MMC_TX_SRST_REQ)

/* Host clock bits */
#define CRG_CKEN                BIT(0)
#define CRG_AHB_CKEN            BIT(1)
#define CRG_CLK_EN_MASK         (CRG_CKEN | CRG_AHB_CKEN)

#define EMMC_DLL_RST_OFS        0x5e4
#define CRG_DLL_SRST_REQ        BIT(1)

/* DRV DLL OFS */
#define EMMC_DRV_DLL_OFS        0x5e8
#define CRG_DRV_PHASE_SHIFT     15
#define CRG_DRV_PHASE_MASK      (0x1F << CRG_DRV_PHASE_SHIFT)

#define EMMC_DLL_STA_OFS        0x5f8
#define CRG_P4_DLL_LOCKED       BIT(9)
#define CRG_DS_DLL_READY        BIT(10)
#define CRG_SAM_DLL_READY       BIT(12)

#define DRV_STR_SHIFT           4
#define DRV_STR_MASK_GPIO       (0xf << DRV_STR_SHIFT)
#define SR_STR_SHIFT            8
#define SR_STR_MASK_GPIO        (0x1 << SR_STR_SHIFT)

/* EMMC GPIO register offset */
#define EMMC_DQS_GPIO_OFS       0xC00
#define EMMC_CLK_GPIO_OFS       0xC04
#define EMMC_CMD_GPIO_OFS       0xC08
#define EMMC_D0_GPIO_OFS        0xC0C
#define EMMC_D1_GPIO_OFS        0xC10
#define EMMC_D2_GPIO_OFS        0xC14
#define EMMC_D3_GPIO_OFS        0xC18
#define EMMC_D4_GPIO_OFS        0xC1C
#define EMMC_D5_GPIO_OFS        0xC20
#define EMMC_D6_GPIO_OFS        0xC24
#define EMMC_D7_GPIO_OFS        0xC28
#define EMMC_RSTN_GPIO_OFS      0xC2C

#include "sdhci_nebula.h"
#include "platform_priv.h"

static const nebula_crg_mask g_crg_mask = NEBULA_CRG_MASK_DESC;

/* eMMC GPIO fixed timing parameter */
static nebula_timing g_mmc_gpio_timing[] = {
	[MMC_TIMING_LEGACY] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0xE, 0x0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0xF, 0x0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0xE, 0x0),
		fixed_drv_samp_phase(0x10, 0x0),
	},
	[MMC_TIMING_MMC_HS] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0xE, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0xE, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0xE, 0x1),
		fixed_drv_samp_phase(0x10, 0x4),
	},
	[MMC_TIMING_MMC_DDR52] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0xE, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0xE, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0xE, 0x1),
		fixed_drv_samp_phase(0x8, 0x8),
	},
	[MMC_TIMING_MMC_HS200] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x6, 0x0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0xC, 0x0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0xC, 0x0),
		fixed_drv_phase_only(0x15),
	},
	[MMC_TIMING_MMC_HS400] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0xB, 0x0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x9, 0x0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x9, 0x0),
		.timing[IO_TYPE_DQS] = fixed_gpio_drv(0xF, 0x1),
		fixed_drv_phase_only(0x5),
	}
};

static const nebula_info g_mmc_gpio_info = \
	nebula_emmc_info_desc(g_mmc_gpio_timing);

int plat_host_pre_init(struct platform_device *pdev,
		struct sdhci_host *host)
{
	struct sdhci_nebula *nebula = nebula_priv(host);

	nebula->mask = &g_crg_mask;
	if (nebula->devid == MMC_DEV_TYPE_MMC_0) {
		nebula->info = &g_mmc_gpio_info;
	}

	return ERET_SUCCESS;
}

void plat_caps_quirks_init(struct sdhci_host *host)
{
	plat_comm_caps_quirks_init(host);
}
