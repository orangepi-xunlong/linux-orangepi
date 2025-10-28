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

#define DRVNAME    "[ss626-nano-phy]"
#define pr_fmt(fmt) DRVNAME ": " fmt

#include "../phy.h"

#define HP_UPS_PHY_CTRL3 0x88
#define HP_UPS_PHY_CTRL4 0x8C

#define UPS_PHY_TEST_O_MASK (0xffU << 24)
#define UPS_PHY_TEST_O_OFF  24
#define UPS_PHY_TEST_I_MASK (0xffU << 16)
#define UPS_PHY_TEST_I_OFF  16
#define UPS_PHY_TEST_ADDR_MASK (0xffU << 8)
#define UPS_PHY_TEST_ADDR_OFF  8
#define UPS_PHY_TEST_WRITE  BIT(0)

#define UPS_MODE_CASE0 0
#define UPS_MODE_CASE1 1
#define UPS_MODE_CASE2 2
#define UPS_MODE_CASE3 3
#define UPS_MODE_CASE4 4
#define UPS_MODE_CASE5 5

#define SYS_STAT_REG  0x0018
#define UPS_MODE_MASK (BIT(16) | BIT(17) | BIT(18))
#define UPS_MODE_OFF  16

static unsigned int upsphy_read(void __iomem *reg, u32 addr)
{
	u32 val;

	val = phy_readl(reg);
	val &= ~UPS_PHY_TEST_ADDR_MASK;
	val &= ~UPS_PHY_TEST_I_MASK;
	val |= (addr << UPS_PHY_TEST_ADDR_OFF);
	phy_writel(val, reg);

	val = phy_readl(reg);
	val &= UPS_PHY_TEST_O_MASK;
	val = val >> UPS_PHY_TEST_O_OFF;

	return val;
}

static void upsphy_write(void __iomem *reg, u32 addr, u32 value)
{
	u32 val;

	val = phy_readl(reg);
	val &= ~UPS_PHY_TEST_ADDR_MASK;
	val &= ~UPS_PHY_TEST_I_MASK;
	val |= (addr << UPS_PHY_TEST_ADDR_OFF);
	val |= (value << UPS_PHY_TEST_I_OFF);
	phy_writel(val, reg);

	val = phy_readl(reg);
	val |= UPS_PHY_TEST_WRITE;
	phy_writel(val, reg);
	ups_phy_dbg("upsphy_write:addr(%#x),value(%#x)\n", addr, value);
	val = phy_readl(reg);
	val &= ~UPS_PHY_TEST_WRITE;
	phy_writel(val, reg);
}

static void nano_phy_sata_port_config(const struct ups_phy_priv *priv,
	u32 reg_off, u32 addr_off)
{
	/* SSC enable default, if priv->ssc is faulse, close it */
	if (!priv->ssc)
		upsphy_write(priv->phy_base + reg_off, addr_off + 0x02, 0x8);

	/* 1.5G EQ=5'b00000c */
	upsphy_write(priv->phy_base + reg_off, addr_off + 0x0c, 0xc0);

	/* 3G EQ=5'b011000c */
	upsphy_write(priv->phy_base + reg_off, addr_off + 0x0d, 0xd8);

	/* headroom_inc TX_PLL and CDR = 1'b1c */
	upsphy_write(priv->phy_base + reg_off, addr_off + 0x16, 0x3);

	/* PM_TRIM  EN_FREQUENCY_MONITOR = 1'b1c */
	upsphy_write(priv->phy_base + reg_off, addr_off + 0x14, 0x04);

	/* pwdn_6g_idle = 1'b1c */
	upsphy_write(priv->phy_base + reg_off, addr_off + 0x07, 0x04);

	/* TXPLL_TRIM_HBW = 3'b000 */
	upsphy_write(priv->phy_base + reg_off, addr_off + 0x10, 0x20);
}

static unsigned int nano_phy_get_sata_port_map(struct ups_phy_priv *priv)
{
	u32 val;

	val = phy_readl(priv->peri_base + SYS_STAT_REG);
	val = (val & UPS_MODE_MASK) >> UPS_MODE_OFF;
	switch (val) {
	case UPS_MODE_CASE1:
		return 0x1; /* 1 sata port */
	case UPS_MODE_CASE2:
	case UPS_MODE_CASE3:
		return 0x3; /* 2 sata ports */
	case UPS_MODE_CASE4:
		return 0x7; /* 3 sata ports */
	case UPS_MODE_CASE5:
		return 0xf; /* 4 sata ports */
	default:
		break;
	}

	return 0x0;
}

static void nano_phy_sata_config(struct ups_phy_priv *priv)
{
	if (priv->port_map & SATA_PORT0_MAP) /* phy1 and phy2 portb phy addr off is 0x80 */
		nano_phy_sata_port_config(priv, HP_UPS_PHY_CTRL3, 0x80);

	if (priv->port_map & SATA_PORT1_MAP)
		nano_phy_sata_port_config(priv, HP_UPS_PHY_CTRL3, 0x0);

	if (priv->port_map & SATA_PORT2_MAP)
		nano_phy_sata_port_config(priv, HP_UPS_PHY_CTRL4, 0x80);

	if (priv->port_map & SATA_PORT3_MAP)
		nano_phy_sata_port_config(priv, HP_UPS_PHY_CTRL4, 0x0);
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
	if (priv->port_map & SATA_PORT0_MAP) /* phy1 and phy2 portb phy addr off is 0x80 */
		dump(priv, priv->phy_base + HP_UPS_PHY_CTRL3, 0x80, 0x20);
	if (priv->port_map & SATA_PORT1_MAP)
		dump(priv, priv->phy_base + HP_UPS_PHY_CTRL3, 0x0, 0x20);
	if (priv->port_map & SATA_PORT2_MAP)
		dump(priv, priv->phy_base + HP_UPS_PHY_CTRL4, 0x80, 0x20);
	if (priv->port_map & SATA_PORT3_MAP)
		dump(priv, priv->phy_base + HP_UPS_PHY_CTRL4, 0x0, 0x20);
}

static struct ups_phy_ops g_nano_phy_sata_ops = {
	.phy_ops.power_on = nano_phy_sata_power_on,
	.phy_ops.power_off = nano_phy_sata_power_off,
	.ups_phy_get_port_map = nano_phy_get_sata_port_map,
	.ups_phy_read = upsphy_read,
	.ups_phy_write = upsphy_write,
	.ups_phy_dump = nano_phy_x4phy_dump,
};

static struct of_device_id g_ups_nano_phy_of_match[] = {
	{
		.compatible = "combophy,sata_phy",
		.data = &g_nano_phy_sata_ops
	},
	{},
};

struct of_device_id* ups_nano_phy_get_of_device_id(int *num)
{
	*num = (sizeof(g_ups_nano_phy_of_match) / sizeof(struct of_device_id)) - 1;
	ups_phy_info("nano phy num = %d\n", *num);

	return of_match_ptr(g_ups_nano_phy_of_match);
}
