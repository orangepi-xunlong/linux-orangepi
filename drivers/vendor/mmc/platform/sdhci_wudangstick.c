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
#define EMMC_CRG_CLK_OFS    0x6A8
#define SDIO0_CRG_CLK_OFS   0x6BC
#define SDIO1_CRG_CLK_OFS   0x6D0
#define EMMC_DLL_RST_OFS    EMMC_CRG_CLK_OFS
#define SDIO0_DLL_RST_OFS    SDIO0_CRG_CLK_OFS
#define SDIO1_DLL_RST_OFS    SDIO1_CRG_CLK_OFS
#if defined(CONFIG_ARCH_SHAOLINSPEAR)
#define  CRG_SRST_REQ       (BIT(16) | BIT(17) | BIT(18))
#else
#define CRG_SRST_REQ        BIT(27)
#endif
#define CRG_CKEN            BIT(28)
#define CRG_AHB_CKEN        BIT(21)
#define CRG_CLK_EN_MASK     (CRG_CKEN | CRG_AHB_CKEN)
#define CRG_DLL_SRST_REQ    BIT(29)

#define EMMC_DRV_DLL_OFS    0x6B0
#define SDIO0_DRV_DLL_OFS   0x6C4
#define SDIO1_DRV_DLL_OFS   0x6D8
#if defined(CONFIG_ARCH_SHAOLINSPEAR)
#define  CRG_DRV_PHASE_SHIFT 15
#else
#define  CRG_DRV_PHASE_SHIFT 24
#endif
#define  CRG_DRV_PHASE_MASK  (0x1F << CRG_DRV_PHASE_SHIFT)

#define EMMC_DLL_STA_OFS    0x6B8
#define SDIO0_DLL_STA_OFS   0x6CC
#define SDIO1_DLL_STA_OFS   0x6E0
#define CRG_P4_DLL_LOCKED   BIT(7)
#define CRG_DS_DLL_READY    BIT(1)
#define CRG_SAM_DLL_READY   BIT(0)

#define DRV_STR_SHIFT       4
#define DRV_STR_MASK_IO     (0x7 << DRV_STR_SHIFT)
#define DRV_STR_MASK_GPIO   (0xf << DRV_STR_SHIFT)
#define SR_STR_SHIFT        8
#define SR_STR_MASK_GPIO    (0x1 << SR_STR_SHIFT)

#define REG_PERI_START_MODE 0x00A10100
#define START_MODE_SHIFT    9
#define START_MODE_MASK     (0x7 << START_MODE_SHIFT)
#define START_MODE_EMMC     (0x2 << START_MODE_SHIFT)
#define START_MODE_EMMC_PHY (0x3 << START_MODE_SHIFT)

/* EMMC IO register offset */
#define EMMC_DQS_IO_OFS     0x28
#define EMMC_CLK_IO_OFS     0x20
#define EMMC_CMD_IO_OFS     0x24
#define EMMC_D0_IO_OFS      0x8
#define EMMC_D1_IO_OFS      0x10
#define EMMC_D2_IO_OFS      0x18
#define EMMC_D3_IO_OFS      0x0
#define EMMC_D4_IO_OFS      0x4
#define EMMC_D5_IO_OFS      0xC
#define EMMC_D6_IO_OFS      0x14
#define EMMC_D7_IO_OFS      0x1C
#define EMMC_RSTN_IO_OFS    0x2C

/* EMMC GPIO register offset */
#define EMMC_GPIO_MAX_FREQ  150000000
#define EMMC_DQS_GPIO_OFS   0x8C
#define EMMC_CLK_GPIO_OFS   0x7C
#define EMMC_CMD_GPIO_OFS   0x84
#define EMMC_D0_GPIO_OFS    0x64
#define EMMC_D1_GPIO_OFS    0x6C
#define EMMC_D2_GPIO_OFS    0x74
#define EMMC_D3_GPIO_OFS    0x5C
#define EMMC_D4_GPIO_OFS    0x60
#define EMMC_D5_GPIO_OFS    0x68
#define EMMC_D6_GPIO_OFS    0x70
#define EMMC_D7_GPIO_OFS    0x78
#define EMMC_RSTN_GPIO_OFS  0x88

/* SDIO0(SD card) IO register offset */
#define SDIO0_CLK_OFS   0xAB4
#define SDIO0_CMD_OFS   0xAB8
#define SDIO0_D0_OFS    0xAB0
#define SDIO0_D1_OFS    0xAAC
#define SDIO0_D2_OFS    0xAC0
#define SDIO0_D3_OFS    0xABC

