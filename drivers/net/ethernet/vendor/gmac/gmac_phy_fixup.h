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

#ifndef GMAC_PHY_FIXUP_H
#define GMAC_PHY_FIXUP_H

#include "gmac.h"

#define MACR				0x0D
#define MAADR				0x0E

#define MII_EXPMD			0x1D
#define MII_EXPMA			0x1E

#define MII_ATH_DEBUG_ADDR		0x1D
#define MII_ATH_DEBUG_DATA		0x1E

#define PHY_ID_KSZ8051MNL		0x00221550
#define PHY_ID_KSZ8081RNB		0x00221560
#define PHY_ID_KSZ9031RNX		0x00221620
#define DEFAULT_PHY_MASK		0xfffffff0
#define ATH8035_PHY_ID			0x004dd072
#define ATH_PHY_ID_MASK			0xffffffef

#define ANY_PHY_ID_MASK			0xffffffff

void gmac_phy_register_fixups(struct gmac_netdev_local *priv);
void gmac_phy_unregister_fixups(struct gmac_netdev_local *priv);
void gmac_internal_fephy_trim(struct mii_bus *bus, int phyaddr, u32 trim_params);
#endif
