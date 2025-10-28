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

#include <linux/module.h>
#include <linux/of_device.h>
#include <linux/delay.h>
#include <linux/mmc/mmc.h>
#include <linux/slab.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/of_gpio.h>

#include "sdhci.h"
#include "sdhci-pltfm.h"
#include "nebula_fmea.h"

#define REG_BASE_EMMC_PHY			0xf8c50000
#define EMMC_PHY_INITCTRL			(REG_BASE_EMMC_PHY + 0x4)
#define  EMMC_INIT_EN				0x1
#define  EMMC_ZCAL_EN				(0x1 << 3)
#define INITCTRL_CHECK_TIMES		100

#define MAX_TUNING_NUM 31

#define SDHCI_EMMC_CTRL	0x52C
#define SDHCI_EMMC_HW_RESET	0x534
#define SDHCI_AT_CTRL		0x540
#define SDHCI_AT_STAT		0X544

#define MMC_CLK_200M				200000000
#define MMC_CLK_150M				150000000
#define MMC_CLK_120M				120000000
#define MMC_CLK_100M				100000000
#define MMC_CLK_50M				50000000
#define MMC_CLK_25M				25000000
#define MMC_CLK_400K				400000
#define MMC_CLK_100K				100000
#define MMC_CLK_NUM				8

#define SDIO_CLK_50M				50000000
#define SDIO_CLK_25M				25000000
#define SDIO_CLK_400K				400000
#define SDIO_CLK_100K				100000
#define SDIO_CLK_NUM				4

#define MMC_CLK_SEL_SHIFT			25

#define EFUSE_FLAG0				0x840
#define MISC_CTRL20				0x978
#define MISC_CTRL28				0x1c

#define EMMC_PHY_INIT_CTRL 			0x4
#define EMMC_PHY_DLY_CTL1 			0x254

#define EMMC_PHY_IOCTL_PUPD 		0x260
#define RG_EMMC_PUPD_EN				0xbff
#define RG_EMMC_PULL_UP				0xaff
#define EMMC_PHY_IOCTL_RONSEL_1_0 	0x264
#define RG_EMMC_RONSEL1				0xfff
#define RG_EMMC_RONSEL0				0xfff
#define EMMC_PHY_IOCTL_OD_RONSEL_2	0x268
#define EMMC_PHY_IOCTL_IOE 			0x26c
#define DA_EMMC_IE					0xfff
#define DA_EMMC_E					0xeff

// MPLL Spread Spectrum Control register
#define PERI_CRG110 0x1b8

#define PERI_CRG231 0x39c
#define PERI_CRG232 0x3a0
#define PERI_CRG233 0x3a4
#define PERI_CRG234 0x3a8
#define PERI_CRG237 0x3b4
#define PERI_CRG238 0x3b8
#define PERI_CRG239 0x3bc
#define PERI_CRG240 0x3c0
#define PERI_CRG241 0x3c4
#define PERI_CRG242 0x3c8

#define PERI_CRG211 0x34C
#define PERI_CRG221 0x374
#define PERI_CRG222 0x378

struct phase_param {
	unsigned int value;
	unsigned int length;
};

struct sdhci_hl_host {
	struct platform_device *pdev;
	void __iomem *core_mem;     /* MSM SDCC mapped address */
	struct clk *clk;            /* main SD/MMC bus clock */
	struct clk *pclk;           /* SDHC peripheral bus clock */
	struct clk *bus_clk;        /* SDHC bus voter clock */
	struct mmc_host *mmc;
	struct sdhci_pltfm_data sdhci_hl_pdata;
};

struct sdhci_hl_priv {
	void *crg_reg;
	void *phy_reg;
	void *freq_mem;
	void *phase_mem;
	unsigned int tuning_flag;
	unsigned int emmc_resume;
	int crg_tuning_val;
	int last_mode;
	int last_clk;
	unsigned int devid;
	nebula_fmea fmea;
};

struct loop_index {
	int n;
	int tuning_count;
	int i;
	int j;
	int k;
};