/* SDIO1(SDIO wifi) IO register offset */
#define SDIO1_CLK_OFS   0x540
#define SDIO1_CMD_OFS   0x544
#define SDIO1_D0_OFS    0x53C
#define SDIO1_D1_OFS    0x538
#define SDIO1_D2_OFS    0x54C
#define SDIO1_D3_OFS    0x548

/* High speed IO PHY */
#define REG_BASE_EMMC_PHY           0x01720000
#define EMMC_ZQ_CTRL_PHY_ADDR       (REG_BASE_EMMC_PHY + 0x4)

/* only used for sdio0 power switch */
#define SDIO0_VOLT_SW_PHY_ADDR       0x00A10A80

#include "sdhci_nebula.h"
#include "cputable.h"
#include "platform_priv.h"

static const nebula_crg_mask g_crg_mask = NEBULA_CRG_MASK_DESC;

/* eMMC GPIO fixed timing parameter */
static nebula_timing g_mmc_gpio_timing[] = {
	[MMC_TIMING_LEGACY] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x3, 0x0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x3, 0x0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x3, 0x0),
		fixed_drv_samp_phase(0x10, 0x0),
	},
	[MMC_TIMING_MMC_HS] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x5, 0x0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x3, 0x0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x3, 0x0),
		fixed_drv_samp_phase(0x10, 0x4),
	},
	[MMC_TIMING_MMC_DDR52] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x5, 0x0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x5, 0x0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x5, 0x0),
		fixed_drv_samp_phase(0x8, 0x4),
	},
	[MMC_TIMING_MMC_HS200] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0xc, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x8, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x8, 0x1),
		fixed_drv_phase_only(0x12),
	},
	[MMC_TIMING_MMC_HS400] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0xb, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0xb, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0xb, 0x1),
		.timing[IO_TYPE_DQS] = fixed_gpio_drv(0x0, 0x0),
		fixed_drv_phase_only(0x8),
	},
};

static const nebula_info g_mmc_gpio_info = \
	nebula_emmc_info_desc(g_mmc_gpio_timing);

static const nebula_timing g_mmc_gpio_timing_es[] = {
	[MMC_TIMING_MMC_HS200] = {
		.data_valid = true,
		fixed_drv_phase_only(0x14),
	}
};

/* SDIO0 GPIO fixed timing parameter */
static nebula_timing g_sdio0_gpio_timing[] = {
	[MMC_TIMING_LEGACY] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x5, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x4, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x4, 0x1),
		fixed_drv_samp_phase(0x10, 0x0),
	},
	[MMC_TIMING_SD_HS] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x8, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x4, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x4, 0x1),
		fixed_drv_samp_phase(0x14, 0x4),
	},
	[MMC_TIMING_UHS_SDR12] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x4, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x2, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x2, 0x1),
		fixed_drv_samp_phase(0x10, 0x0),
	},
	[MMC_TIMING_UHS_SDR25] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x4, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x2, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x2, 0x1),
		fixed_drv_samp_phase(0x10, 0x4),
	},
	[MMC_TIMING_UHS_DDR50] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x4, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x2, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x2, 0x1),
		fixed_drv_samp_phase(0xc, 0x4),
	},
	[MMC_TIMING_UHS_SDR50] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x7, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x5, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x5, 0x1),
		fixed_drv_phase_only(0x14),
	},
	[MMC_TIMING_UHS_SDR104] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0xd, 0x0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x7, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x7, 0x1),
		fixed_drv_phase_only(0x15),
	}
};

static const nebula_info g_sdio0_gpio_info = \
	nebula_sdio0_info_desc(g_sdio0_gpio_timing);

static const nebula_timing g_sdio0_gpio_timing_es[] = {
	[MMC_TIMING_SD_HS] = {
		.data_valid = true,
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x5, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x5, 0x1),
	},
	[MMC_TIMING_UHS_SDR12] = {
		.data_valid = true,
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x3, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x3, 0x1),
	},
	[MMC_TIMING_UHS_SDR25] = {
		.data_valid = true,
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x3, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x3, 0x1),
	},
	[MMC_TIMING_UHS_DDR50] = {
		.data_valid = true,
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x3, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x3, 0x1),
	},
	[MMC_TIMING_UHS_SDR50] = {
		.data_valid = true,
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x3, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x3, 0x1),
	},
	[MMC_TIMING_UHS_SDR104] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0xc, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x7, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x7, 0x1),
		fixed_drv_phase_only(0x14),
	}
};

