// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Allwinner A733 DesignWare UFS host and integrated M-PHY.
 *
 * The hardware initialization sequence follows the A733 U-Boot variant.
 */
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/iopoll.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/nvmem-consumer.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/reset.h>
#include <linux/unaligned.h>

#include "ufshcd-dwc.h"
#include "ufshcd-pltfrm.h"
#include "ufshci-dwc.h"

#define SYS_RESCAL_CTRL		0x160
#define SYS_RESCAL_UFS_EXT	BIT(13)
#define SYS_UFS_ANALOG		0x168
#define SYS_UFS_ANALOG_TRIM	GENMASK(31, 24)

#define RTC_XO_WP		0x15c
#define RTC_XO_WP_KEY		0x16aa
#define RTC_XO_CTRL		0x160
#define RTC_XO_CTRL1		0x16c
#define RTC_XO_STRAP		GENMASK(15, 14)
#define RTC_XO_REQ_DISABLE	BIT(31)
#define RTC_XO_UFS_GATE		BIT(0)

#define SUNXI_UFS_CFG		0x200
#define SUNXI_UFS_CLK_GATE	0x204
#define UFS_SRAM_INIT_DONE	BIT(24)
#define UFS_SRAM_BYPASS		BIT(20)
#define UFS_SRAM_LOAD_DONE	BIT(19)
#define UFS_CFG_CLOCK_MHZ	GENMASK(13, 8)
#define UFS_EXTERNAL_REF	GENMASK(5, 4)
#define UFS_REF_EN_APP		BIT(3)
#define UFS_DEVICE_RST_N	BIT(2)
#define UFS_REF_FREQ		GENMASK(1, 0)
#define UFS_CLK_GATE_UNUSED	GENMASK(17, 16)
#define UFS_CLK_GATE_ACTIVE	(BIT(31) | GENMASK(9, 0))

/* Synopsys RMMI vendor attributes and M-PHY configuration registers. */
#define RX_SQUELCH		0x8009
#define RX_RHOLD		0x8013
#define EXT_TUNE_A		0x814d
#define EXT_TUNE_B		0x814e
#define VS_SAVE_CONFIG_TIME	0xd0a0
#define VS_CLK_MUX_TIMER	0xd0fb
#define PHY_SRAM_WORD2		0xc002
#define PHY_MPLLA_COARSE	0x7014
#define PHY_MPLL_SKIPCAL	0x0028
#define PHY_PLL_CAL_CTRL	0x0020
#define RX_DFE_TAP3(n)		(0x401e + 0x100 * (n))

enum sunxi_ufs_reset {
	SUNXI_UFS_CORE,
	SUNXI_UFS_PHY,
	SUNXI_UFS_AXI,
	SUNXI_UFS_AHB,
	SUNXI_UFS_NUM_RESETS,
};

struct sunxi_ufs {
	struct reset_control_bulk_data resets[SUNXI_UFS_NUM_RESETS];
	struct regmap *rtc;
	u16 lane_trim[2];
	u8 rate_a_trim;
	u8 rate_b_trim;
	u8 hs_rate;
};

static u16 sunxi_ufs_valid_lane_trim(u16 trim)
{
	u8 att = trim, ctle = trim >> 8;

	return att && att != 0xff && ctle && ctle != 0xff ? trim : 0;
}

static int sunxi_ufs_read_calibration(struct device *dev, struct sunxi_ufs *ufs)
{
	struct nvmem_cell *cell;
	size_t len;
	u8 *trim;
	int ret = 0;

	cell = devm_nvmem_cell_get(dev, "phy-calibration");
	if (IS_ERR(cell))
		return PTR_ERR(cell);

	trim = nvmem_cell_read(cell, &len);
	if (IS_ERR(trim))
		return PTR_ERR(trim);

	if (len == 8) {
		ufs->lane_trim[0] = sunxi_ufs_valid_lane_trim(get_unaligned_le16(trim + 2));
		ufs->lane_trim[1] = sunxi_ufs_valid_lane_trim(get_unaligned_le16(trim + 4));
		if (trim[6] >= 0x14 && trim[6] <= 0x4b)
			ufs->rate_a_trim = trim[6];
		if (trim[7] >= 0x4b && trim[7] <= 0x73)
			ufs->rate_b_trim = trim[7];
	} else {
		ret = -EINVAL;
	}

	kfree(trim);
	ufs->hs_rate = ufs->rate_a_trim && !ufs->rate_b_trim ?
		       PA_HS_MODE_A : PA_HS_MODE_B;
	return ret;
}

