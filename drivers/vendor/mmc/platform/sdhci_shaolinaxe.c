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
#define EMMC_CRG_CLK_OFS            0x528
#define CRG_SRST_REQ                (BIT(16) | BIT(17) | BIT(18))
#define CRG_CLK_EN_MASK             (BIT(0) | BIT(1))
#define CRG_CLK_BIT_OFS             24
#define CRG_CLK_SEL_MASK            (0x7 << CRG_CLK_BIT_OFS)

/* Host dll reset register */
#define EMMC_DLL_RST_OFS            0x52C
#define CRG_DLL_SRST_REQ            BIT(1)

/* Host dll phase register */
#define EMMC_DRV_DLL_OFS            0x530
#define CRG_DRV_PHASE_SHIFT         15
#define CRG_DRV_PHASE_MASK          (0x1F << CRG_DRV_PHASE_SHIFT)

/* Host dll state register */
#define EMMC_DLL_STA_OFS            0x540
#define CRG_P4_DLL_LOCKED           BIT(9)
#define CRG_DS_DLL_READY            BIT(10)
#define CRG_SAM_DLL_READY           BIT(12)

/* Host drv cap config */
#define DRV_STR_SHIFT               4
#define DRV_STR_MASK_GPIO           (0xF << DRV_STR_SHIFT)
#define SR_STR_SHIFT                8
#define SR_STR_MASK_GPIO            (0x1 << SR_STR_SHIFT)

/* EMMC IO register offset */
#define EMMC_CLK_GPIO_OFS           0xC04
#define EMMC_CMD_GPIO_OFS           0xC08
#define EMMC_RSTN_GPIO_OFS          0xC2C
#define EMMC_DQS_GPIO_OFS           0xC00
#define EMMC_D0_GPIO_OFS            0xC0C
#define EMMC_D1_GPIO_OFS            0xC10
#define EMMC_D2_GPIO_OFS            0xC14
#define EMMC_D3_GPIO_OFS            0xC18
#define EMMC_D4_GPIO_OFS            0xC1C
#define EMMC_D5_GPIO_OFS            0xC20
#define EMMC_D6_GPIO_OFS            0xC24
#define EMMC_D7_GPIO_OFS            0xC28

/* reversion_b phy eye releated */
#define SYSVERSION_ADDR		0xf8000ee0
#define REVERSION_B_VAL		0xc3030100

#include "sdhci_nebula.h"
#include "platform_priv.h"
#include "platform_timing.h"

static const nebula_crg_mask g_crg_mask = NEBULA_CRG_MASK_DESC;

/* EMMC fixed timing parameter */
static nebula_timing g_timing_gpio_emmc[] = {
	[MMC_TIMING_LEGACY] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_14, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_15, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_14, SR_LVL_0),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_0),
	},
	[MMC_TIMING_MMC_HS] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_14, SR_LVL_1),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_14, SR_LVL_1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_14, SR_LVL_1),
		fixed_drv_samp_phase(PHASE_LVL_16, PHASE_LVL_4),
	},
	[MMC_TIMING_MMC_HS200] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_6, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_12, SR_LVL_0),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_12, SR_LVL_0),
		fixed_drv_phase_only(PHASE_LVL_23),
	},
	[MMC_TIMING_MMC_HS400] = {
		.data_valid = true,
		.timing[IO_TYPE_CLK] = fixed_gpio_drv(TM_LVL_11, SR_LVL_0),
		.timing[IO_TYPE_CMD] = fixed_gpio_drv(TM_LVL_9, SR_LVL_0),
		.timing[IO_TYPE_DQS] = fixed_gpio_drv(TM_LVL_15, SR_LVL_1),
		.timing[IO_TYPE_DATA] = fixed_gpio_drv(TM_LVL_9, SR_LVL_0),
		fixed_drv_phase_only(PHASE_LVL_6),
	},
};

/* EMMC info struct */
static const nebula_info g_gpio_emmc_info = \
	nebula_emmc_info_desc(g_timing_gpio_emmc);

static bool priv_is_reversion_b(void)
{
	static u32 sys_version;
	static bool init_already = false;
	void __iomem *sysversion_addr = NULL;

	if (init_already)
		return (sys_version == REVERSION_B_VAL);

	sysversion_addr = ioremap_nocache(SYSVERSION_ADDR, PAGE_SIZE);
	if (sysversion_addr == NULL) {
		pr_err("failed to remap sys ver addr.\n");
		return false;
	}

	sys_version = readl_relaxed(sysversion_addr);

	iounmap(sysversion_addr);
	sysversion_addr = NULL;

	init_already = true;

	return (sys_version == REVERSION_B_VAL);
}

int plat_host_pre_init(struct platform_device *pdev, struct sdhci_host *host)
{
	struct sdhci_nebula *nebula = nebula_priv(host);

	nebula->mask = &g_crg_mask;
	if (nebula->devid == MMC_DEV_TYPE_MMC_0) {
		nebula->info = &g_gpio_emmc_info;
		nebula->priv_cap |= NEBULA_CAP_PM_RUNTIME;
		if (!priv_is_reversion_b())
			g_timing_gpio_emmc[MMC_TIMING_MMC_HS400].phase[DRV_PHASE] = \
						TIMING_VALID | (PHASE_LVL_7 << CRG_DRV_PHASE_SHIFT);
	} else {
		pr_err("error: invalid device\n");
		return -EINVAL;
	}

	return ERET_SUCCESS;
}

void plat_caps_quirks_init(struct sdhci_host *host)
{
	plat_comm_caps_quirks_init(host);
}
