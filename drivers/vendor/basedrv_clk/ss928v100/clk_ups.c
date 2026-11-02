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
#include <linux/delay.h>

#include "../basedrv_clk.h"

#define REG_PERI_CRG3664_USB30_CTRL  0x3940
#define REG_PERI_CRG3672_USB30_CTRL1 0x3960
#define REG_PERI_CRG3632_USB2_PHY0   0x38C0
#define REG_PERI_CRG3640_USB2_PHY1   0x38E0
#define REG_PERI_CRG3665_USB3_PHY0   0x3944
#define REG_PERI_CRG3673_USB3_PHY1   0x3964

#define USB3_CTRL_CRG_DEFAULT_VALUE 0x30001
#define USB2_PHY_CRG_DEFAULT_VALUE  0x57
#define USB3_PHY_CRG_DEFAULT_VALUE  0x13

#define USB3_CRG_PCLK_OCC_SEL (0x1 << 18)
#define USB3_CRG_PIPE_CKEN    (0x1 << 12)
#define USB3_CRG_UTMI_CKEN    (0x1 << 8)
#define USB3_CRG_SUSPEND_CKEN (0x1 << 6)
#define USB3_CRG_REF_CKEN     (0x1 << 5)
#define USB3_CRG_BUS_CKEN     (0x1 << 4)
#define USB3_CRG_SRST_REQ     (0x1 << 0)

#define USB2_PHY_CRG_APB_SREQ (0x1 << 2)
#define USB2_PHY_CRG_TREQ     (0x1 << 1)
#define USB2_PHY_CRG_REQ      (0x1 << 0)

#define USB3_PHY_CRG_TREQ     (0x1 << 1)
#define USB3_PHY_CRG_REQ      (0x1 << 0)

#define COMBPHY_REF_CKEN      (0x1<< 24)
#define COMBPHY_SRST_REQ      (0x1<< 16)

#define USB3_VCC_SRST_REQ     (0x1<< 0)
#define USB3_UTMI_CKSEL       (0x1<< 13)
#define USB3_PCLK_OCC_SEL     (0x1<< 14)

#define PCIE_X2_MODE          (0x0 << 16)
#define USB3_X2_MODE          (0x1 << 16)
#define PORT0U2_PORT1U3_MODE  (0x2 << 16)
#define COMBPHY_MODE_MASK     (0x3 << 16)
#define SYSSTAT               0x18

#define PINOUT_REG_BASE           0x10230000
#define PITOUT_CTRL0_PWREN_OFFSET 0x44
#define PITOUT_CTRL1_PWREN_OFFSET 0X3C
#define PITOUT_CTRL1_VBUS_OFFSET  0x38
#define PINOUT_USB_VAL            0x1201

static unsigned int basedrv_clk_readl(const void __iomem *addr)
{
	unsigned int reg = readl(addr);

	basedrv_clk_dbg("readl(0x%lx) = %#08X\n", (uintptr_t)addr, reg);
	return reg;
}

static void basedrv_clk_writel(unsigned int v, void __iomem *addr)
{
	writel(v, addr);
	basedrv_clk_dbg("writel(0x%lx) = %#08X\n", (uintptr_t)addr, v);
}

typedef enum mode {
	PCIE_X2 = 0,
	USB3_X2,
	USB3_X1,
	UNKOWN_MODE
} combphy_mode;

static void usb_pinout_cfg(void)
{
	void __iomem *addr = NULL;

	addr = ioremap(PINOUT_REG_BASE, 0x1000);
	if (addr == NULL) {
		basedrv_clk_info("map pinout registor failed\n");
		return;
	}

	//basedrv_clk_writel(PINOUT_USB_VAL, addr + PITOUT_CTRL0_PWREN_OFFSET);
	//basedrv_clk_writel(PINOUT_USB_VAL, addr + PITOUT_CTRL1_PWREN_OFFSET);
	basedrv_clk_writel(PINOUT_USB_VAL, addr + PITOUT_CTRL1_VBUS_OFFSET);
	udelay(200); /* delay 200 us to wait vbus stable */

	iounmap(addr);
	addr = NULL;
}

static combphy_mode get_combphy_mode(struct basedrv_clk_hw *clk)
{
	u32 val;

	val = basedrv_clk_readl(clk->peri_ctrl_base + SYSSTAT);
	val &= COMBPHY_MODE_MASK;

	switch (val) {
	case PCIE_X2_MODE:
		return PCIE_X2;
	case PORT0U2_PORT1U3_MODE:
		return USB3_X1;
	case USB3_X2_MODE:
		return USB3_X2;
	default:
		break;
	}

	return UNKOWN_MODE;
}

