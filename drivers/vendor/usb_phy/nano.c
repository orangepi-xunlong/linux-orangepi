// SPDX-License-Identifier: GPL-2.0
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

#define DRVNAME    "[usb-nano-phy]"
#define pr_fmt(fmt) DRVNAME ": " fmt

#include "phy.h"
#include "reg_common.h"

#ifdef CONFIG_ARCH_HIWING
#include "reg_hiwingv500.h"
#else
#include "reg_default.h"
#endif

#ifndef CONFIG_ARCH_BSP
#ifdef CONFIG_ARCH_HIWING
#include <linux/hlkapi.h>
#else
#include <linux/huanglong/utils/hlkapi.h>
#endif
#endif

#ifndef WUDANGSTICK_D_MASK
#define WUDANGSTICK_D_MASK (3272147200ULL)
#endif

#ifndef CONFIG_ARCH_BSP
static bool chip_type_d(void)
{
	return (get_chipid(WUDANGSTICK_D_MASK) == WUDANGSTICK_D_MASK);
}
#else
static inline bool chip_type_d(void)
{
	return true;
}
#endif

static void nano_phy_get_mode(struct ups_phy_priv *priv,
	void __iomem *addr, u32 mask, u32 off)
{
	u32 val;
	enum ups_phy_mode mode;

	val = phy_readl(addr);
	val &= mask;
	val = val >> off;
	if (val == COMBOPHY_MODE_USB) {
		mode = UPS_PHY_MODE_USB;
	} else if (val == COMBOPHY_MODE_PCIE) {
		mode = UPS_PHY_MODE_PCIE;
	} else if (val == COMBOPHY_MODE_SATA) {
		mode = UPS_PHY_MODE_SATA;
	} else {
		mode = UPS_PHY_MODE_UNKNOW;
	}

	priv->mode = mode;
}

static void nano_phy_x1phy_usb_eye(const struct ups_phy_priv *priv, u32 phy_offset)
{
	/* Disable X1 slew assist and SSC offset down 200ppm */
	combphy_write(priv->peri_base + phy_offset,
		X1_SLEW_ASSIST_DIS_AND_SSC_ADDR,
		X1_SLEW_ASSIST_DIS_AND_SSC_VAL);

	/* Set X1 TX swing compensation to be level 10 */
	combphy_write(priv->peri_base + phy_offset,
		X1_TX_SWING_COMP_ADDR, X1_TX_SWING_COMP_VAL);

	/* Set X1 RX CDR direct trim & EQ peaking bit[0] */
	combphy_write(priv->peri_base + phy_offset,
		X1_CDR_DIRECT_TRIM_EQ_PEAKING_ADDR, X1_CDR_DIRECT_TRIM_EQ_PEAKING_VAL);

	/* Disable X1 all DFE for 8G & 10G */
	combphy_write(priv->peri_base + phy_offset,
		X1_DFE_DIS_8G10G_ADDR, X1_DFE_DIS_8G10G_VAL);

	/* Set X1 RX EQ swing & EQ peaking bit[1] */
	combphy_write(priv->peri_base + phy_offset,
		EQ_SWING_INC_PEAK_FREQ_ADDR, EQ_SWING_INC_PEAK_FREQ_VAL);

	/* Set X1 TX PLL charge pump current to be 1.33uA */
	combphy_write(priv->peri_base + phy_offset,
		X1_TXPLL_TRIM_ADDR, X1_TXPLL_TRIM_VAL);

	/* Set X1 reference PLL to be 100MHz */
	combphy_write(priv->peri_base + phy_offset,
		X1_REF_CLK_100N250_ADDR, X1_REF_CLK_100N250_VAL);

	/* Set X1 EQ initial value to be 0x2a */
	combphy_write(priv->peri_base + phy_offset,
		X1_EQ_INIT_MANUAL_SET1_ADDR, X1_EQ_INIT_MANUAL_SET1_VAL);
	udelay(1); /* delay 1 us */

	combphy_write(priv->peri_base + phy_offset,
		X1_EQ_INIT_PWON_CDR_MANUAL_SET1_ADDR,
		X1_EQ_INIT_PWON_CDR_MANUAL_SET1_VAL);
	udelay(1); /* delay 1 us */

	combphy_write(priv->peri_base + phy_offset,
		X1_EQ_INIT_MANUAL_SET0_ADDR, X1_EQ_INIT_MANUAL_SET0_VAL);
	udelay(1); /* delay 1 us */

	combphy_write(priv->peri_base + phy_offset,
		X1_EQ_INIT_PWON_CDR_MANUAL_SET0_ADDR,
		X1_EQ_INIT_PWON_CDR_MANUAL_SET0_VAL);
}

