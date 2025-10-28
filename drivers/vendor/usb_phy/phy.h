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

#ifndef UPS_PHY_H
#define UPS_PHY_H

#include <linux/phy/phy.h>
#include <linux/io.h>
#include <linux/of_device.h>
#include <linux/delay.h>
#include <linux/version.h>
#include <linux/of_address.h>
#include <linux/module.h>
#include <linux/clk.h>

enum {
	U2PHY_ANA_CFG0 = 0x0,
	U2PHY_ANA_CFG2 = 0x1,
	U2PHY_ANA_CFG4 = 0x2,
	TRIM_NUM_MAX
};

enum ups_phy_mode {
	UPS_PHY_MODE_USB  = 0x0,
	UPS_PHY_MODE_PCIE = 0x1,
	UPS_PHY_MODE_SATA = 0x2,
	UPS_PHY_MODE_UNKNOW = 0x3
};

#define PHY_BASE_NODE_IDX 0
#define PERI_BASE_NODE_IDX 1
#define TRIM_OTP_NODE_IDX 2

#define U2PHY_TRIM_NAME "u2phy-trim"

#define SATA_PORT0_MAP BIT(0)
#define SATA_PORT1_MAP BIT(1)
#define SATA_PORT2_MAP BIT(2)
#define SATA_PORT3_MAP BIT(3)

struct ups_phy_priv;

typedef void (*ups_phy_dump_t)(struct ups_phy_priv *priv,
	void __iomem *addr, u32 off, u32 len);

struct ups_phy_ops {
	struct phy_ops phy_ops;

	/* some phys have multiple phys ports, and
	 * the number of ports needs to be determined */
	unsigned int (*ups_phy_get_port_map)(struct ups_phy_priv *priv);
	unsigned int (*ups_phy_read)(void __iomem *reg, u32 addr);
	void (*ups_phy_write)(void __iomem *reg, u32 addr, u32 value);
	void (*ups_phy_dump) (ups_phy_dump_t dump, struct ups_phy_priv *priv);
};

struct ups_phy_priv {
	void __iomem *phy_base;
	void __iomem *peri_base;

	struct clk *phy_clk;
	/* clk1 to clk3 just for pcie */
	struct clk *phy_clk1;
	struct clk *phy_clk2;
	struct clk *phy_clk3;

	struct ups_phy_ops *ups_phy_ops;

	enum ups_phy_mode mode;

	const char *name;

	/* usb parameter */
	void __iomem *u2phy_trim_otp;
	int otp_phy_trim_bitshift;
	unsigned int u2phy_trim[TRIM_NUM_MAX];
	bool force_5g;

	/* pcie parameter */
	bool extern_clk;
	bool ssc;

	/* sata parameter */
	u32 port_map;
};

#define UPS_PHY_DEBUG 0

#define ups_phy_dbg(format, arg...) \
	do { \
		if (UPS_PHY_DEBUG != 0) \
			printk(KERN_INFO "[UPS-PHY][%s]"format, __func__, ##arg); \
	} while (0)

#define ups_phy_info(format, arg...)    \
	printk(KERN_INFO "[UPS-PHY][%s]"format, __func__, ##arg)

#define ups_phy_err(format, arg...)    \
	printk(KERN_ERR "[UPS-PHY][%s]"format, __func__, ##arg)

static inline unsigned int phy_readl(const void __iomem *addr)
{
	unsigned int reg = readl(addr);

	ups_phy_dbg("readl(0x%lx) = %#08X\n", (uintptr_t)addr, reg);
	return reg;
}

static inline void phy_writel(unsigned int v, void __iomem *addr)
{
	writel(v, addr);
	ups_phy_dbg("writel(0x%lx) = %#08X\n", (uintptr_t)addr, v);
}

void combphy_write(void __iomem *reg, u32 addr, u32 value);

unsigned int combphy_read(void __iomem *addr, u32 offset);

void combphy2_write(void __iomem *reg, u32 addr, u32 value);

unsigned int combphy2_read(void __iomem *addr, u32 offset);

struct of_device_id* ups_xvp_get_of_device_id(int *num);

struct of_device_id* ups_nano_phy_get_of_device_id(int *num);

struct of_device_id* ups_missile_phy_get_of_device_id(int *num);

#endif /* UPS_PHY_H */
