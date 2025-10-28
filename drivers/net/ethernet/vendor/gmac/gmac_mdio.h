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
#ifndef __SOCT_GMAC_MDIO_H__
#define __SOCT_GMAC_MDIO_H__

#include "gmac.h"

#define		GMAC_MDIO_IO_BASE		0x10090000
#define		GMAC_MDIO_IO_SIZE		0x1000
#define		GMAC_MDIO_FRQDIV		0

#define		REG_MDIO_SINGLE_CMD		0x000003C0
#define		REG_MDIO_SINGLE_DATA		0x000003C4
#define		REG_MDIO_RDATA_STATUS		0x000003D0

/* 0:mdio operation done, 1: start mdio operation */
#define		MDIO_CMD			mk_bits(20, 1)
#define		MDIO_WR_DATA			mk_bits(0, 16)
#define		MDIO_RDATA_STATUS		mk_bits(0, 1)

#define		MDIO_CMD_READ			2
#define		MDIO_CMD_WRITE			1

#define		GMAC_MDIO_TRACE_LEVEL	2

static inline void gmac_mdio_writel_bits(const struct gmac_netdev_local *ld,
			unsigned int val, unsigned int ofs, unsigned int bits_desc)
{
	unsigned int shift = bits_desc >> 16;
	unsigned int reg = readl(ld->gmac_iobase + ofs);
	unsigned int mask = ((bits_desc & 0x3F) < 32) ?
		(((1 << (bits_desc & 0x3F)) - 1) << shift) : 0xffffffff;
	unsigned int write_val = (reg & (~mask)) | (((unsigned int)val << shift) & mask);

	writel(write_val, ld->gmac_iobase + ofs);
	gmac_trace(GMAC_MDIO_TRACE_LEVEL, "writel(0x%04X) = 0x%08X", ofs, write_val);
}

static inline unsigned int gmac_mdio_readl_bits(const struct gmac_netdev_local *ld,
			unsigned int ofs, unsigned int bits_desc)
{
	unsigned int shift = bits_desc >> 16;
	unsigned int mask = ((bits_desc & 0x3F) < 32) ?
		(((1 << (bits_desc & 0x3F)) - 1) << shift) : 0xffffffff;
	unsigned int reg = readl(ld->gmac_iobase + ofs);

	reg = (reg & mask) >> shift;
	gmac_trace(GMAC_MDIO_TRACE_LEVEL, "readl(0x%04X) = 0x%08X", ofs, reg);

	return reg;
}

static inline unsigned int mdio_mk_rwctl(unsigned int rw_cmd, unsigned int phy_exaddr,
			unsigned int phy_regnum)
{
	/* read/write command-bits-setting, according to register list */
	return (0x1 << 20) | ((rw_cmd & 0x3) << 16) | ((phy_exaddr & 0x1f) << 8) | (phy_regnum & 0x1f);
}

static inline void mdio_start_phyread(const struct gmac_netdev_local *ld, unsigned int phy, unsigned int reg)
{
	unsigned int val = mdio_mk_rwctl(MDIO_CMD_READ, phy, reg);
	unsigned int ofs = REG_MDIO_SINGLE_CMD;

	writel(val, ld->gmac_iobase + ofs);
	gmac_trace(GMAC_MDIO_TRACE_LEVEL, "writel(0x%04X) = 0x%08X", ofs, val);
}

static inline int mdio_get_phyread_val(const struct gmac_netdev_local *ld)
{
	unsigned int ofs = REG_MDIO_SINGLE_DATA;
	unsigned int reg = readl(ld->gmac_iobase + ofs) >> 16;

	gmac_trace(GMAC_MDIO_TRACE_LEVEL, "readl(0x%04X) = 0x%08X", ofs, reg);

	return (int)reg;
}

static inline void mdio_set_phywrite_val(const struct gmac_netdev_local *ld, u16 val)
{
	unsigned int reg;
	unsigned int bits_desc = MDIO_WR_DATA;
	unsigned int ofs = REG_MDIO_SINGLE_DATA;

	gmac_mdio_writel_bits(ld, val, ofs, bits_desc);
	reg = readl(ld->gmac_iobase + ofs);
	gmac_trace(GMAC_MDIO_TRACE_LEVEL, "write reg 0x%x, bits:0x%x= 0x%x, then read = 0x%x", ofs, bits_desc, val, reg);
}

static inline void mdio_phywrite(const struct gmac_netdev_local *ld, unsigned int phy, unsigned int reg)
{
	unsigned int val = mdio_mk_rwctl(MDIO_CMD_WRITE, phy, reg);
	unsigned int ofs = REG_MDIO_SINGLE_CMD;

	writel(val, ld->gmac_iobase + ofs);
	gmac_trace(GMAC_MDIO_TRACE_LEVEL, "writel(0x%04X) = 0x%08X", ofs, val);
}

static inline bool test_mdio_ready(const struct gmac_netdev_local *ld)
{
	return gmac_mdio_readl_bits(ld, REG_MDIO_SINGLE_CMD, MDIO_CMD) == 0;
}

static inline bool test_mdio_read_data_done(const struct gmac_netdev_local *ld)
{
	return gmac_mdio_readl_bits(ld, REG_MDIO_RDATA_STATUS, MDIO_RDATA_STATUS) == 0;
}

int gmac_mdio_read(struct mii_bus *bus, int phy, int reg);
int gmac_mdio_write(struct mii_bus *bus, int phy, int reg, u16 val);

#endif