static inline void *sdhci_get_pltfm_priv(struct sdhci_host *host)
{
	return sdhci_pltfm_priv(sdhci_priv(host));
}

static int mmc_clock_index(struct sdhci_hl_priv *priv, int clock)
{
	int i;
	int mmc_clocks[MMC_CLK_NUM] = {MMC_CLK_200M, MMC_CLK_150M,
				MMC_CLK_120M, MMC_CLK_100M, MMC_CLK_50M,
				MMC_CLK_25M, MMC_CLK_400K, MMC_CLK_100K};

	for (i = 0; i < MMC_CLK_NUM; i++) {
		if (clock >= mmc_clocks[i]) {
			return i;
		}
	}

	return -1;
}

static int sdio_clock_index(struct sdhci_hl_priv *priv, int clock)
{
	int i;
	int sdio_clocks[SDIO_CLK_NUM] = {SDIO_CLK_50M, SDIO_CLK_25M,
					SDIO_CLK_400K, SDIO_CLK_100K};

	for (i = 0; i < SDIO_CLK_NUM; i++) {
		if (clock >= sdio_clocks[i]) {
			return i;
		}
	}

	return -1;
}

static int get_clock_index(struct sdhci_hl_priv *priv, int clock)
{
	if (priv->devid == 0) {
		return mmc_clock_index(priv, clock);
	} else {
		return sdio_clock_index(priv, clock);
	}
}

static void set_sample_phase(struct sdhci_host *host, unsigned int sam_phase)
{
	struct sdhci_hl_priv *priv = sdhci_pltfm_priv(sdhci_priv(host));
	u32 reg;

	reg = sdhci_readl(host, SDHCI_AT_CTRL);
	reg |= 1<<4; /* 4: Left Shift Value */
	sdhci_writel(host, reg, SDHCI_AT_CTRL);

	if (host->timing == MMC_TIMING_MMC_HS400) {
		reg = sdhci_readl(host, SDHCI_AT_STAT);
		reg &= ~0xff;
		reg |= sam_phase;
		sdhci_writel(host, reg, SDHCI_AT_STAT);

		reg = readl(priv->crg_reg + PERI_CRG237);
		reg |= 1<<3; /* 3: Left Shift Value */
		writel(reg, priv->crg_reg + PERI_CRG237);

		reg = readl(priv->crg_reg + PERI_CRG239);
		reg |= 1<<3; /* 3: Left Shift Value */
		writel(reg, priv->crg_reg + PERI_CRG239);

		reg = readl(priv->crg_reg + PERI_CRG233);
		reg |= 1<<16; /* 16: Left Shift Value */
		writel(reg, priv->crg_reg + PERI_CRG233);
	} else if (priv->devid == 0) {
		reg = sdhci_readl(host, SDHCI_AT_STAT);
		reg &= ~0xFF;
		sdhci_writel(host, reg, SDHCI_AT_STAT);
	} else {
		reg = sdhci_readl(host, SDHCI_AT_STAT);
		reg &= ~0xFF;
		reg |= sam_phase;
		sdhci_writel(host, reg, SDHCI_AT_STAT);
	}
}