static void nano_phy_x4phy_lanec_usb_eye(const struct ups_phy_priv *priv)
{
	/* Disable X4 slew assist and SSC offset down 200ppm */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
		X4_LANEC_SLEW_ASSIST_DIS_AND_SSC_ADDR,
		X4_LANEC_SLEW_ASSIST_DIS_AND_SSC_VAL);

	/* Set X4 TX swing compensation to be level 10 */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
		X4_LANEC_TW_SWING_COMP_ADDR, X4_LANEC_TW_SWING_COMP_VAL);

	/* Set X4 RX CDR direct trim & EQ peaking bit[0] */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
		X4_LANEC_CDR_DIRECT_TRIM_ADDR, X4_LANEC_CDR_DIRECT_TRIM_VAL);

	/* Disable X4 all DFE for 8G & 10G */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
		X4_LANEC_DFE_DIS_8G10G_ADDR, X4_LANEC_DFE_DIS_8G10G_VAL);

	/* Set X4 RX EQ swing & EQ peaking bit[1] */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
		X4_LANEC_EQ_SWING_ADDR, X4_LANEC_EQ_SWING_VAL);

	/* Set X4 TX PLL charge pump current to be 1.33uA */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
		X4_LANEC_TXPLL_TRIM_ADDR, X4_LANEC_TXPLL_TRIM_VAL);

	/* Set X4 reference PLL to be 100MHz */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
		X4_LANEC_REF_CLK_100N250_ADDR, X4_LANEC_REF_CLK_100N250_VAL);

	/* Set X4 EQ initial value to be 0x2a */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
		X4_LANEC_EQ_INIT_MANUAL_SET1_ADDR, X4_LANEC_EQ_INIT_MANUAL_SET1_VAL);
	udelay(1); /* delay 1 us */

	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
		X4_LANEC_EQ_INIT_PWON_CDR_MANUAL_SET1_ADDR,
		X4_LANEC_EQ_INIT_PWON_CDR_MANUAL_SET1_VAL);
	udelay(1); /* delay 1 us */

	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
		X4_LANEC_EQ_INIT_MANUAL_SET0_ADDR, X4_LANEC_EQ_INIT_MANUAL_SET0_VAL);
	udelay(1); /* delay 1 us */

	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
		X4_LANEC_EQ_INIT_PWON_CDR_MANUAL_SET0_ADDR,
		X4_LANEC_EQ_INIT_PWON_CDR_MANUAL_SET0_VAL);
}

