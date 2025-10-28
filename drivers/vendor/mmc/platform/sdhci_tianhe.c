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

#include "sdhci_tianhe.h"
#include "sdhci_nebula.h"

/* platform_priv.h must be included AFTER sdhci_tianhe.h. */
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
static int __maybe_unused priv_get_io_type(struct sdhci_nebula *nebula, bool force_io_type)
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

static void __maybe_unused priv_refixed_info(nebula_timing *timing, int timing_size,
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

int plat_host_pre_init(struct platform_device *pdev, struct sdhci_host *host)
{
	return ERET_SUCCESS;
}