static int set_clock_control(struct sdhci_host *host)
{
	struct sdhci_hl_priv *priv = sdhci_pltfm_priv(sdhci_priv(host));
	unsigned long wait_time = 20;  /* 20: delay */
	u32 reg;

	reg = sdhci_readl(host, SDHCI_CLOCK_CONTROL);
	reg |= 1<<0;
	sdhci_writel(host, reg, SDHCI_CLOCK_CONTROL);

	if (host->timing == MMC_TIMING_MMC_HS400) {
		do {
			reg = readl(priv->crg_reg + PERI_CRG240);
			if (wait_time == 0) {
				pr_err("%s: P4 DLL master no locked.\n", mmc_hostname(host->mmc));
				return -1;
			}
			wait_time--;
			mdelay(1);
		} while ((reg & BIT(0)) == 0);

		wait_time = 20;  /* 20: max timeout */
		do {
			reg = readl(priv->crg_reg + PERI_CRG238);
			if (wait_time == 0) {
				pr_err("%s: Slave no Ready.\n", mmc_hostname(host->mmc));
				return -1;
			}
			wait_time--;
			mdelay(1);
		} while ((reg & BIT(1)) == 0);
	}

	reg = sdhci_readl(host, SDHCI_CLOCK_CONTROL);
	reg |= 1<<2; /* 2:delay */
	sdhci_writel(host, reg, SDHCI_CLOCK_CONTROL);
	if (host->timing == MMC_TIMING_MMC_HS400) {
		udelay(2); /* 2:delay */
		wait_time = 20;  /* 20: max timeout */
		do {
			reg = readl(priv->crg_reg + PERI_CRG234);
			if (wait_time == 0) {
				pr_err("%s: DS DLL master no locked.\n", mmc_hostname(host->mmc));
				return -1;
			}
			wait_time--;
			mdelay(1);
		} while ((reg & BIT(0)) == 0);

		sdhci_writel(host, sdhci_readl(host, SDHCI_EMMC_CTRL) | 0x1, SDHCI_EMMC_CTRL);

		reg = sdhci_readw(host, SDHCI_HOST_CONTROL2);
		reg |= 0x7;
		sdhci_writew(host, reg, SDHCI_HOST_CONTROL2);
	}

	return 0;
}

static void sdhci_set_clk(const struct sdhci_hl_priv *priv, u32 phase, u32 clk)
{
	u32 reg;

	reg = readl(priv->freq_mem);
	reg &= ~(0xF << MMC_CLK_SEL_SHIFT);
	reg |= clk << MMC_CLK_SEL_SHIFT;
	writel(reg, priv->freq_mem); // set clock

	reg = readl(priv->phase_mem);
	reg &= ~(0xffffffff);
	reg |= (phase | (0x10 << 8) | (0x8 << 16) | (0x8 << 24)); /* 8,16,24:Left Shift Value */
	writel(reg, priv->phase_mem); // set driver phase
	return;
}
static int sdhci_hl_select_param(struct sdhci_host *host, int clock, u32 phase, u32 sam_phase, unsigned long timeout)
{
	struct sdhci_pltfm_host *pltfm_host = sdhci_priv(host);
	struct sdhci_hl_priv *priv = sdhci_pltfm_priv(pltfm_host);
	int clk;
	u32 reg;

	clk = get_clock_index(priv, clock);

	host->mmc->actual_clock = clock;

	if (priv->last_mode != host->timing || priv->last_clk != clk)
		pr_debug("%s: current clock: %dHz, clk:0x%x, host->timing:0x%x\n",
				  mmc_hostname(host->mmc), clock, clk, host->timing);

	reg = sdhci_readl(host, SDHCI_CLOCK_CONTROL);
	reg &= ~(1<<0x2);
	sdhci_writel(host, reg, SDHCI_CLOCK_CONTROL);

	udelay(timeout); // 200ns

	reg &= ~(1<<0);
	sdhci_writel(host, reg, SDHCI_CLOCK_CONTROL);

	reg = readl(priv->freq_mem);
	reg |= 1<<17 | 1<<18;  /* 17,18: Left Shift Value */
	writel(reg, priv->freq_mem);

	if (host->timing == MMC_TIMING_LEGACY)
		udelay(25); /* 25:delay */

	sdhci_set_clk(priv, phase, clk);

	set_sample_phase(host, sam_phase); // set sample phase
	udelay(timeout);

	if ((host->timing == MMC_TIMING_MMC_HS400) || (host->timing == MMC_TIMING_MMC_HS200)) {
		reg = readl(priv->crg_reg + PERI_CRG242);
		reg &= ~(1<<17 | 1<<18); /* 17,18:Left Shift Value */
		writel(reg, priv->crg_reg + PERI_CRG242);
	}

	if (set_clock_control(host))
		return -1;

	reg = sdhci_readl(host, 0x54c);
	reg &= ~(1<<2 | 1<<3); /* 2,3:Left Shift Value */
	sdhci_writel(host, reg, 0x54c);

	if (priv->devid == 0) {
		reg = readl(priv->crg_reg + PERI_CRG231);
		reg |= 1 << 2; /* 2:Left Shift Value */
		writel(reg, priv->crg_reg + PERI_CRG231);
	} else {
		reg = readl(priv->crg_reg + PERI_CRG211);
		reg |= 1 << 2; /* 2:Left Shift Value */
		writel(reg, priv->crg_reg + PERI_CRG211);
	}

	priv->last_mode = host->timing;
	priv->last_clk = clk;

	return 0;
}