static int sunxi_ufs_setup_refclk(struct ufs_hba *hba, struct regmap *rtc)
{
	bool external;
	u32 strap, ref;
	int ret;

	ret = regmap_read(rtc, RTC_XO_CTRL, &strap);
	if (ret)
		return ret;

	strap = FIELD_GET(RTC_XO_STRAP, strap);
	external = strap == 0 || strap == 3;
	hba->dev_ref_clk_freq = strap == 0 || strap == 2 ?
			       REF_CLK_FREQ_26_MHZ : REF_CLK_FREQ_19_2_MHZ;

	ret = regmap_write_bits(rtc, RTC_XO_WP, GENMASK(15, 0), RTC_XO_WP_KEY);
	if (ret)
		return ret;

	ret = regmap_update_bits(rtc, RTC_XO_CTRL, RTC_XO_REQ_DISABLE,
				 external ? RTC_XO_REQ_DISABLE : 0);
	if (ret)
		return ret;

	ret = regmap_update_bits(rtc, RTC_XO_CTRL1, RTC_XO_UFS_GATE,
				 external ? 0 : RTC_XO_UFS_GATE);
	if (ret)
		return ret;

	ref = ufshcd_readl(hba, SUNXI_UFS_CFG);
	ref &= ~(UFS_CFG_CLOCK_MHZ | UFS_EXTERNAL_REF | UFS_REF_FREQ |
		 UFS_SRAM_BYPASS | UFS_SRAM_LOAD_DONE);
	ref |= FIELD_PREP(UFS_CFG_CLOCK_MHZ, 19) | UFS_REF_EN_APP |
	       FIELD_PREP(UFS_REF_FREQ, hba->dev_ref_clk_freq);
	if (external)
		ref |= UFS_EXTERNAL_REF;
	ufshcd_writel(hba, ref, SUNXI_UFS_CFG);

	ref = ufshcd_readl(hba, SUNXI_UFS_CLK_GATE) & ~UFS_CLK_GATE_UNUSED;
	ufshcd_writel(hba, ref | UFS_CLK_GATE_ACTIVE, SUNXI_UFS_CLK_GATE);

	return 0;
}

static int sunxi_ufs_init(struct ufs_hba *hba)
{
	static const char * const reset_names[] = { "core", "phy", "axi", "ahb" };
	struct device *dev = hba->dev;
	struct device_node *rtc_np;
	struct regmap *sysctrl;
	struct sunxi_ufs *ufs;
	int i, ret;

	if (list_empty(&hba->clk_list_head))
		return dev_err_probe(dev, -EINVAL, "Missing UFS clock rates\n");

	ufs = devm_kzalloc(dev, sizeof(*ufs), GFP_KERNEL);
	if (!ufs)
		return -ENOMEM;

	for (i = 0; i < ARRAY_SIZE(reset_names); i++)
		ufs->resets[i].id = reset_names[i];

	ret = devm_reset_control_bulk_get_exclusive(dev, ARRAY_SIZE(reset_names),
						   ufs->resets);
	if (ret)
		return dev_err_probe(dev, ret, "Cannot get resets\n");

	sysctrl = syscon_regmap_lookup_by_phandle(dev->of_node, "allwinner,syscon");
	if (IS_ERR(sysctrl))
		return dev_err_probe(dev, PTR_ERR(sysctrl), "Cannot get system control\n");

	rtc_np = of_parse_phandle(dev->of_node, "allwinner,rtc", 0);
	if (!rtc_np)
		return dev_err_probe(dev, -ENODEV, "Missing RTC reference clock control\n");

	ufs->rtc = device_node_to_regmap(rtc_np);
	of_node_put(rtc_np);
	if (IS_ERR(ufs->rtc))
		return dev_err_probe(dev, PTR_ERR(ufs->rtc), "Cannot get RTC registers\n");

	ret = sunxi_ufs_read_calibration(dev, ufs);
	if (ret)
		return dev_err_probe(dev, ret, "Cannot read M-PHY calibration\n");

	usleep_range(1000, 1500);

	ret = regmap_set_bits(sysctrl, SYS_RESCAL_CTRL, SYS_RESCAL_UFS_EXT);
	if (ret)
		return ret;
	ret = regmap_clear_bits(sysctrl, SYS_UFS_ANALOG, SYS_UFS_ANALOG_TRIM);
	if (ret)
		return ret;

	ret = reset_control_bulk_assert(SUNXI_UFS_NUM_RESETS, ufs->resets);
	if (ret)
		return ret;
	ret = reset_control_deassert(ufs->resets[SUNXI_UFS_AXI].rstc);
	if (ret)
		goto assert_resets;
	ret = reset_control_deassert(ufs->resets[SUNXI_UFS_AHB].rstc);
	if (ret)
		goto assert_resets;

	ret = sunxi_ufs_setup_refclk(hba, ufs->rtc);
	if (ret)
		goto assert_resets;

	ret = reset_control_deassert(ufs->resets[SUNXI_UFS_CORE].rstc);
	if (ret)
		goto assert_resets;

	ufshcd_set_variant(hba, ufs);
	return 0;

assert_resets:
	reset_control_bulk_assert(SUNXI_UFS_NUM_RESETS, ufs->resets);
	return ret;
}