static void nano_phy_x4phy_laned_usb_eye(const struct ups_phy_priv *priv)
{
	/* Disable X4 slew assist and SSC offset down 200ppm */
	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_SLEW_ASSIST_DIS_AND_SSC_ADDR,
		X4_LANED_SLEW_ASSIST_DIS_AND_SSC_VAL);

	/* Set X4 TX swing compensation to be level 10 */
	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_TW_SWING_COMP_ADDR, X4_LANED_TW_SWING_COMP_VAL);

	/* Set X4 RX CDR direct trim & EQ peaking bit[0] */
	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_CDR_DIRECT_TRIM_ADDR, X4_LANED_CDR_DIRECT_TRIM_VAL);

	/* Disable X4 all DFE for 8G & 10G */
	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_DFE_DIS_8G10G_ADDR, X4_LANED_DFE_DIS_8G10G_VAL);

	/* Set X4 RX EQ swing & EQ peaking bit[1] */
	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_EQ_SWING_ADDR, X4_LANED_EQ_SWING_VAL);

	/* Set X4 TX PLL charge pump current to be 1.33uA */
	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_TXPLL_TRIM_ADDR, X4_LANED_TXPLL_TRIM_VAL);

	/* Set X4 reference PLL to be 100MHz */
	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_REF_CLK_100N250_ADDR, X4_LANED_REF_CLK_100N250_VAL);

	/* Set inv_rxcdrclk to invert the polarity of CDR clock at input from
	 * analog to PCS, this is for X4 LaneD only */
	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_INV_RXCDRCLK_ADDR, X4_LANED_INV_RXCDRCLK_VAL);

	/* Set X4 EQ initial value to be 0x2a */
	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_EQ_INIT_MANUAL_SET1_ADDR, X4_LANED_EQ_INIT_MANUAL_SET1_VAL);
	udelay(1); /* delay 1 us */

	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_EQ_INIT_PWON_CDR_MANUAL_SET1_ADDR,
		X4_LANED_EQ_INIT_PWON_CDR_MANUAL_SET1_VAL);
	udelay(1); /* delay 1 us */

	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_EQ_INIT_MANUAL_SET0_ADDR,
		X4_LANED_EQ_INIT_MANUAL_SET0_VAL);
	udelay(1); /* delay 1 us */

	combphy2_write(priv->phy_base + PERI_COMBOPHY2_CTRL1,
		X4_LANED_EQ_INIT_PWON_CDR_MANUAL_SET0_ADDR,
		X4_LANED_EQ_INIT_PWON_CDR_MANUAL_SET0_VAL);
}

static int nano_phy_usb_common_init(const struct ups_phy_priv *priv,
	u32 reg, u32 u3_disable_bit)
{
	int ret;
	u32 val;

	val = phy_readl(priv->peri_base + reg);
	val &= ~(u3_disable_bit);
	if (priv->force_5g)
		val |= PERI_USB3_PORT_FORCE_5G;
	phy_writel(val, priv->peri_base + reg);

	ret = clk_prepare_enable(priv->phy_clk);
	if (ret != 0) {
		ups_phy_err("clk prepare and enable failed\n");
		return -1;
	}

	return 0;
}