static inline u32 mci_ror32(u32 word, unsigned int shift)
{
	unsigned int c;

	if (shift >= 32) { /* 32:Comparison Value */
		shift = 0;
	}
	c = (u32)(word >> shift) & 0x1;
	return (u8)c;
}

static int get_tuning_candiates(struct sdhci_host *host, u32 opcode, u32 *candt)
{
	struct sdhci_pltfm_host *pltfm_host = sdhci_priv(host);
	struct sdhci_hl_priv *priv = sdhci_pltfm_priv(pltfm_host);

	int tuning_loop_counter = MAX_TUNING_NUM;
	int wait_time = 20; /* 20:delay */
	u32 candiates = 0;
	u32 reg_data;
	u8 smpl = 0;

	do {
		reg_data = sdhci_readl(host, SDHCI_CLOCK_CONTROL);
		reg_data &= ~(1<<2); /* 2:Left Shift Value */
		sdhci_writel(host, reg_data, SDHCI_CLOCK_CONTROL);

		reg_data = sdhci_readl(host, SDHCI_AT_CTRL);
		reg_data |= (1<<4); /* 4:Left Shift Value */
		sdhci_writel(host, reg_data, SDHCI_AT_CTRL);

		reg_data = sdhci_readl(host, SDHCI_AT_STAT);
		reg_data = MAX_TUNING_NUM - tuning_loop_counter;
		sdhci_writel(host, reg_data, SDHCI_AT_STAT);

		wait_time = 20;  /* 20: max timeout */
		do {
			reg_data = readl(priv->crg_reg + PERI_CRG238);
			if (wait_time == 0) {
				pr_err("%s: SAM DLL Slave no Ready.\n", mmc_hostname(host->mmc));
				return -1;
			}
			wait_time--;
			mdelay(1);
		} while ((reg_data & BIT(1)) == 0);

		reg_data = sdhci_readl(host, SDHCI_CLOCK_CONTROL);
		reg_data |= (1<<2); /* 2:Left Shift Value */
		sdhci_writel(host, reg_data, SDHCI_CLOCK_CONTROL);
		udelay(1);

		if (!mmc_send_tuning(host->mmc, opcode, NULL))
			candiates |= (1 << smpl);
		smpl++;
	} while (tuning_loop_counter--);

	*candt = candiates;
	pr_info("%s: candiates: 0x%x\n", mmc_hostname(host->mmc), candiates);

	return 0;
}

