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
#define EMMC_CRG_CLK_OFS            0x6A8
#define SDIO0_CRG_CLK_OFS           0x6C4
#define CRG_SRST_REQ                (BIT(16) | BIT(17) | BIT(18))
#define CRG_CLK_EN_MASK             (BIT(0) | BIT(1))
#define CRG_CLK_BIT_OFS             24
#define CRG_CLK_SEL_MASK            (0x7 << CRG_CLK_BIT_OFS)

/* Host dll reset register */
#define EMMC_DLL_RST_OFS            0x6AC
#define SDIO0_DLL_RST_OFS           0x6C8
#define CRG_DLL_SRST_REQ            BIT(1)

/* Host dll phase register */
#define EMMC_DRV_DLL_OFS            0x6B0
#define SDIO0_DRV_DLL_OFS           0x6CC
#define CRG_DRV_PHASE_SHIFT         15
#define CRG_DRV_PHASE_MASK          (0x1F << CRG_DRV_PHASE_SHIFT)

/* Host dll state register */
#define EMMC_DLL_STA_OFS            0x6C0
#define SDIO0_DLL_STA_OFS           0x6D8
#define CRG_P4_DLL_LOCKED           BIT(9)
#define CRG_DS_DLL_READY            BIT(10)
#define CRG_SAM_DLL_READY           BIT(12)

/* Host drv cap config */
#define DRV_STR_SHIFT       4
#define DRV_STR_MASK_IO     (0xf << DRV_STR_SHIFT)
#define DRV_STR_MASK_GPIO   (0xf << DRV_STR_SHIFT)

/* no SR bit */
#define SR_STR_SHIFT        8
#define SR_STR_MASK_GPIO    (0x0 << SR_STR_SHIFT)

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

/* SDIO0(SD card) IO register offset */
#define SDIO0_DETECT_OFS    0x790
#define SDIO0_PWEN_OFS      0x794
#define SDIO0_CLK_OFS       0x7AC
#define SDIO0_CMD_OFS       0x7A8
#define SDIO0_D0_OFS        0x7A4
#define SDIO0_D1_OFS        0x7A0
#define SDIO0_D2_OFS        0x79C
#define SDIO0_D3_OFS        0x798

/* High speed IO PHY */
#define REG_BASE_EMMC_PHY           0x01720000
#define EMMC_ZQ_CTRL_PHY_ADDR       (REG_BASE_EMMC_PHY + 0x4)

/* only used for sdio0 power switch */
#define SDIO0_VOLT_SW_PHY_ADDR       0x00A10A80
#define SDIO0_PWR_SEL_OFFSET         0x00A10B80
#define PWR_SEL_1V8                  BIT(7)

#include "sdhci_nebula.h"
#include "cputable.h"
#include "platform_priv.h"
#include "platform_timing.h"

static const nebula_crg_mask g_crg_mask = NEBULA_CRG_MASK_DESC;

/* eMMC high speed IO fixed timing parameter */
static nebula_timing g_mmc_hsio_timing[] = {
	[MMC_TIMING_LEGACY] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_hsio_drv(TM_LVL_5),
		.timing[IO_TYPE_CMD] = fixed_hsio_drv(TM_LVL_5),
		.timing[IO_TYPE_DATA] = fixed_hsio_drv(TM_LVL_5),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_0),
	},
	[MMC_TIMING_MMC_HS] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_hsio_drv(TM_LVL_5),
		.timing[IO_TYPE_CMD] = fixed_hsio_drv(TM_LVL_5),
		.timing[IO_TYPE_DATA] = fixed_hsio_drv(TM_LVL_5),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_4),
	},
	[MMC_TIMING_MMC_HS200] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_hsio_drv(TM_LVL_5),
		.timing[IO_TYPE_CMD] = fixed_hsio_drv(TM_LVL_5),
		.timing[IO_TYPE_DATA] = fixed_hsio_drv(TM_LVL_5),
		fixed_drv_phase_only(PHASE_LVL_18),
	},
	[MMC_TIMING_MMC_HS400] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_hsio_drv(TM_LVL_5),
		.timing[IO_TYPE_CMD] = fixed_hsio_drv(TM_LVL_5),
		.timing[IO_TYPE_DATA] = fixed_hsio_drv(TM_LVL_5),
		.timing[IO_TYPE_DQS] = fixed_hsio_drv(TM_LVL_5),
		fixed_drv_phase_only(PHASE_LVL_8),
	}
};

static const nebula_info g_mmc_hsio_info = \
	nebula_emmc_hsio_info_desc(g_mmc_hsio_timing);

/* SDIO0 fixed timing parameter */
static nebula_timing g_timing_gpio_sdio0[] = {
	[MMC_TIMING_LEGACY] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_0),
	},
	[MMC_TIMING_SD_HS] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_5, SR_LVL_0),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_4),
	},
	[MMC_TIMING_UHS_SDR12] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_2, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_0),
	},
	[MMC_TIMING_UHS_SDR25] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_2, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_4),
	},
	[MMC_TIMING_UHS_SDR50] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_2, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		fixed_drv_phase_only(PHASE_LVL_20),
	},
	[MMC_TIMING_UHS_SDR104] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_2, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_3, SR_LVL_0),
		fixed_drv_phase_only(PHASE_LVL_22),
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
		nebula->info = &g_mmc_hsio_info;
        nebula->priv_cap |= NEBULA_CAP_PM_RUNTIME;
        nebula->priv_cap |= NEBULA_CAP_ZQ_CALB;
    } else if (nebula->devid == MMC_DEV_TYPE_SDIO_0) {
		nebula->info = &g_gpio_sdio0_info;
		nebula->priv_cap |= NEBULA_CAP_VOLT_SW;
	} else {
		pr_err("error: invalid device\n");
		return -EINVAL;
	}

	return ERET_SUCCESS;
}

static void priv_prepare_voltage_switch(struct sdhci_host *host, struct mmc_ios *ios)
{
	u32 power_sel;
	void __iomem *viraddr;

	viraddr = ioremap(SDIO0_PWR_SEL_OFFSET, PAGE_SIZE);
	if (viraddr == NULL) {
		pr_err("%s: volt power sel ioremap error.\n", mmc_hostname(host->mmc));
		return;
	}

	power_sel = readl(viraddr);
	if (ios->signal_voltage == MMC_SIGNAL_VOLTAGE_180)
		power_sel |= PWR_SEL_1V8;
	else if (ios->signal_voltage == MMC_SIGNAL_VOLTAGE_330)
		power_sel &= ~PWR_SEL_1V8;

	writel(power_sel, viraddr);

	usleep_range(1000, 2000); /* Sleep between 1000 and 2000us */

	iounmap(viraddr);
}

static int priv_voltage_switch(struct sdhci_host *host, struct mmc_ios *ios)
{
	struct sdhci_nebula *nebula = nebula_priv(host);

	if (nebula->priv_cap & NEBULA_CAP_VOLT_SW) {
		priv_prepare_voltage_switch(host, ios);
		return plat_voltage_switch(host, ios);
	}

	return ERET_SUCCESS;
}

void plat_caps_quirks_init(struct sdhci_host *host)
{
	struct sdhci_nebula *nebula = nebula_priv(host);

	plat_comm_caps_quirks_init(host);
	host->quirks2 |= SDHCI_QUIRK2_DELAY_BEFORE_POWER;
	nebula->ops.plat_voltage_switch = priv_voltage_switch;
}