/* SDIO1 GPIO fixed timing parameter */
static nebula_timing g_sdio1_gpio_timing[] = {
	[MMC_TIMING_LEGACY] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x5, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x4, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x4, 0x1),
		fixed_drv_samp_phase(0x10, 0x0),
	},
	[MMC_TIMING_SD_HS] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0xb, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x5, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x5, 0x1),
		fixed_drv_samp_phase(0x14, 0x4),
	},
	[MMC_TIMING_UHS_SDR12] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x4, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x3, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x3, 0x1),
		fixed_drv_samp_phase(0x10, 0x0),
	},
	[MMC_TIMING_UHS_SDR25] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x6, 0x0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x6, 0x0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x6, 0x0),
		fixed_drv_samp_phase(0x10, 0x4),
	},
	[MMC_TIMING_UHS_DDR50] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x4, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x3, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x3, 0x1),
		fixed_drv_samp_phase(0xc, 0x4),
	},
	[MMC_TIMING_UHS_SDR50] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x7, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x6, 0x0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x6, 0x0),
		fixed_drv_phase_only(0x14),
	},
	[MMC_TIMING_UHS_SDR104] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x9, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x9, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x9, 0x1),
		fixed_drv_phase_only(0x12),
	}
};

static const nebula_info g_sdio1_gpio_info = \
	nebula_sdio1_info_desc(g_sdio1_gpio_timing);

static const nebula_timing g_sdio1_gpio_timing_es[] = {
	[MMC_TIMING_UHS_SDR104] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(0x7, 0x1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(0x6, 0x1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(0x6, 0x1),
		fixed_drv_phase_only(0x14),
	}
};

/* eMMC high speed IO fixed timing parameter */
static nebula_timing g_mmc_hsio_timing[] = {
	[MMC_TIMING_LEGACY] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_hsio_drv(0x4),
		.timing[IO_TYPE_CMD] = fixed_hsio_drv(0x4),
		.timing[IO_TYPE_DATA] = fixed_hsio_drv(0x4),
		fixed_drv_samp_phase(0x10, 0x0),
	},
	[MMC_TIMING_MMC_HS] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_hsio_drv(0x4),
		.timing[IO_TYPE_CMD] = fixed_hsio_drv(0x4),
		.timing[IO_TYPE_DATA] = fixed_hsio_drv(0x4),
		fixed_drv_samp_phase(0x10, 0x4),
	},
	[MMC_TIMING_MMC_DDR52] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_hsio_drv(0x4),
		.timing[IO_TYPE_CMD] = fixed_hsio_drv(0x4),
		.timing[IO_TYPE_DATA] = fixed_hsio_drv(0x4),
		fixed_drv_samp_phase(0x8, 0x4),
	},
	[MMC_TIMING_MMC_HS200] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_hsio_drv(0x5),
		.timing[IO_TYPE_CMD] = fixed_hsio_drv(0x5),
		.timing[IO_TYPE_DATA] = fixed_hsio_drv(0x5),
		fixed_drv_phase_only(0x12),
	},
	[MMC_TIMING_MMC_HS400] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_hsio_drv(0x6),
		.timing[IO_TYPE_CMD] = fixed_hsio_drv(0x5),
		.timing[IO_TYPE_DATA] = fixed_hsio_drv(0x5),
		.timing[IO_TYPE_DQS] = fixed_hsio_drv(0x3),
		.timing[IO_TYPE_RST] = fixed_hsio_drv(0x0),
		fixed_drv_phase_only(0x7),
	}
};

static const nebula_info g_mmc_hsio_info = \
	nebula_emmc_hsio_info_desc(g_mmc_hsio_timing);

static const nebula_timing g_mmc_hsio_timing_es[] = {
	[MMC_TIMING_MMC_HS200] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_hsio_drv(0x5),
		fixed_drv_phase_only(0x14),
	},
	[MMC_TIMING_MMC_HS400] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_hsio_drv(0x5),
		fixed_drv_phase_only(0x9),
	}
};

/* Read REG_PERI_START_MODE to determine eMMC IO type  */
static int priv_get_io_type(struct sdhci_nebula *nebula, bool force_io_type)
{
	void __iomem *viraddr;
	unsigned int io_type;

	if (force_io_type) {
		nebula->io_type = MMC_IO_TYPE_IO;
		return ERET_SUCCESS;
	}

	viraddr = ioremap(REG_PERI_START_MODE, sizeof(u32));
	if (!viraddr) {
		pr_err("%s ioremap error.\n", __func__);
		return -ENOMEM;
	}
	io_type = readl(viraddr);
	iounmap(viraddr);
	if ((io_type & START_MODE_MASK) == START_MODE_EMMC)
		nebula->io_type = MMC_IO_TYPE_GPIO;
	else
		nebula->io_type = MMC_IO_TYPE_IO;

	return ERET_SUCCESS;
}