static int get_tuning_phase(struct sdhci_host *host, u32 candiates)
{
	struct phase_param tuning_phase[16]; /* 16:arry size */
	struct phase_param tmp[1];

	int tuning_val, tuning_next_val, tuning_sel;
	int raise = -1;
	int fall = -1;
	int offset = 0;
	struct loop_index tuning_loop_index = {0};

	for (;;) {
		tuning_val = mci_ror32(candiates, 0);
		if (tuning_val) {
			candiates = (candiates >> 1) | 1U << 31; /* 31:Left Shift Value */
			offset++;
		} else {
			break;
		}
	}
	pr_debug("%s: fixed candiates: 0x%x\n", mmc_hostname(host->mmc), candiates);
	for (; tuning_loop_index.tuning_count <= MAX_TUNING_NUM; tuning_loop_index.tuning_count++) {
		tuning_val = mci_ror32(candiates, tuning_loop_index.tuning_count);
		tuning_next_val = mci_ror32(candiates, tuning_loop_index.tuning_count + 1);
		if (tuning_val > tuning_next_val)
			fall = tuning_loop_index.tuning_count;
		else if (tuning_next_val > tuning_val)
			raise = tuning_loop_index.tuning_count;

		if (fall != -1 && raise != -1) {
			tuning_phase[tuning_loop_index.n].length = (unsigned int)(fall - raise);
			tuning_phase[tuning_loop_index.n].value = (unsigned int)(fall + raise + 1) / 2; /* 2:halved value */
			tuning_loop_index.n++;
			fall = -1;
			raise = -1;
		}
	}

	for (; tuning_loop_index.i < tuning_loop_index.n - 1; ++tuning_loop_index.i) {
		for (; tuning_loop_index.j < tuning_loop_index.n - tuning_loop_index.i - 1; ++tuning_loop_index.j) {
			if (tuning_phase[tuning_loop_index.j].length > tuning_phase[tuning_loop_index.j + 1].length) {
				tmp[0] = tuning_phase[tuning_loop_index.j];
				tuning_phase[tuning_loop_index.j] = tuning_phase[tuning_loop_index.j + 1];
				tuning_phase[tuning_loop_index.j + 1] = tmp[0];
			}
		}
	}

	for (; tuning_loop_index.k < tuning_loop_index.n; tuning_loop_index.k++)
		pr_debug("%d len: 0x%x val: 0x%x\n",
				 tuning_loop_index.k, tuning_phase[tuning_loop_index.k].length, tuning_phase[tuning_loop_index.k].value);

	tuning_sel = (tuning_phase[tuning_loop_index.n - 1].value + offset) % (MAX_TUNING_NUM + 1);

	pr_info("%s: tuning_sel: 0x%x\n", mmc_hostname(host->mmc), tuning_sel);

	return tuning_sel;
}

static int sdhci_hl_tuning_normal_mode(struct sdhci_host *host, u32 opcode)
{
	struct sdhci_hl_priv *priv = sdhci_get_pltfm_priv(host);
	struct mmc_ios ios = host->mmc->ios;

	int wait_time = 20; /* 20:Left Shift Value */
	int tuning_sel;
	u32 candiates = 0;
	u32 reg_data;

	/*
	 * Tuning is required for SDR104, HS200 and HS400 cards and
	 * if clock frequency is greater than 100MHz in these modes.
	 */
	if (host->clock < 100 * 1000 * 1000 || /* 100,1000,1000:100MHz */
		!((ios.timing == MMC_TIMING_MMC_HS200) || (ios.timing == MMC_TIMING_UHS_SDR104)))
		return 0;

	sdhci_writel(host, 0xffffffff, SDHCI_INT_STATUS);

	do {
		reg_data = readl(priv->crg_reg + PERI_CRG240);
		if (wait_time == 0) {
			pr_err("%s: P4 DLL master no locked.\n", mmc_hostname(host->mmc));
			return -1;
		}
		wait_time--;
		mdelay(1);
	} while ((reg_data & BIT(0)) == 0);

	/* 3:Left Shift Value */
	writel((readl(priv->crg_reg + PERI_CRG237) | (unsigned int)(1<<3)), priv->crg_reg + PERI_CRG237);

	if (get_tuning_candiates(host, opcode, &candiates))
		return -1;

	tuning_sel = get_tuning_phase(host, candiates);

	reg_data = sdhci_readl(host, SDHCI_CLOCK_CONTROL);
	reg_data &= ~(1<<2); /* 2:Left Shift Value */
	sdhci_writel(host, reg_data, SDHCI_CLOCK_CONTROL);

	reg_data = sdhci_readl(host, SDHCI_AT_CTRL);
	reg_data |= (1<<4); /* 4:Left Shift Value */
	sdhci_writel(host, reg_data, SDHCI_AT_CTRL);

	reg_data = sdhci_readl(host, SDHCI_AT_STAT);
	reg_data &= ~0xFF;
	reg_data |= tuning_sel;
	sdhci_writel(host, reg_data, SDHCI_AT_STAT);

	priv->crg_tuning_val = reg_data;

	wait_time = 20; /* 20: max timeout count */
	do {
		reg_data = readl(priv->crg_reg + PERI_CRG238);
		if (wait_time == 0) {
			pr_err("%s: SAM DLL Slave no ready after sel tuning.\n", mmc_hostname(host->mmc));
			return -1;
		}
		wait_time--;
		mdelay(1);
	} while ((reg_data & BIT(1)) == 0);

	reg_data = sdhci_readl(host, SDHCI_CLOCK_CONTROL);
	reg_data |= 1 << 2; /* 2:Left Shift Value */
	sdhci_writel(host, reg_data, SDHCI_CLOCK_CONTROL);

	return 0;
}