static int nano_phy_combophy0_usb_power_on(struct phy *phy)
{
	int ret;
	u32 val;
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	nano_phy_get_mode(priv, priv->peri_base + PERI_COMBPHY0_CTRL0,
		COMBPHY0_MODE_MASK, COMBPHY0_MODE_OFFSET);

	if (priv->mode == UPS_PHY_MODE_USB) {
		ret = nano_phy_usb_common_init(priv, PERI_USB31_CTRL_CFG0,
			PERI_USB3_PORT_DISABLE);
		if (ret < 0) {
			ups_phy_err("nano combophy0 init failed.\n");
			return -1;
		}

		val = phy_readl(priv->peri_base + PERI_USB31_CTRL_CFG0);
		/* both cs and cs ec need close ovrcur */
		val &= ~PERI_PORT_OVRCUR_EN;
		if (!chip_type_d()) {
			/* because cs chip X1 combphy bug, disable u3 */
			val |= PERI_USB3_PORT_DISABLE;
		}
		phy_writel(val, priv->peri_base + PERI_USB31_CTRL_CFG0);

		nano_phy_x1phy_usb_eye(priv, PERI_COMBOPHY0_CTRL1);
	}

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_combophy0_usb_power_off(struct phy *phy)
{
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	nano_phy_get_mode(priv, priv->peri_base + PERI_COMBPHY0_CTRL0,
		COMBPHY0_MODE_MASK, COMBPHY0_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_USB) {
		clk_disable_unprepare(priv->phy_clk);
	}

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_combophy1_usb_power_on(struct phy *phy)
{
	int ret;
	u32 val;
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	ret = nano_phy_usb_common_init(priv, PERI_USB31_CTRL_CFG1,
		PERI_USB3_PORT_DISABLE);
	if (ret < 0) {
		ups_phy_err("nano combophy1 init failed.\n");
		return -1;
	}

	val = phy_readl(priv->peri_base + PERI_USB31_CTRL_CFG1);
	/* both cs and cs ec need close ovrcur */
	val &= ~PERI_PORT_OVRCUR_EN;
	if (!chip_type_d()) {
		/* because cs chip X1 combphy bug, disable u3 */
		val |= PERI_USB3_PORT_DISABLE;
	}
	phy_writel(val, priv->peri_base + PERI_USB31_CTRL_CFG1);

	nano_phy_x1phy_usb_eye(priv, PERI_COMBOPHY1_CTRL1);

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_combophy22_usb_power_on(struct phy *phy)
{
	int ret;
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY22_SEL_MASK, COMBOPHY2_2_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_USB) {
		ret = nano_phy_usb_common_init(priv, PERI_USB2_CTRL_CFG1,
			PERI_USB3_PORT_DISABLE_CSU30);
		if (ret < 0) {
			ups_phy_err("nano combophy22 init failed.\n");
			return -1;
		}

		nano_phy_x4phy_lanec_usb_eye(priv);
	}

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_combophy22_usb_power_off(struct phy *phy)
{
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY22_SEL_MASK, COMBOPHY2_2_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_USB) {
		clk_disable_unprepare(priv->phy_clk);
	}

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_combophy23_usb_power_on(struct phy *phy)
{
	int ret;
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY23_SEL_MASK, COMBOPHY2_3_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_USB) {
		ret = nano_phy_usb_common_init(priv, PERI_USB31_CTRL_CFG2,
			PERI_USB3_PORT_DISABLE);
		if (ret < 0) {
			ups_phy_err("nano combophy23 init failed.\n");
			return -1;
		}

		nano_phy_x4phy_laned_usb_eye(priv);
	}

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_combophy23_usb_power_off(struct phy *phy)
{
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY23_SEL_MASK, COMBOPHY2_3_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_USB) {
		clk_disable_unprepare(priv->phy_clk);
	}

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_x4phy_pcie_config(const struct ups_phy_priv *priv, u32 lane)
{
	int ret;
	u32 off = lane * 0x40; /* step is 0x40 for per lane */
	struct clk *clk = NULL;

	ups_phy_dbg("+++\n");

	switch (lane) {
	case COMBOPHY2_LANE0:
		clk = priv->phy_clk;
		break;
	case COMBOPHY2_LANE1:
		clk = priv->phy_clk1;
		break;
	case COMBOPHY2_LANE2:
		clk = priv->phy_clk2;
		break;
	case COMBOPHY2_LANE3:
		clk = priv->phy_clk3;
		break;
	default:
		break;
	}

	/* enable clk */
	ret = clk_prepare_enable(clk);
	if (ret != 0) {
		ups_phy_err("lane %d pcie clk enable failed\n", lane);
		return -1;
	}

	/* SLEW_ASSIST_DIS=1'b1 */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x04, 0x10);

	/* CDR_DIRECT_TRIM=2'b11, EQ_PEAKING=2'b00 */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x10, 0x39);

	/* DISABLE_TAP1_DFE */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x1b, 0x01);

	/* EQ_SWING=1'b1, EQ_PEAKING=2'b00 */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x12, 0x46);

	/* ls/fs/hs default */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x14, EQ_DEFAULT1);
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x15, EQ_DEFAULT1);
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x16, EQ_DEFAULT1);

	/* pwon_cdr_manual=1 */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x05, 0x10);

	udelay(20); /* delay 20 us */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x14, EQ_DEFAULT2);
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x15, EQ_DEFAULT2);
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x16, EQ_DEFAULT2);

	/* pwon_cdr_manual=0 */
	combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x05, 0x00);

	/* open spread spectrum clocking */
	if (priv->ssc)
		combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1, off + 0x04, 0x18);

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_lane0_pcie_init(struct ups_phy_priv *priv)
{
	u32 val;

	/* phy lane0 RX_TERMINATION=1'b1 */
	val = phy_readl(priv->peri_base + PERI_COMBPHY2_CFG0);
	val |= PERI_COMBPHY2_0_RX_TERMINATION;
	val |= PERI_COMBPHY2_0_CLK_REQ;
	phy_writel(val, priv->peri_base + PERI_COMBPHY2_CFG0);

	return nano_phy_x4phy_pcie_config(priv, COMBOPHY2_LANE0);
}

