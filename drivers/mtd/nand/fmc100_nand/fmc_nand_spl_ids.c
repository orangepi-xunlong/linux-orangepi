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

#include <asm/setup.h>
#include <linux/mtd/nand.h>
#include <linux/mfd/bsp_fmc.h>
#include <linux/uaccess.h>

#include "../raw/nfc_gen.h"
#include "fmc100_nand.h"
#include <linux/securec.h>

#define _768K           (_256K + _512K)


struct nand_flash_special_dev {
	unsigned char id[8];
	int length;             /* length of id. */
	unsigned long long chipsize;
	struct nand_flash_dev *(*probe)(unsigned char *id);
	char *name;

	unsigned long pagesize;
	unsigned long erasesize;
	unsigned long oobsize;
	unsigned long options;
	unsigned int read_retry_type;

#define BBP_LAST_PAGE                    0x01
#define BBP_FIRST_PAGE                   0x02
	unsigned int badblock_pos;
	int flags;
};


/*                    this is nand probe function.                           */


static struct nand_flash_dev *hynix_probe_v02(unsigned char *id)
{
	struct nand_flash_dev *type = &g_nand_dev.flash_dev;

	int pagesizes[]   = {_2K, _4K, _8K, 0};
	int oobsizes[]    = {128, 224, 448, 0, 0, 0, 0, 0};
	int blocksizes[]  = {_128K, _256K, _512K, _768K, _1M, _2M, 0, 0};

	int blocktype = (((id[3] >> 5) & 0x04) | ((id[3] >> 4) & 0x03));
	int oobtype   = (((id[3] >> 2) & 0x03) | ((id[3] >> 4) & 0x04));

	type->options   = 0;
	type->pagesize  = pagesizes[(id[3] & 0x03)]; /* 0x3: check bit[0] and bit[1] */
	type->erasesize = blocksizes[blocktype];
	type->oobsize = oobsizes[oobtype];

	return type;
}


static struct nand_flash_dev *samsung_probe_v02(unsigned char *id)
{
	struct nand_flash_dev *type = &g_nand_dev.flash_dev;

	int pagesizes[]   = {_2K, _4K, _8K, 0};
	int oobsizes[]    = {0, 128, 218, 400, 436, 0, 0, 0};
	int blocksizes[]  = {_128K, _256K, _512K, _1M, 0, 0, 0, 0};

	int blocktype = (((id[3] >> 5) & 0x04) | ((id[3] >> 4) & 0x03));
	int oobtype   = (((id[3] >> 4) & 0x04) | ((id[3] >> 2) & 0x03));

	type->options   = 0;
	type->pagesize  = pagesizes[(id[3] & 0x03)]; /* 0x3: check bit[0] and bit[1] */
	type->erasesize = blocksizes[blocktype];
	type->oobsize = oobsizes[oobtype];

	return type;
}

#define DRV_VERSION     "1.40"

/******************************************************************************
 * We do not guarantee the compatibility of the following device models in the
 * table.Device compatibility is based solely on the list of compatible devices
 * in the release package.
 ******************************************************************************/

static struct nand_flash_special_dev nand_flash_special_table[] = {

	{{0}, 0, 0, 0, 0, 0, 0, 0, 0},
};

struct nand_dev_t g_nand_dev;

struct nand_flash_dev *fmc_get_spl_flash_type(struct mtd_info *mtd, unsigned char *id)
{
	struct nand_chip *chip = mtd_to_nand(mtd);
	struct nand_flash_special_dev *spl_dev = nand_flash_special_table;
	struct nand_flash_dev *type = &g_nand_dev.flash_dev;
	struct nand_dev_t *nand_dev = &g_nand_dev;
	int ret;

	fmc_pr(BT_DBG, "\t *-Start find special nand flash\n");

	pr_info("Nand ID: %#X %#X %#X %#X %#X %#X %#X %#X\n", id[0], id[1],
		id[2], id[3], id[4], id[5], id[6], id[7]);

	for (; spl_dev->length; spl_dev++) {
		if (!access_ok(id, spl_dev->length)) {
			pr_info("err: access_ok verify fail\n");
			return NULL;
		}
		if (memcmp(id, spl_dev->id, spl_dev->length))
			continue;

		fmc_pr(BT_DBG, "\t |-Found special Nand flash: %s\n",
		       spl_dev->name);

		if (spl_dev->probe) {
			type = spl_dev->probe(id);
		} else {
			type->options   = spl_dev->options;
			type->pagesize  = spl_dev->pagesize;
			type->erasesize = spl_dev->erasesize;
			type->oobsize = spl_dev->oobsize;
		}

		type->name = spl_dev->name;
		type->id_len = spl_dev->length;
		ret = memcpy_s(type->id, NAND_MAX_ID_LEN, id, type->id_len);
		if (ret) {
			printk("%s,memcpy_s failed\n", __func__);
			return NULL;
		}
		type->chipsize = (unsigned int)(spl_dev->chipsize >> 20); /* 1M unit need shift right 20 bit */
		fmc_pr(BT_DBG, "\t |-Save struct nand_flash_dev info\n");

		ret = memcpy_s(nand_dev->ids, NAND_MAX_ID_LEN, id, MAX_NAND_ID_LEN);
		if (ret) {
			printk("%s,mcmcpy_s failed\n", __func__);
			return NULL;
		}

		nand_dev->oobsize = type->oobsize;
		nand_dev->flags = spl_dev->flags;
		nand_dev->read_retry_type = spl_dev->read_retry_type;
		fmc_pr(BT_DBG, "\t |-Save struct nand_dev_t information\n");

		mtd->oobsize = spl_dev->oobsize;
		mtd->erasesize = spl_dev->erasesize;
		mtd->writesize = spl_dev->pagesize;
		mtd->size = spl_dev->chipsize;

		chip->base.memorg.pagesize = spl_dev->pagesize;
		chip->base.memorg.pages_per_eraseblock = spl_dev->erasesize / spl_dev->pagesize;
		chip->base.memorg.eraseblocks_per_lun = spl_dev->chipsize / spl_dev->erasesize;
		chip->base.memorg.oobsize = spl_dev->oobsize;

		return type;
	}
	nand_dev->read_retry_type = NAND_RR_NONE;

	chip->legacy.cmdfunc(chip, NAND_CMD_READID, 0x00, -1);
	chip->legacy.read_byte(chip);

	fmc_pr(BT_DBG, "\t *-Not found special nand flash\n");

	return NULL;
}


void fmc_spl_ids_register(void)
{
	pr_info("Special NAND id table Version %s\n", DRV_VERSION);
	get_spi_nand_flash_type_hook = fmc_get_spl_flash_type;
}
