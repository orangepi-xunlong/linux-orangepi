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

#define DRVNAME    "[ups-phy-common]"
#define pr_fmt(fmt) DRVNAME ": " fmt

#include "phy.h"
#include "reg_common.h"

#ifdef CONFIG_ARCH_HIWING
#include "reg_hiwingv500.h"
#else
#include "reg_default.h"
#endif

unsigned int combphy_read(void __iomem *addr, u32 offset)
{
	u32 val;

	val = phy_readl(addr + PERI_COMBOPHY0_CTRL1);
	val |= PERI_COMBPHY0_TEST_RST_N;
	val &= ~PERI_COMBPHY_TEST_ADDR;
	val &= ~PERI_COMBPHY_TEST_I;
	val |= (offset << 0);
	phy_writel(val, addr + PERI_COMBOPHY0_CTRL1);

	val = phy_readl(addr + PERI_COMBOPHY0_CTRL1);
	val &= PERI_COMBPHY_TEST_O;
	val = val >> 24; /* right shift 24 bits */

	return val;
}

unsigned int combphy2_read(void __iomem *addr, u32 offset)
{
	u32 val;

	val = phy_readl(addr + PERI_COMBOPHY2_CTRL);
	val |= PERI_COMBPHY20_TEST_RST_N;
	val |= PERI_COMBPHY21_TEST_RST_N;
	val |= PERI_COMBPHY22_TEST_RST_N;
	val |= PERI_COMBPHY23_TEST_RST_N;
	val &= ~PERI_COMBPHY_TEST_ADDR;
	val &= ~PERI_COMBPHY_TEST_I;
	val |= (offset << 0);
	phy_writel(val, addr + PERI_COMBOPHY2_CTRL);

	val = phy_readl(addr + PERI_COMBOPHY2_CTRL);
	val &= PERI_COMBPHY_TEST_O;
	val = val >> 24; /* right shift 24 bits */

	return val;
}

void combphy_write(void __iomem *reg, u32 addr, u32 value)
{
	u32 val;

	val = phy_readl(reg);
	val |= PERI_COMBPHY0_TEST_RST_N; /* Combophy0,1 just l lane */
	val &= ~PERI_COMBPHY_TEST_ADDR;
	val &= ~PERI_COMBPHY_TEST_I;
	val |= (addr << PERI_COMBPHY_ADDR_OFFSET);
	val |= (value << PERI_COMBPHY_DATA_OFFSET);
	phy_writel(val, reg);

	val = phy_readl(reg);
	val |= PERI_COMBPHY_TEST_WRITE;
	phy_writel(val, reg);
	ups_phy_dbg("ComboPHY write:addr(%#x),value(%#x)\n", addr, value);
	val = phy_readl(reg);
	val &= ~PERI_COMBPHY_TEST_WRITE;
	phy_writel(val, reg);
}

void combphy2_write(void __iomem *reg, u32 addr, u32 value)
{
	u32 val;

	/* Combphy2 is 4 lanes, need configure this */
	val = phy_readl(reg);
	val |= PERI_COMBPHY20_TEST_RST_N;
	val |= PERI_COMBPHY21_TEST_RST_N;
	val |= PERI_COMBPHY22_TEST_RST_N;
	val |= PERI_COMBPHY23_TEST_RST_N;
	phy_writel(val, reg);

	combphy_write(reg, addr, value);
}