static int nano_phy_lane1_pcie_init(struct ups_phy_priv *priv)
{
	u32 val;

	/* phy lane2 RX_TERMINATION=1'b1 */
	val = phy_readl(priv->peri_base + PERI_COMBPHY2_CFG1);
	val |= PERI_COMBPHY2_1_RX_TERMINATION;
	val |= PERI_COMBPHY2_1_CLK_REQ;
	phy_writel(val, priv->peri_base + PERI_COMBPHY2_CFG1);

	return nano_phy_x4phy_pcie_config(priv, COMBOPHY2_LANE1);
}

static int nano_phy_lane2_pcie_init(struct ups_phy_priv *priv)
{
	u32 val;

	/* phy lane2 RX_TERMINATION=1'b1 */
	val = phy_readl(priv->peri_base + PERI_COMBPHY2_CFG2);
	val |= PERI_COMBPHY2_2_RX_TERMINATION;
	val |= PERI_COMBPHY2_2_CLK_REQ;
	phy_writel(val, priv->peri_base + PERI_COMBPHY2_CFG2);

	return nano_phy_x4phy_pcie_config(priv, COMBOPHY2_LANE2);
}

static int nano_phy_lane3_pcie_init(struct ups_phy_priv *priv)
{
	u32 val;

	/* phy lane3 RX_TERMINATION=1'b1 */
	val = phy_readl(priv->peri_base + PERI_COMBPHY2_CFG3);
	val |= PERI_COMBPHY2_3_RX_TERMINATION;
	val |= PERI_COMBPHY2_3_CLK_REQ;
	phy_writel(val, priv->peri_base + PERI_COMBPHY2_CFG3);

	return nano_phy_x4phy_pcie_config(priv, COMBOPHY2_LANE3);
}