static int sdhci_hl_execute_tuning(struct sdhci_host *host, u32 opcode)
{
	return sdhci_hl_tuning_normal_mode(host, opcode);
}

/* Do ZQ resistance calibration for eMMC PHY IO */
static int hl_resistance_calibration(void)
{
	int i = 0;
	u32 reg_val;
	void __iomem *viraddr;

	viraddr = ioremap(EMMC_PHY_INITCTRL, sizeof(u32));
	if (!viraddr) {
		pr_err("resistance_calibration ioremap error.\n");
		return -ENOMEM;
	}
	reg_val = readl(viraddr);
	reg_val |= EMMC_INIT_EN | EMMC_ZCAL_EN;
	writel(reg_val, viraddr);

	for (i = 0; i < INITCTRL_CHECK_TIMES; i++) {
		reg_val = readl(viraddr);
		if ((reg_val & (EMMC_INIT_EN | EMMC_ZCAL_EN)) == 0) {
			iounmap(viraddr);
			return 0;
		}
		udelay(10); /* delay 10 us */
	}

	iounmap(viraddr);
	return -ETIMEDOUT;
}

static int sdhci_hl_priv_attr_init(struct sdhci_hl_priv *priv, struct sdhci_host *host)
{
	priv->crg_tuning_val = -1;
	priv->last_mode = -1;
	priv->last_clk = -1;

	priv->crg_reg = ioremap(0xf8a22000, 0x1000);
	if (priv->crg_reg == NULL) {
		pr_err("%s: Failed to map crg_reg\n", mmc_hostname(host->mmc));
		return -EINVAL;
	}
	return 0;
}

static int sdhci_hl_pltfm_init(struct sdhci_host *host)
{
	struct device *dev = mmc_dev(host->mmc);
	struct device_node *np = dev->of_node;
	struct sdhci_pltfm_host *pltfm_host = sdhci_priv(host);
	struct sdhci_hl_priv *priv = sdhci_pltfm_priv(pltfm_host);
	u32 reg;

	if (sdhci_hl_priv_attr_init(priv, host))
		return -EINVAL;

	if (of_property_read_u32(np, "devid", &priv->devid)) {
		pr_err("%s: Failed to get devid\n", mmc_hostname(host->mmc));
		return -EINVAL;
	}

	if (priv->devid == 1) {
		host->quirks2 |= SDHCI_QUIRK2_NO_1_8_V;
	} else {
		priv->phy_reg = ioremap(0xf8c50000, 0x1000);
		if (priv->phy_reg == NULL) {
			pr_err("%s: Failed to map phy_reg\n", mmc_hostname(host->mmc));
			return -EINVAL;
		}
		host->quirks2 &= ~SDHCI_QUIRK2_ACMD23_BROKEN;
	}

	if (priv->devid == 0) {
		hl_resistance_calibration();

		priv->freq_mem = priv->crg_reg + PERI_CRG242;
		priv->phase_mem = priv->crg_reg + PERI_CRG241;

		// Enable Spread Spectrum here to deal with clock pulse before tuning
		// Disable SSMOD
		reg = readl(priv->crg_reg + PERI_CRG110);
		reg |= 1 << 2; /* 2:Left Shift Value */
		writel(reg, priv->crg_reg + PERI_CRG110);

		// Set clk disable and clk reset
		reg = readl(priv->crg_reg + PERI_CRG110);
		reg &= ~(1 << 0);
		reg |= 1 << 1;
		writel(reg, priv->crg_reg + PERI_CRG110);

		// Set ssmod parameters
		reg = readl(priv->crg_reg + PERI_CRG110);
		reg |= (2 << 9) | (1 << 3); /* 2,3,9:Left Shift Value */
		writel(reg, priv->crg_reg + PERI_CRG110);

		// Set clk enable and clk reset release
		reg = readl(priv->crg_reg + PERI_CRG110);
		reg |= 1 << 0;
		reg &= ~(1 << 1);
		writel(reg, priv->crg_reg + PERI_CRG110);

		// Enable SSMOD
		reg = readl(priv->crg_reg + PERI_CRG110);
		reg &= ~(1 << 2); /* 2:Left Shift Value */
		writel(reg, priv->crg_reg + PERI_CRG110);
	} else {
		priv->freq_mem = priv->crg_reg + PERI_CRG222;
		priv->phase_mem = priv->crg_reg + PERI_CRG221;
	}

	return 0;
}

