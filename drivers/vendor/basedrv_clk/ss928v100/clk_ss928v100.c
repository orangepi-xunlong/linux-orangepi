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

#include <dt-bindings/clock/basedrv-clock.h>
#include <asm/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/string.h>
#include <linux/slab.h>

#include "../basedrv_clk.h"
#include "clk_ss928v100.h"


#define REG_PERI_CRG3665_USB3_PHY0   0x3944
#define REG_PERI_CRG3673_USB3_PHY1   0x3964

static struct basedrv_clk_hw g_clks_hw[] = {
	clk(PERI_CRG3664_USB30_CTRL0,  0x0, 0x0, 0x0, 0, &g_clk_ops_usb30_host),
	clk(PERI_CRG3672_USB30_CTRL1, 0x0, 0x0, 0x0, 0, &g_clk_ops_usb30_drd),
	clk(PERI_CRG3632_USB2_PHY0,  0x0, 0x0, 0x0, 0, &g_clk_ops_xvpphy0),
	clk(PERI_CRG3640_USB2_PHY1, 0x0, 0x0, 0x0, 0, &g_clk_ops_xvpphy1),
	clk_shared(PERI_CRG3665_COMBPHY0_CLK, REG_PERI_CRG3665_USB3_PHY0, 0x0, 0x0,
		0x0, 0, &g_clk_ops_combophy0),
	clk_shared(PERI_CRG3673_COMBPHY1_CLK, REG_PERI_CRG3673_USB3_PHY1, 0x0, 0x0,
		0x0, 0, &g_clk_ops_combophy1),
};

static unsigned long ss928v100_basedrv_clk_recalc_rate(struct clk_hw *hw,
	unsigned long parent_rate)
{
	return 0;
}

static int ss928v100_basedrv_clk_set_rate(struct clk_hw *hw, unsigned long drate,
	unsigned long parent_rate)
{
	return 0;
}

static int ss928v100_basedrv_clk_get_phase(struct clk_hw *hw)
{
	return 0;
}

static int ss928v100_basedrv_clk_set_phase(struct clk_hw *hw, int degrees)
{
	return 0;
}

static int ss928v100_basedrv_clk_enable(struct clk_hw *hw)
{
	basedrv_clk_enable(hw);
	ss928v100_basedrv_clk_recalc_rate(hw, 0);
	return 0;
}

static struct clk_ops g_clk_ops = {
	.enable = ss928v100_basedrv_clk_enable,
	.recalc_rate = ss928v100_basedrv_clk_recalc_rate,
	.set_rate = ss928v100_basedrv_clk_set_rate,
	.get_phase = ss928v100_basedrv_clk_get_phase,
	.set_phase = ss928v100_basedrv_clk_set_phase,
};

static void __init ss928v100_basedrv_clocks_init(struct device_node *np)
{
	int ix;

	for (ix = 0; ix < ARRAY_SIZE(g_clks_hw); ix++) {
		struct basedrv_clk_hw *hw = &g_clks_hw[ix];
		struct clk_ops *ops = hw->ops;

		if (ops == NULL) {
			continue;
		}

		if (ops->enable == NULL) {
			ops->enable = ss928v100_basedrv_clk_enable;
		}

		if (ops->recalc_rate == NULL) {
			ops->recalc_rate = ss928v100_basedrv_clk_recalc_rate;
		}
	}

	basedrv_clocks_init(np, g_clks_hw, ARRAY_SIZE(g_clks_hw),
		CLK_MAX >> IDX_TO_CLK_NUM, &g_clk_ops);
}
CLK_OF_DECLARE(basedrv_clk, "basedrv-ip,clock", ss928v100_basedrv_clocks_init);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("huanglong");
