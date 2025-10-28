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
#include <linux/regmap.h>

#include "sdhci.h"

/* Host controller CRG */
#define EMMC_CRG_CLK_OFS            0x80c
#define SDIO0_CRG_CLK_OFS           0x7ec
#define CRG_SRST_REQ                (BIT(1) | BIT(3) | BIT(5))
#define CRG_CLK_EN_MASK             (BIT(0) | BIT(2) | BIT(4))
#define CRG_CLK_BIT_OFS             11
#define CRG_CLK_SEL_MASK            (0x7 << CRG_CLK_BIT_OFS)

/* Host dll reset register */
#define EMMC_DLL_RST_OFS            0x7f4
#define SDIO0_DLL_RST_OFS           0x7d4
#define CRG_DLL_SRST_REQ            BIT(1)

/* Host dll phase register */
#define EMMC_DRV_DLL_OFS            0x7f8
#define SDIO0_DRV_DLL_OFS           0x7d8
#define CRG_DRV_PHASE_SHIFT         15
#define CRG_DRV_PHASE_MASK          (0x1f << CRG_DRV_PHASE_SHIFT)

/* Host dll state register */
#define EMMC_DLL_STA_OFS            0x808
#define SDIO0_DLL_STA_OFS           0x7e8
#define CRG_P4_DLL_LOCKED           BIT(9)
#define CRG_DS_DLL_READY            BIT(10)
#define CRG_SAM_DLL_READY           BIT(12)

/* Host drv cap config */
#define DRV_STR_SHIFT               4
#define DRV_STR_MASK_GPIO           (0xf << DRV_STR_SHIFT)
#define SR_STR_SHIFT                10
#define SR_STR_MASK_GPIO            (0x1 << SR_STR_SHIFT)

/* EMMC IO register offset */
#define EMMC_CLK_GPIO_OFS           0x50
#define EMMC_CMD_GPIO_OFS           0x54
#define EMMC_RSTN_GPIO_OFS          0x68
#define EMMC_DQS_GPIO_OFS           0x58
#define EMMC_D0_GPIO_OFS            0x30
#define EMMC_D1_GPIO_OFS            0x34
#define EMMC_D2_GPIO_OFS            0x38
#define EMMC_D3_GPIO_OFS            0x3c
#define EMMC_D4_GPIO_OFS            0x40
#define EMMC_D5_GPIO_OFS            0x44
#define EMMC_D6_GPIO_OFS            0x48
#define EMMC_D7_GPIO_OFS            0x4c

/* SDIO0 IO register offset */
#define SDIO0_DETECT_OFS            0x14
#define SDIO0_PWEN_OFS              0x10
#define SDIO0_CLK_OFS               0x18
#define SDIO0_CMD_OFS               0x1c
#define SDIO0_D0_OFS                0x20
#define SDIO0_D1_OFS                0x24
#define SDIO0_D2_OFS                0x28
#define SDIO0_D3_OFS                0x2c

#include "sdhci_nebula.h"
#include "platform_priv.h"
#include "platform_timing.h"

static const nebula_crg_mask g_crg_mask = NEBULA_CRG_MASK_DESC;

/* EMMC fixed timing parameter */
static nebula_timing g_timing_gpio_emmc[] = {
	[MMC_TIMING_LEGACY] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_4, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_4, SR_LVL_0),
		.timing[IO_TYPE_RST] = fixed_gpio_drv(TM_LVL_0, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_4, SR_LVL_0),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_0),
	},
	[MMC_TIMING_MMC_HS] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_4, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_4, SR_LVL_0),
		.timing[IO_TYPE_RST] = fixed_gpio_drv(TM_LVL_0, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_4, SR_LVL_0),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_4),
	},
	[MMC_TIMING_MMC_HS200] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		.timing[IO_TYPE_RST] = fixed_gpio_drv(TM_LVL_0, SR_LVL_0),
		.timing[IO_TYPE_DQS] = fixed_gpio_drv(TM_LVL_0, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		fixed_drv_phase_only(PHASE_LVL_20),
	},
	[MMC_TIMING_MMC_HS400] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		.timing[IO_TYPE_RST] = fixed_gpio_drv(TM_LVL_0, SR_LVL_0),
		.timing[IO_TYPE_DQS] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		fixed_drv_phase_only(PHASE_LVL_8),
	},
};

/* EMMC info struct */
static const nebula_info g_gpio_emmc_info = \
	nebula_emmc_info_desc(g_timing_gpio_emmc);

/* SDIO0 fixed timing parameter */
static nebula_timing g_timing_gpio_sdio0[] = {
	[MMC_TIMING_LEGACY] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_4, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_4, SR_LVL_0),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_0),
	},
	[MMC_TIMING_SD_HS] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_8, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		fixed_drv_samp_phase(PHASE_LVL_20, PHASE_LVL_4),
	},
	[MMC_TIMING_UHS_SDR12] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_4, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_0),
	},
	[MMC_TIMING_UHS_SDR25] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_4, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_4),
	},
	[MMC_TIMING_UHS_SDR50] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_15, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_15, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_15, SR_LVL_0),
		fixed_drv_phase_only(PHASE_LVL_20),
	},
	[MMC_TIMING_UHS_SDR104] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_15, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_15, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_15, SR_LVL_0),
		fixed_drv_phase_only(PHASE_LVL_20),
	},
};

/* SDIO0 info struct */
static const nebula_info g_gpio_sdio0_info = \
	nebula_sdio0_info_desc(g_timing_gpio_sdio0);

int plat_host_pre_init(struct platform_device *pdev, struct sdhci_host *host)
{
	struct sdhci_nebula *nebula = nebula_priv(host);

	nebula->mask = &g_crg_mask;
	if (nebula->devid == MMC_DEV_TYPE_MMC_0) {
		nebula->info = &g_gpio_emmc_info;
		nebula->priv_cap |= NEBULA_CAP_PM_RUNTIME;
	} else if (nebula->devid == MMC_DEV_TYPE_SDIO_0) {
		nebula->info = &g_gpio_sdio0_info;
		nebula->priv_cap |= NEBULA_CAP_VOLT_SW;
	} else {
		pr_err("error: invalid device\n");
		return -EINVAL;
	}

	return ERET_SUCCESS;
}
void plat_caps_quirks_init(struct sdhci_host *host)
{
	plat_comm_caps_quirks_init(host);
	host->quirks2 |= SDHCI_QUIRK2_DELAY_BEFORE_POWER;
	host->alloc_desc_sz = SDHCI_ADMA2_DESC_LEN;
}