static void sdhci_hl_set_clock(struct sdhci_host *host, unsigned int clock)
{
	struct sdhci_pltfm_host *pltfm_host = sdhci_priv(host);
	struct sdhci_hl_priv *priv = sdhci_pltfm_priv(pltfm_host);

	if (clock == 0)
		return;
	switch (host->timing) {
	case MMC_TIMING_MMC_HS:
		sdhci_hl_select_param(host, clock, 0x10, 0x4, 25); /* 25:Actual parameter value */
		break;
	case MMC_TIMING_SD_HS:
		sdhci_hl_select_param(host, clock, 0x10, 0x4, 25); /* 25:Actual parameter value */
		break;
	case MMC_TIMING_MMC_HS200:
		sdhci_hl_select_param(host, clock, 0x10, 0, 25); /* 25:Actual parameter value */
		break;
	case MMC_TIMING_MMC_HS400:
		if (priv->crg_tuning_val >= 0) {
			sdhci_hl_select_param(host, clock, 0x8, priv->crg_tuning_val, 10); /* 10:Actual parameter value */
		} else {
			pr_err("%s: tuning value is wrong\n", mmc_hostname(host->mmc));
			return;
		}
		break;
	default:
		sdhci_hl_select_param(host, clock, 0x10, 0, 25); /* 25:Actual parameter value */
		udelay(75); /* 75:delay */
		break;
	}
}

static void sdhci_hl_set_drv_cap(struct sdhci_host *host)
{
	struct sdhci_pltfm_host *pltfm_host = sdhci_priv(host);
	struct sdhci_hl_priv *priv = sdhci_pltfm_priv(pltfm_host);

	/* driver capacity */
	if (priv->devid == 0) {
		if ((host->timing == MMC_TIMING_MMC_HS400) || (host->timing == MMC_TIMING_MMC_HS200)) {
			/* DRV28 */
			writel((RG_EMMC_RONSEL1 << 16) | RG_EMMC_RONSEL0, /* 16:Left Shift Value */
					priv->phy_reg + EMMC_PHY_IOCTL_RONSEL_1_0);
			/* DRV28, OD = 0 */
			writel(0xfff, priv->phy_reg + EMMC_PHY_IOCTL_OD_RONSEL_2);
		} else {
			/* DRV50 */
			writel((RG_EMMC_RONSEL1 << 16) | RG_EMMC_RONSEL0, /* 16:Left Shift Value */
					priv->phy_reg + EMMC_PHY_IOCTL_RONSEL_1_0);
			/* DRV50, OD = 0 */
			writel(0x0, priv->phy_reg + EMMC_PHY_IOCTL_OD_RONSEL_2);
		}
	}
}

static void sdhci_hl_set_uhs_signaling(struct sdhci_host *host, unsigned timing)
{
	sdhci_set_uhs_signaling(host, timing);
	host->timing = timing;

	sdhci_hl_set_drv_cap(host);
}

