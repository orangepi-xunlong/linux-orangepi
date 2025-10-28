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
#include "gmac_mdio.h"
#include "gmac.h"

static int wait_mdio_ready(const struct gmac_netdev_local *ld)
{
	int timeout_us = 1000;

	while ((--timeout_us > 0) && (!test_mdio_ready(ld)))
		udelay(1);

	return timeout_us;
}

int gmac_mdio_read(struct mii_bus *bus, int phy, int reg)
{
	struct gmac_netdev_local *ld = NULL;
	int timeout = 1000;
	int val;

	if (bus == NULL)
		return -ETIMEDOUT;

	ld = bus->priv;
	if (ld == NULL)
		return -ETIMEDOUT;

	if (!wait_mdio_ready(ld))
		return -ETIMEDOUT;

	mdio_start_phyread(ld, (unsigned int)phy, (unsigned int)reg);

	while ((wait_mdio_ready(ld) == 0) && (timeout-- > 0))
		udelay(1);

	if (timeout <= 0 || !test_mdio_read_data_done(ld))
		return -ETIMEDOUT;

	val = mdio_get_phyread_val(ld);

	gmac_trace(2, "mdio read phy:%x, reg:%x = %x\n", phy, reg, val); /* trace level 2 */

	return val;
}

int gmac_mdio_write(struct mii_bus *bus, int phy, int reg, u16 val)
{
	struct gmac_netdev_local *ld = NULL;

	if (bus == NULL)
		return -ETIMEDOUT;

	ld = bus->priv;
	if (ld == NULL)
		return -ETIMEDOUT;

	if (!wait_mdio_ready(ld))
		return -ETIMEDOUT;

	gmac_trace(2, "mdio write phy:%x, reg:%x = %x\n", phy, reg, val); /* trace level 2 */

	mdio_set_phywrite_val(ld, val);
	mdio_phywrite(ld, (u32)phy, (u32)reg);

	if (!wait_mdio_ready(ld))
		return -ETIMEDOUT;
	else
		return 0;
}