static int nano_phy_pcie0_power_on(struct phy *phy)
{
	int ret;
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1, COMBPHY20_SEL_MASK,
		COMBOPHY2_0_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		ret = nano_phy_lane0_pcie_init(priv);
		if (ret != 0)
			return ret;
	}

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY21_SEL_MASK, COMBOPHY2_1_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		ret = nano_phy_lane1_pcie_init(priv);
		if (ret != 0)
			return ret;
	}

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY22_SEL_MASK, COMBOPHY2_2_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		ret = nano_phy_lane2_pcie_init(priv);
		if (ret != 0)
			return ret;
	} else {
		/* if lane2 is not pcie, then lane3 is not belonging to pcie0 */
		return 0;
	}

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY23_SEL_MASK, COMBOPHY2_3_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		ret = nano_phy_lane3_pcie_init(priv);
		if (ret != 0)
			return ret;
	}

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_pcie0_power_off(struct phy *phy)
{
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY20_SEL_MASK, COMBOPHY2_0_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		clk_disable_unprepare(priv->phy_clk);
	}

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY21_SEL_MASK, COMBOPHY2_1_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		clk_disable_unprepare(priv->phy_clk1);
	}

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY22_SEL_MASK, COMBOPHY2_2_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		clk_disable_unprepare(priv->phy_clk2);
	} else {
		ups_phy_dbg("---\n");
		/* if lane2 is not pcie, then lane3 is not belonging to pcie0 */
		return 0;
	}

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY23_SEL_MASK, COMBOPHY2_3_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		clk_disable_unprepare(priv->phy_clk3);
	}

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_combophy0_pcie_config(const struct ups_phy_priv *priv)
{
	int ret;

	/* enable clk */
	ret = clk_prepare_enable(priv->phy_clk);
	if (ret != 0) {
		ups_phy_err("combophy0 pcie clk enable failed\n");
		return -1;
	}

	/* SLEW_ASSIST_DIS=1'b1 */
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x04, 0x10);

	/* CDR_DIRECT_TRIM=2'b11, EQ_PEAKING=2'b00 */
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x10, 0x39);

	/* DISABLE_TAP1_DFE */
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x1b, 0x01);

	/* EQ_SWING=1'b1, EQ_PEAKING=2'b00 */
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x12, 0x46);

	/* ls/fs/hs default */
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x14, EQ_DEFAULT1);
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x15, EQ_DEFAULT1);
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x16, EQ_DEFAULT1);

	/* pwon_cdr_manual=1 */
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x05, 0x10);

	udelay(20); /* delay 20 us */
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x14, EQ_DEFAULT2);
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x15, EQ_DEFAULT2);
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x16, EQ_DEFAULT2);

	/* pwon_cdr_manual=0 */
	combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x05, 0x00);

	/* open spread spectrum clocking */
	if (priv->ssc)
		combphy_write(priv->peri_base + PERI_COMBOPHY0_CTRL1, 0x04, 0x08);

	return 0;
}