void plat_extra_init(struct sdhci_host *host)
{
	u32 ctrl;

	ctrl = sdhci_readl(host, SDHCI_AXI_MBIU_CTRL);
	ctrl &= ~SDHCI_UNDEFL_INCR_EN;
	sdhci_writel(host, ctrl, SDHCI_AXI_MBIU_CTRL);
}

void plat_caps_quirks_init(struct sdhci_host *host)
{
	struct sdhci_nebula *nebula = nebula_priv(host);

	plat_comm_caps_quirks_init(host);

	host->quirks2 |= SDHCI_QUIRK2_DELAY_BEFORE_POWER;

	/*
	 * For eMMC with GPIO, max frequency is limited to 150MHz.
	 * Reset f_max if dts requires clock frequency higher than 150M.
	 * For eMMC with eMMC combo phy, there is no such limit.
	 */
	if ((nebula->devid == MMC_DEV_TYPE_MMC_0) &&
		(nebula->io_type == MMC_IO_TYPE_GPIO) &&
		(host->mmc->f_max > EMMC_GPIO_MAX_FREQ))
		host->mmc->f_max = EMMC_GPIO_MAX_FREQ;

	/* enable emmc & sd devices low power support only */
	if (nebula->devid == MMC_DEV_TYPE_MMC_0 || nebula->devid == MMC_DEV_TYPE_SDIO_0) {
		nebula->priv_cap |= NEBULA_CAP_PM_RUNTIME;
	}
}

static void priv_refixed_info(nebula_timing *timing, int timing_size,
	const nebula_timing *refixed, int refixed_size)
{
	int idx, i;

	if (timing == NULL || refixed == NULL || (timing_size < refixed_size)) {
		pr_err("refixed invalid\n");
		return;
	}

	for (idx = 0; idx <= refixed_size; timing++, refixed++, idx++) {
		if (refixed->data_valid == false) {
			continue;
		}
		/* refixed io timing */
		for (i = 0; i < IO_TYPE_MAX; i++) {
			if (is_timing_valid(refixed->timing[i])) {
				timing->timing[i] = refixed->timing[i];
			}
		}
		/* refixed phase timing */
		for (i = 0; i < PHASE_MAX; i++) {
			if (is_timing_valid(refixed->phase[i])) {
				timing->phase[i] = refixed->phase[i];
			}
		}
	}
}

int plat_host_pre_init(struct platform_device *pdev,
		struct sdhci_host *host)
{
	int ret;
	bool is_es_soc;
	struct sdhci_nebula *nebula = nebula_priv(host);

	nebula->mask = &g_crg_mask;
	is_es_soc = ((get_chipid(0) == WUDANGSTICK) || (get_chipid(0) == SHAOLINGUN));
	if (nebula->devid == MMC_DEV_TYPE_MMC_0) {
		ret = priv_get_io_type(nebula, !is_es_soc);
		if (ret)
			return ret;

		if (nebula->io_type == MMC_IO_TYPE_IO) {
			nebula->info = &g_mmc_hsio_info;
			if (is_es_soc) {
				priv_refixed_info(nebula->info->timing, nebula->info->timing_size, \
					g_mmc_hsio_timing_es, ARRAY_SIZE(g_mmc_hsio_timing_es));
			}
			nebula->priv_cap |= NEBULA_CAP_ZQ_CALB;
		} else {
			nebula->info = &g_mmc_gpio_info;
			if (is_es_soc) {
				priv_refixed_info(nebula->info->timing, nebula->info->timing_size, \
					g_mmc_gpio_timing_es, ARRAY_SIZE(g_mmc_gpio_timing_es));
			}
		}
	} else if (nebula->devid == MMC_DEV_TYPE_SDIO_0) {
		nebula->info = &g_sdio0_gpio_info;
		nebula->priv_cap |= NEBULA_CAP_VOLT_SW;
		if (is_es_soc) {
			priv_refixed_info(nebula->info->timing, nebula->info->timing_size, \
				g_sdio0_gpio_timing_es, ARRAY_SIZE(g_sdio0_gpio_timing_es));
		}
	} else if (nebula->devid == MMC_DEV_TYPE_SDIO_1) {
		nebula->info = &g_sdio1_gpio_info;
		if (is_es_soc) {
			priv_refixed_info(nebula->info->timing, nebula->info->timing_size, \
				g_sdio1_gpio_timing_es, ARRAY_SIZE(g_sdio1_gpio_timing_es));
		}
	} else {
		return -EINVAL;
	}

	return ERET_SUCCESS;
}