static int xvpphy0_clk_prepare(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	basedrv_clk_writel(USB2_PHY_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3632_USB2_PHY0);

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3632_USB2_PHY0);
	val &= ~(USB2_PHY_CRG_APB_SREQ | USB2_PHY_CRG_REQ);
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3632_USB2_PHY0);

	basedrv_clk_dbg("---");

	return 0;
}

static void xvpphy0_clk_unprepare(struct clk_hw *hw)
{
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	basedrv_clk_writel(USB2_PHY_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3632_USB2_PHY0);

	basedrv_clk_dbg("---");
}

static int xvpphy0_clk_enable(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3632_USB2_PHY0);
	val &= ~(USB2_PHY_CRG_TREQ);
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3632_USB2_PHY0);

	basedrv_clk_dbg("---");

	return 0;
}

static void xvpphy0_clk_disable(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3632_USB2_PHY0);
	val |= USB2_PHY_CRG_TREQ;
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3632_USB2_PHY0);

	basedrv_clk_dbg("---");
}

static int xvpphy1_clk_prepare(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	basedrv_clk_writel(USB2_PHY_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3640_USB2_PHY1);

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3640_USB2_PHY1);
	val &= ~(USB2_PHY_CRG_APB_SREQ | USB2_PHY_CRG_REQ);
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3640_USB2_PHY1);

	basedrv_clk_dbg("---");

	return 0;
}

static void xvpphy1_clk_unprepare(struct clk_hw *hw)
{
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	basedrv_clk_writel(USB2_PHY_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3640_USB2_PHY1);

	basedrv_clk_dbg("---");
}

static int xvpphy1_clk_enable(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3640_USB2_PHY1);
	val &= ~(USB2_PHY_CRG_TREQ);
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3640_USB2_PHY1);

	basedrv_clk_dbg("---");

	return 0;
}

static void xvpphy1_clk_disable(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3640_USB2_PHY1);
	val |= USB2_PHY_CRG_TREQ;
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3640_USB2_PHY1);

	basedrv_clk_dbg("---");
}

static int combophy0_clk_prepare(struct clk_hw *hw)
{
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	basedrv_clk_writel(USB3_PHY_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3665_USB3_PHY0);

	basedrv_clk_dbg("---");

	return 0;
}

static void combophy0_clk_unprepare(struct clk_hw *hw)
{
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	basedrv_clk_writel(USB3_PHY_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3665_USB3_PHY0);

	basedrv_clk_dbg("---");
}

static int combophy0_clk_enable(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3665_USB3_PHY0);
	val &= ~(USB3_PHY_CRG_TREQ | USB3_PHY_CRG_REQ);
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3665_USB3_PHY0);

	return 0;
}

static void combophy0_clk_disable(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3665_USB3_PHY0);
	val |= (USB3_PHY_CRG_TREQ | USB3_PHY_CRG_REQ);
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3665_USB3_PHY0);
}

static int combophy1_clk_prepare(struct clk_hw *hw)
{
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	basedrv_clk_writel(USB3_PHY_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3673_USB3_PHY1);

	basedrv_clk_dbg("---");

	return 0;
}

static void combophy1_clk_unprepare(struct clk_hw *hw)
{
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	basedrv_clk_writel(USB3_PHY_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3673_USB3_PHY1);

	basedrv_clk_dbg("---");
}

static int combophy1_clk_enable(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3673_USB3_PHY1);
	val &= ~(USB3_PHY_CRG_TREQ | USB3_PHY_CRG_REQ);
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3673_USB3_PHY1);

	return 0;
}

static void combophy1_clk_disable(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3673_USB3_PHY1);
	val |= (USB3_PHY_CRG_TREQ | USB3_PHY_CRG_REQ);
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3673_USB3_PHY1);
}

static int usb30_host_clk_prepare(struct clk_hw *hw)
{
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	usb_pinout_cfg();

	basedrv_clk_writel(USB3_CTRL_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3664_USB30_CTRL);

	basedrv_clk_dbg("---");

	return 0;
}

static void usb30_host_clk_unprepare(struct clk_hw *hw)
{
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	basedrv_clk_writel(USB3_CTRL_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3664_USB30_CTRL);

	basedrv_clk_dbg("---");
}

#define USB3_SUSPENDUSB20_PHY (0x1 << 6)
#define USB3_CTRL0_BASE 0x10300000
#define USB3_GUSB2PHYCFGN   0xc200