static int nano_phy_pcie1_power_on(struct phy *phy)
{
	u32 val;
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	nano_phy_get_mode(priv, priv->peri_base + PERI_COMBPHY0_CTRL0,
		COMBPHY0_MODE_MASK, COMBPHY0_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		/* combphy0 RX_TERMINATION=1'b1 */
		val = phy_readl(priv->peri_base + PERI_COMBPHY0_CTRL0);
		val |= PERI_COMBPHY0_RX_TERMINATION;
		val |= PERI_COMBPHY0_WIDTH;
		val |= PERI_COMBPHY0_CLK_REQ;
		phy_writel(val, priv->peri_base + PERI_COMBPHY0_CTRL0);

		return nano_phy_combophy0_pcie_config(priv);
	}

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY22_SEL_MASK, COMBOPHY2_2_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		ups_phy_info("combophy2 is x4 mode, don't init lane3 alone\n");
		return 0;
	}

	/* if combphy0 is not pcie mode, try combophy2_3 */
	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY23_SEL_MASK, COMBOPHY2_3_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		val = phy_readl(priv->peri_base + PERI_CTRL_1);
		val |= PCIEX1CTRL_SEL;
		phy_writel(val, priv->peri_base + PERI_CTRL_1);

		/* phy lane3 RX_TERMINATION=1'b1 */
		val = phy_readl(priv->peri_base + PERI_COMBPHY2_CFG3);
		val |= PERI_COMBPHY2_3_RX_TERMINATION;
		val |= PERI_COMBPHY2_3_CLK_REQ;
		phy_writel(val, priv->peri_base + PERI_COMBPHY2_CFG3);

		return nano_phy_x4phy_pcie_config(priv, COMBOPHY2_LANE3);
	}

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_pcie1_power_off(struct phy *phy)
{
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	nano_phy_get_mode(priv, priv->peri_base + PERI_COMBPHY0_CTRL0,
		COMBPHY0_MODE_MASK, COMBPHY0_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		clk_disable_unprepare(priv->phy_clk);
		return 0;
	}

	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY22_SEL_MASK, COMBOPHY2_2_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		ups_phy_info("combophy2 is x4 mode, don't deinit lane3 alone\n");
		return 0;
	}

	/* if combphy0 is not pcie mode, try combophy2_3 */
	nano_phy_get_mode(priv, priv->peri_base + PERI_CTRL_1,
		COMBPHY23_SEL_MASK, COMBOPHY2_3_MODE_OFFSET);
	if (priv->mode == UPS_PHY_MODE_PCIE) {
		clk_disable_unprepare(priv->phy_clk3);
	}

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_power_on(struct phy *phy)
{
	int ret;
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	ret = clk_prepare_enable(priv->phy_clk);
	if (ret != 0) {
		ups_phy_err("nano phy clk prepare and enable failed\n");
		return -1;
	}

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_power_off(struct phy *phy)
{
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	clk_disable_unprepare(priv->phy_clk);

	return 0;
}

static unsigned int nano_phy_get_sata_port_map(
	struct ups_phy_priv *priv)
{
	u32 val;
	u32 port_map = 0x0;

	val = phy_readl(priv->peri_base + PERI_CTRL_1);
	if (((val & COMBPHY20_SEL_MASK) >> COMBOPHY2_0_MODE_OFFSET) == COMBOPHY_MODE_SATA)
		port_map |= SATA_PORT0_MAP;
	if (((val & COMBPHY21_SEL_MASK) >> COMBOPHY2_1_MODE_OFFSET) == COMBOPHY_MODE_SATA)
		port_map |= SATA_PORT1_MAP;
	if (((val & COMBPHY22_SEL_MASK) >> COMBOPHY2_2_MODE_OFFSET) == COMBOPHY_MODE_SATA)
		port_map |= SATA_PORT2_MAP;
	if (((val & COMBPHY23_SEL_MASK) >> COMBOPHY2_3_MODE_OFFSET) == COMBOPHY_MODE_SATA)
		port_map |= SATA_PORT3_MAP;

	ups_phy_dbg("sata port map = 0x%x", port_map);

	return port_map;
}

static void nano_phy_sata_ssc_config(struct ups_phy_priv *priv,
	int port_num)
{
	if (priv->ssc) {
		/* set bit3 to 0 to enable sata ssc, ssc_reduce_swing set to 1,
		 * ans set ssc offset to 0x3 */
		combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
			port_num * NANO_PHY_PORT_LEN + SSC_ADDR_OFFSET, 0x7);
	} else {
		/* set bit3 to 1 to disable sata ssc */
		combphy2_write(priv->peri_base + PERI_COMBOPHY2_CTRL1,
			port_num * NANO_PHY_PORT_LEN + SSC_ADDR_OFFSET, 0x8);
	}
}

static void nano_phy_sata_config(struct ups_phy_priv *priv)
{
	if (priv->port_map & SATA_PORT0_MAP)
		nano_phy_sata_ssc_config(priv, 0x0);

	if (priv->port_map & SATA_PORT1_MAP)
		nano_phy_sata_ssc_config(priv, 0x1);

	if (priv->port_map & SATA_PORT2_MAP)
		nano_phy_sata_ssc_config(priv, 0x2);

	if (priv->port_map & SATA_PORT3_MAP)
		nano_phy_sata_ssc_config(priv, 0x3);
}

static int nano_phy_sata_power_on(struct phy *phy)
{
	int ret;
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	ups_phy_dbg("+++\n");

	ret = clk_prepare_enable(priv->phy_clk);
	if (ret != 0) {
		ups_phy_err("nano phy clk prepare failed\n");
		return -1;
	}

	nano_phy_sata_config(priv);

	ups_phy_dbg("---\n");

	return 0;
}

static int nano_phy_sata_power_off(struct phy *phy)
{
	struct ups_phy_priv *priv = phy_get_drvdata(phy);

	clk_disable_unprepare(priv->phy_clk);

	return 0;
}

static void nano_phy_x4phy_dump(ups_phy_dump_t dump,
	struct ups_phy_priv *priv)
{
	dump(priv, priv->peri_base, 0, 256); /* 4lane, read 256 byte */
}