static void sunxi_ufs_exit(struct ufs_hba *hba)
{
	struct sunxi_ufs *ufs = ufshcd_get_variant(hba);

	reset_control_bulk_assert(SUNXI_UFS_NUM_RESETS, ufs->resets);
}

static int sunxi_ufs_device_reset(struct ufs_hba *hba)
{
	u32 cfg = ufshcd_readl(hba, SUNXI_UFS_CFG);

	ufshcd_writel(hba, cfg & ~UFS_DEVICE_RST_N, SUNXI_UFS_CFG);
	udelay(15);
	ufshcd_writel(hba, cfg | UFS_DEVICE_RST_N, SUNXI_UFS_CFG);
	usleep_range(15000, 16000);
	return 0;
}

static int sunxi_ufs_mphy_select(struct ufs_hba *hba, u16 reg)
{
	const struct ufshcd_dme_attr_val addr[] = {
		{ UIC_ARG_MIB(CBCREGADDRLSB), (u8)reg, DME_LOCAL },
		{ UIC_ARG_MIB(CBCREGADDRMSB), reg >> 8, DME_LOCAL },
	};

	return ufshcd_dwc_dme_set_attrs(hba, addr, ARRAY_SIZE(addr));
}

static int sunxi_ufs_mphy_write(struct ufs_hba *hba, u16 reg, u16 value)
{
	const struct ufshcd_dme_attr_val data[] = {
		{ UIC_ARG_MIB(CBCREGWRLSB), (u8)value, DME_LOCAL },
		{ UIC_ARG_MIB(CBCREGWRMSB), value >> 8, DME_LOCAL },
		{ UIC_ARG_MIB(CBCREGRDWRSEL), 1, DME_LOCAL },
		{ UIC_ARG_MIB(VS_MPHYCFGUPDT), 1, DME_LOCAL },
	};
	int ret;

	ret = sunxi_ufs_mphy_select(hba, reg);
	if (ret)
		return ret;

	return ufshcd_dwc_dme_set_attrs(hba, data, ARRAY_SIZE(data));
}

static int sunxi_ufs_mphy_read(struct ufs_hba *hba, u16 reg, u16 *value)
{
	const struct ufshcd_dme_attr_val request[] = {
		{ UIC_ARG_MIB(CBCREGRDWRSEL), 0, DME_LOCAL },
		{ UIC_ARG_MIB(VS_MPHYCFGUPDT), 1, DME_LOCAL },
	};
	u32 lo, hi;
	int ret;

	ret = sunxi_ufs_mphy_select(hba, reg);
	if (ret)
		return ret;
	ret = ufshcd_dwc_dme_set_attrs(hba, request, ARRAY_SIZE(request));
	if (ret)
		return ret;
	ret = ufshcd_dme_get(hba, UIC_ARG_MIB(CBCREGRDLSB), &lo);
	if (ret)
		return ret;
	ret = ufshcd_dme_get(hba, UIC_ARG_MIB(CBCREGRDMSB), &hi);
	if (!ret)
		*value = (hi << 8) | lo;

	return ret;
}