static int usb30_host_clk_enable(struct clk_hw *hw)
{
	u32 val;
	combphy_mode mode;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);
	void __iomem *ctrl_base = ioremap(USB3_CTRL0_BASE, 0x10000);

	basedrv_clk_dbg("+++");

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3664_USB30_CTRL);
	mode = get_combphy_mode(clk);
	if (mode == USB3_X2) {
		val &= ~(USB3_CRG_PCLK_OCC_SEL);
	} else {
		val |= USB3_CRG_PCLK_OCC_SEL;
	}
	val |= (USB3_CRG_PIPE_CKEN | USB3_CRG_UTMI_CKEN |
		USB3_CRG_SUSPEND_CKEN | USB3_CRG_REF_CKEN | USB3_CRG_BUS_CKEN);
	val &= ~USB3_CRG_SRST_REQ;
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3664_USB30_CTRL);

	if (ctrl_base == NULL)
		return 0;

	val = basedrv_clk_readl(ctrl_base + USB3_GUSB2PHYCFGN);
	if (mode == USB3_X2) {
		val |= (USB3_SUSPENDUSB20_PHY);
	} else {
		val &= ~(USB3_SUSPENDUSB20_PHY);
	}
	basedrv_clk_writel(val, ctrl_base + USB3_GUSB2PHYCFGN);

	iounmap(ctrl_base);
	ctrl_base = NULL;

	basedrv_clk_dbg("---");

	return 0;
}

static void usb30_host_clk_disable(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3664_USB30_CTRL);
	val |= USB3_CRG_SRST_REQ;
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3664_USB30_CTRL);

	basedrv_clk_dbg("---");
}

static int usb30_drd_clk_prepare(struct clk_hw *hw)
{
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	usb_pinout_cfg();

	basedrv_clk_writel(USB3_CTRL_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3672_USB30_CTRL1);

	basedrv_clk_dbg("---");

	return 0;
}

static void usb30_drd_clk_unprepare(struct clk_hw *hw)
{
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	basedrv_clk_writel(USB3_CTRL_CRG_DEFAULT_VALUE,
		clk->peri_crg_base + REG_PERI_CRG3672_USB30_CTRL1);

	basedrv_clk_dbg("---");
}

static int usb30_drd_clk_enable(struct clk_hw *hw)
{
	u32 val;
	combphy_mode mode;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3672_USB30_CTRL1);
	mode = get_combphy_mode(clk);
	if (mode == USB3_X2 || mode == USB3_X1) {
		val &= ~(USB3_CRG_PCLK_OCC_SEL);
	} else {
		val |= USB3_CRG_PCLK_OCC_SEL;
	}
	val |= (USB3_CRG_PIPE_CKEN | USB3_CRG_UTMI_CKEN |
		USB3_CRG_SUSPEND_CKEN | USB3_CRG_REF_CKEN | USB3_CRG_BUS_CKEN);
	val &= ~USB3_CRG_SRST_REQ;
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3672_USB30_CTRL1);

	basedrv_clk_dbg("---");

	return 0;
}

static void usb30_drd_clk_disable(struct clk_hw *hw)
{
	u32 val;
	struct basedrv_clk_hw *clk = to_basedrv_clk_hw(hw);

	basedrv_clk_dbg("+++");

	val = basedrv_clk_readl(clk->peri_crg_base + REG_PERI_CRG3672_USB30_CTRL1);
	val |= USB3_CRG_SRST_REQ;
	basedrv_clk_writel(val, clk->peri_crg_base + REG_PERI_CRG3672_USB30_CTRL1);

	basedrv_clk_dbg("---");
}

struct clk_ops g_clk_ops_xvpphy0 = {
	.prepare = xvpphy0_clk_prepare,
	.unprepare = xvpphy0_clk_unprepare,
	.enable = xvpphy0_clk_enable,
	.disable = xvpphy0_clk_disable,
};

struct clk_ops g_clk_ops_combophy0 = {
	.prepare = combophy0_clk_prepare,
	.unprepare = combophy0_clk_unprepare,
	.enable = combophy0_clk_enable,
	.disable = combophy0_clk_disable,
};

struct clk_ops g_clk_ops_usb30_host = {
	.prepare = usb30_host_clk_prepare,
	.unprepare = usb30_host_clk_unprepare,
	.enable = usb30_host_clk_enable,
	.disable = usb30_host_clk_disable,
};

struct clk_ops g_clk_ops_xvpphy1 = {
	.prepare = xvpphy1_clk_prepare,
	.unprepare = xvpphy1_clk_unprepare,
	.enable = xvpphy1_clk_enable,
	.disable = xvpphy1_clk_disable,
};

struct clk_ops g_clk_ops_combophy1 = {
	.prepare = combophy1_clk_prepare,
	.unprepare = combophy1_clk_unprepare,
	.enable = combophy1_clk_enable,
	.disable = combophy1_clk_disable,
};

struct clk_ops g_clk_ops_usb30_drd = {
	.prepare = usb30_drd_clk_prepare,
	.unprepare = usb30_drd_clk_unprepare,
	.enable = usb30_drd_clk_enable,
	.disable = usb30_drd_clk_disable,
};