static void sdhci_hl_hw_reset(struct sdhci_host *host)
{
	sdhci_writel(host, 0x0, SDHCI_EMMC_HW_RESET);
	udelay(10); /* 10:delay */
	sdhci_writel(host, 0x1, SDHCI_EMMC_HW_RESET);
	udelay(200); /* 200:delay */
}

static const struct of_device_id sdhci_hl_dt_match[] = {
	{ .compatible = "huanglong,sdhci" },
	{},
};

MODULE_DEVICE_TABLE(of, sdhci_hl_dt_match);

static struct sdhci_ops sdhci_hl_ops = {
	.platform_execute_tuning = sdhci_hl_execute_tuning,
	.reset = sdhci_reset,
	.set_clock = sdhci_hl_set_clock,
	.set_bus_width = sdhci_set_bus_width,
	.set_uhs_signaling = sdhci_hl_set_uhs_signaling,
	.platform_init = sdhci_hl_pltfm_init,
	.hw_reset = sdhci_hl_hw_reset,
};

static const struct sdhci_pltfm_data sdhci_hl_pdata = {
	.ops = &sdhci_hl_ops,
	.quirks = SDHCI_QUIRK_BROKEN_TIMEOUT_VAL,
	.quirks2 = SDHCI_QUIRK2_RESET_AFTER_SET_XFER_MODE |
		SDHCI_QUIRK2_BROKEN_DDR50,
};

static int sdhci_hl_probe(struct platform_device *pdev)
{
	struct sdhci_host *host = NULL;
	int ret = 0;
	struct sdhci_pltfm_host *pltfm_host = NULL;
	struct sdhci_hl_priv *priv = NULL;
	struct sdhci_hl_host *hl_host;

	hl_host = devm_kzalloc(&pdev->dev, sizeof(*hl_host), GFP_KERNEL);
	if (hl_host == NULL)
		return -ENOMEM;

	hl_host->sdhci_hl_pdata.ops = &sdhci_hl_ops;
	hl_host->sdhci_hl_pdata.quirks = sdhci_hl_pdata.quirks;
	hl_host->sdhci_hl_pdata.quirks2 = sdhci_hl_pdata.quirks2;
	host = sdhci_pltfm_init(pdev, &hl_host->sdhci_hl_pdata, sizeof(struct sdhci_hl_priv));
	if (IS_ERR(host))
		return PTR_ERR(host);

	pltfm_host = sdhci_priv(host);
	priv = sdhci_pltfm_priv(pltfm_host);

	ret = mmc_of_parse(host->mmc);
	if (ret)
		goto pltfm_free;

	sdhci_get_of_property(pdev);

	ret = sdhci_add_host(host);
	if (ret)
		goto pltfm_free;

#ifdef CONFIG_ANDROID_PRODUCT
	sdhci_nebula_fmea_init(host, &priv->fmea);
#endif

	return 0;

pltfm_free:
	sdhci_pltfm_free(pdev);
	return ret;
}

static int sdhci_hl_remove(struct platform_device *pdev)
{
	struct sdhci_host *host = platform_get_drvdata(pdev);
	struct sdhci_pltfm_host *pltfm_host = sdhci_priv(host);
	struct sdhci_hl_priv *priv = sdhci_pltfm_priv(pltfm_host);
	int dead = (readl_relaxed(host->ioaddr + SDHCI_INT_STATUS) ==
			0xffffffff);
#ifdef CONFIG_ANDROID_PRODUCT
	sdhci_nebula_fmea_deinit(&priv->fmea);
#endif

	iounmap(priv->crg_reg);
	iounmap(priv->phy_reg);
	sdhci_remove_host(host, dead);
	sdhci_pltfm_free(pdev);

	return 0;
}

static struct platform_driver sdhci_hl_driver = {
	.probe = sdhci_hl_probe,
	.remove = sdhci_hl_remove,
	.driver = {
			.name = "sdhci_hl",
			.of_match_table = sdhci_hl_dt_match,
	},
};

module_platform_driver(sdhci_hl_driver);

MODULE_DESCRIPTION("SDHCI driver for HL");
MODULE_AUTHOR("CompanyNameMagicTag.");
MODULE_LICENSE("GPL v2");