static int sunxi_ufs_load_phy_sram(struct ufs_hba *hba, const struct sunxi_ufs *ufs)
{
	u8 pll = ufs->hs_rate == PA_HS_MODE_A ? ufs->rate_a_trim : ufs->rate_b_trim;
	bool use_rx_trim = ufs->lane_trim[0] && ufs->lane_trim[1];
	int lane, ret;
	u16 value;

	/* Read and write back the SRAM header before updating the trim words. */
	ret = sunxi_ufs_mphy_read(hba, PHY_SRAM_WORD2, &value);
	if (ret)
		return ret;
	ret = sunxi_ufs_mphy_write(hba, PHY_SRAM_WORD2, value);
	if (ret)
		return ret;

	if (pll) {
		ret = sunxi_ufs_mphy_write(hba, PHY_MPLLA_COARSE, pll);
		if (ret)
			return ret;
		ret = sunxi_ufs_mphy_write(hba, PHY_MPLL_SKIPCAL, pll);
		if (ret)
			return ret;
	}

	/* Both physical lanes share this initialization, even in x1 mode. */
	for (lane = 0; lane < 2; lane++) {
		const u16 trim = ufs->lane_trim[lane];

		ret = sunxi_ufs_mphy_write(hba, FAST_FLAGS(lane), BIT(2));
		if (ret)
			return ret;
		if (!use_rx_trim)
			continue;

		ret = sunxi_ufs_mphy_write(hba, RX_AFE_ATT_IDAC(lane), (u8)trim);
		if (ret)
			return ret;
		ret = sunxi_ufs_mphy_write(hba, RX_AFE_CTLE_IDAC(lane), trim >> 8);
		if (ret)
			return ret;
		ret = sunxi_ufs_mphy_write(hba, RX_DFE_TAP3(lane), 0xa00);
		if (ret)
			return ret;
	}

	if (!pll)
		return sunxi_ufs_mphy_write(hba, PHY_PLL_CAL_CTRL, BIT(3));

	return 0;
}

static int sunxi_ufs_prepare_phy(struct ufs_hba *hba)
{
	struct sunxi_ufs *ufs = ufshcd_get_variant(hba);
	const struct ufshcd_dme_attr_val setup[] = {
		{ UIC_ARG_MIB(CBRATESEL), ufs->hs_rate == PA_HS_MODE_B, DME_LOCAL },
		{ UIC_ARG_MIB(CBREFCLKCTRL2), 0x90, DME_LOCAL },
		{ UIC_ARG_MIB_SEL(RX_SQUELCH, SELIND_LN0_RX), 1, DME_LOCAL },
		{ UIC_ARG_MIB_SEL(RX_SQUELCH, SELIND_LN1_RX), 1, DME_LOCAL },
		{ UIC_ARG_MIB_SEL(RX_RHOLD, SELIND_LN0_RX), 2, DME_LOCAL },
		{ UIC_ARG_MIB_SEL(RX_RHOLD, SELIND_LN1_RX), 2, DME_LOCAL },
		{ UIC_ARG_MIB(EXT_TUNE_A), ufs->rate_a_trim ?: 0x02, DME_LOCAL },
		{ UIC_ARG_MIB(EXT_TUNE_B), ufs->rate_b_trim ?: 0x80, DME_LOCAL },
		{ UIC_ARG_MIB(CBCRCTRL), 1, DME_LOCAL },
		{ UIC_ARG_MIB(VS_MPHYCFGUPDT), 1, DME_LOCAL },
	};
	static const struct ufshcd_dme_attr_val finish[] = {
		{ UIC_ARG_MIB(VS_MPHYCFGUPDT), 1, DME_LOCAL },
		{ UIC_ARG_MIB(VS_MPHYDISABLE), 0, DME_LOCAL },
		{ UIC_ARG_MIB(VS_SAVE_CONFIG_TIME), 0x1b, DME_LOCAL },
		{ UIC_ARG_MIB(VS_CLK_MUX_TIMER), 0xa, DME_LOCAL },
	};
	u32 cfg;
	int ret;

	if (ufshcd_readl(hba, SUNXI_UFS_CFG) & UFS_SRAM_LOAD_DONE)
		return 0;

	ret = ufshcd_dwc_dme_set_attrs(hba, setup, ARRAY_SIZE(setup));
	if (ret)
		return ret;
	ret = reset_control_deassert(ufs->resets[SUNXI_UFS_PHY].rstc);
	if (ret)
		return ret;

	ret = readl_poll_timeout(hba->mmio_base + SUNXI_UFS_CFG, cfg,
				 cfg & UFS_SRAM_INIT_DONE, 10, 10000);
	if (ret) {
		dev_err(hba->dev, "M-PHY SRAM initialization timed out\n");
		goto assert_phy;
	}

	ret = sunxi_ufs_load_phy_sram(hba, ufs);
	if (ret)
		goto assert_phy;

	ufshcd_writel(hba, cfg | UFS_SRAM_LOAD_DONE, SUNXI_UFS_CFG);
	ret = ufshcd_dwc_dme_set_attrs(hba, finish, ARRAY_SIZE(finish));
	if (!ret)
		return 0;

	ufshcd_writel(hba, cfg, SUNXI_UFS_CFG);

assert_phy:
	reset_control_assert(ufs->resets[SUNXI_UFS_PHY].rstc);
	return ret;
}

