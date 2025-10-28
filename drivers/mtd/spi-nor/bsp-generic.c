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

#include <linux/mtd/spi-nor.h>

#include "core.h"

static const struct flash_info general_parts[] = {
};

static void spinor_default_init(struct spi_nor *nor)
{
}

static const struct spi_nor_fixups general_fixups = {
	.default_init = spinor_default_init,
};

const struct spi_nor_manufacturer spi_nor_general = {
	.name = "general",
	.parts = general_parts,
	.nparts = ARRAY_SIZE(general_parts),
	.fixups = &general_fixups,
};