static void nano_phy_combophy0_dump(ups_phy_dump_t dump,
	struct ups_phy_priv *priv)
{
	dump(priv, priv->peri_base, 0, 64); /* 1lane, read 64 byte */
}

static struct ups_phy_ops g_nano_phy_common_ops = {
	.phy_ops.power_on = nano_phy_power_on,
	.phy_ops.power_off = nano_phy_power_off,
};

static struct ups_phy_ops g_nano_phy_combophy0_ops = {
	.phy_ops.power_on = nano_phy_combophy0_usb_power_on,
	.phy_ops.power_off = nano_phy_combophy0_usb_power_off,
};

static struct ups_phy_ops g_nano_phy_combophy1_ops = {
	.phy_ops.power_on = nano_phy_combophy1_usb_power_on,
	.phy_ops.power_off = nano_phy_power_off,
};

static struct ups_phy_ops g_nano_phy_combophy22_ops = {
	.phy_ops.power_on = nano_phy_combophy22_usb_power_on,
	.phy_ops.power_off = nano_phy_combophy22_usb_power_off,
};

static struct ups_phy_ops g_nano_phy_combophy23_ops = {
	.phy_ops.power_on = nano_phy_combophy23_usb_power_on,
	.phy_ops.power_off = nano_phy_combophy23_usb_power_off,
};

static struct ups_phy_ops g_nano_phy_pcie0_ops = {
	.phy_ops.power_on = nano_phy_pcie0_power_on,
	.phy_ops.power_off = nano_phy_pcie0_power_off,
	.ups_phy_read = combphy2_read,
	.ups_phy_write = combphy2_write,
	.ups_phy_dump = nano_phy_x4phy_dump,
};

static struct ups_phy_ops g_nano_phy_pcie1_ops = {
	.phy_ops.power_on = nano_phy_pcie1_power_on,
	.phy_ops.power_off = nano_phy_pcie1_power_off,
	.ups_phy_read = combphy_read,
	.ups_phy_write = combphy_write,
	.ups_phy_dump = nano_phy_combophy0_dump,
};

static struct ups_phy_ops g_nano_phy_sata_ops = {
	.phy_ops.power_on = nano_phy_sata_power_on,
	.phy_ops.power_off = nano_phy_sata_power_off,
	.ups_phy_get_port_map = nano_phy_get_sata_port_map,
	.ups_phy_read = combphy2_read,
	.ups_phy_write = combphy2_write,
	.ups_phy_dump = nano_phy_x4phy_dump,
};

static struct of_device_id g_ups_nano_phy_of_match[] = {
	{
		.compatible = "combophy,common",
		.data = &g_nano_phy_common_ops
	},
	{
		.compatible = "combophy,combophy0",
		.data = &g_nano_phy_combophy0_ops
	},
	{
		.compatible = "combophy,combophy1",
		.data = &g_nano_phy_combophy1_ops
	},
	{
		.compatible = "combophy,combophy2_2",
		.data = &g_nano_phy_combophy22_ops
	},
	{
		.compatible = "combophy,combophy2_3",
		.data = &g_nano_phy_combophy23_ops
	},
	{
		.compatible = "combophy,pcie0_phy",
		.data = &g_nano_phy_pcie0_ops
	},
	{
		.compatible = "combophy,pcie1_phy",
		.data = &g_nano_phy_pcie1_ops
	},
	{
		.compatible = "combophy,sata_phy",
		.data = &g_nano_phy_sata_ops
	},
	{},
};

struct of_device_id* __attribute__((weak)) ups_nano_phy_get_of_device_id(int *num)
{
	*num = (sizeof(g_ups_nano_phy_of_match) / sizeof(struct of_device_id)) - 1;
	ups_phy_info("nano phy num = %d\n", *num);
	return of_match_ptr(g_ups_nano_phy_of_match);
}