static int sunxi_ufs_link_startup(struct ufs_hba *hba,
				 enum ufs_notify_change_status status)
{
	static const struct ufshcd_dme_attr_val connect[] = {
		{ UIC_ARG_MIB(T_CONNECTIONSTATE), 0, DME_LOCAL },
		{ UIC_ARG_MIB(T_CPORTFLAGS), 6, DME_LOCAL },
		{ UIC_ARG_MIB(T_CONNECTIONSTATE), 1, DME_LOCAL },
	};
	u32 state;
	int ret;

	if (status == PRE_CHANGE)
		return sunxi_ufs_prepare_phy(hba);

	ret = ufshcd_dme_get(hba, UIC_ARG_MIB(VS_POWERSTATE), &state);
	if (ret)
		return ret;
	if (state != UFSHCD_LINK_IS_UP)
		return -ENOLINK;

	ret = ufshcd_dwc_dme_set_attrs(hba, connect, ARRAY_SIZE(connect));
	if (ret)
		return ret;
	ret = ufshcd_dme_get(hba, UIC_ARG_MIB(T_CONNECTIONSTATE), &state);
	if (ret)
		return ret;

	return state == 1 ? 0 : -ENOLINK;
}

static int sunxi_ufs_negotiate_pwr_mode(struct ufs_hba *hba,
				       const struct ufs_pa_layer_attr *desired,
				       struct ufs_pa_layer_attr *agreed)
{
	struct sunxi_ufs *ufs = ufshcd_get_variant(hba);
	struct ufs_host_params host;

	ufshcd_init_host_params(&host);
	host.tx_lanes = min_t(u32, hba->lanes_per_direction, 2);
	host.rx_lanes = host.tx_lanes;
	host.hs_rate = ufs->hs_rate;
	ufshcd_parse_gear_limits(hba, &host);

	return ufshcd_negotiate_pwr_params(&host, desired, agreed);
}

static const struct ufs_hba_variant_ops sunxi_ufs_ops = {
	.name = "sun60i-a733",
	.init = sunxi_ufs_init,
	.exit = sunxi_ufs_exit,
	.device_reset = sunxi_ufs_device_reset,
	.link_startup_notify = sunxi_ufs_link_startup,
	.negotiate_pwr_mode = sunxi_ufs_negotiate_pwr_mode,
};

static int sunxi_ufs_probe(struct platform_device *pdev)
{
	return ufshcd_pltfrm_init(pdev, &sunxi_ufs_ops);
}

static const struct of_device_id sunxi_ufs_of_match[] = {
	{ .compatible = "allwinner,sun60i-a733-ufs" },
	{ }
};
MODULE_DEVICE_TABLE(of, sunxi_ufs_of_match);

static const struct dev_pm_ops sunxi_ufs_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(ufshcd_system_suspend, ufshcd_system_resume)
	SET_RUNTIME_PM_OPS(ufshcd_runtime_suspend, ufshcd_runtime_resume, NULL)
};

static struct platform_driver sunxi_ufs_driver = {
	.probe = sunxi_ufs_probe,
	.remove = ufshcd_pltfrm_remove,
	.driver = {
		.name = "ufs-sunxi",
		.of_match_table = sunxi_ufs_of_match,
		.pm = &sunxi_ufs_pm_ops,
	},
};
module_platform_driver(sunxi_ufs_driver);

MODULE_DESCRIPTION("Allwinner sun60i DesignWare UFS host controller");
MODULE_LICENSE("GPL");
