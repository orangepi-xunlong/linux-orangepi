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

#include <linux/mtd/mtd.h>
#include <linux/mfd/bsp_fmc.h>
#include <linux/securec.h>
#include "nfc_gen.h"

struct nand_flash_special_dev {
	unsigned char id[8];
	int length;             /* length of id. */
	unsigned long long chipsize;
	struct nand_flash_dev *(*probe)(struct nand_dev_t *nand_dev);
	char *name;

	unsigned long pagesize;
	unsigned long erasesize;
	unsigned long oobsize;
	unsigned long options;
	unsigned int read_retry_type;

#define BBP_LAST_PAGE                    0x01
#define BBP_FIRST_PAGE                   0x02
	unsigned int badblock_pos;
	unsigned int flags;
};

/*                    this is nand probe function.                           */

#define DRV_VERSION     "1.38"

static struct nand_flash_special_dev nand_flash_special_dev[] = {
	{{0}, 0, 0, 0, 0, 0, 0, 0, 0},
};

#define NUM_OF_SPECIAL_DEVICE  \
	(sizeof(nand_flash_special_dev) / sizeof(struct nand_flash_special_dev))

int (*nfc_param_adjust)(struct mtd_info *, struct nand_chip *,
			  struct nand_dev_t *) = NULL;

static struct nand_dev_t __nand_dev;


static struct nand_flash_dev *nfc_nand_probe(struct mtd_info *mtd,
					       struct nand_chip *chip,
					       struct nand_dev_t *nand_dev)
{
	struct nand_flash_special_dev *spl_dev = NULL;
	unsigned char *byte = nand_dev->ids;
	struct nand_flash_dev *type = &nand_dev->flash_dev;

	nfc_pr_msg("Nand ID: 0x%02X 0x%02X 0x%02X 0x%02X",
		     byte[0], byte[1], byte[2], byte[3]);
	nfc_pr_msg(" 0x%02X 0x%02X 0x%02X 0x%02X\n",
		     byte[4], byte[5], byte[6], byte[7]);

	for (spl_dev = nand_flash_special_dev; spl_dev->length; spl_dev++) {
		if (memcmp(byte, spl_dev->id, spl_dev->length))
			continue;

		nfc_pr_msg("The Special NAND id table Version: %s\n", DRV_VERSION);

		if (spl_dev->probe) {
			type = spl_dev->probe(nand_dev);
		} else {
			type->options   = spl_dev->options;
			type->pagesize  = spl_dev->pagesize;
			type->erasesize = spl_dev->erasesize;
			nand_dev->oobsize = spl_dev->oobsize;
		}

		nand_dev->read_retry_type = spl_dev->read_retry_type;
		nand_dev->flags = spl_dev->flags;

		type->id[1] = byte[1];
		type->chipsize = (unsigned long)(spl_dev->chipsize >> 20);
		type->name = spl_dev->name;
		return type;
	}
	nand_dev->read_retry_type = NAND_RR_NONE;

	return NULL;
}


struct nand_flash_dev *nfc_get_flash_type(struct mtd_info *mtd,
					    struct nand_chip *chip,
					    u8 *id_data, int *busw)
{
	struct nand_flash_dev *type = NULL;
	struct nand_dev_t *nand_dev = &__nand_dev;
	int ret;

	(void)memset_s(nand_dev, sizeof(struct nand_dev_t), 0,
		sizeof(struct nand_dev_t));
	ret = memcpy_s(nand_dev->ids, 8, id_data, 8);
	if (ret) {
		printk("%s:memcpy_s failed!\n", __func__);
		return NULL;
	}

	if (!nfc_nand_probe(mtd, chip, nand_dev))
		return NULL;

	type = &nand_dev->flash_dev;

	if (!mtd->name)
		mtd->name = type->name;

	mtd->erasesize = type->erasesize;
	mtd->writesize = type->pagesize;
	mtd->oobsize   = nand_dev->oobsize;
	*busw = (type->options & NAND_BUSWIDTH_16);

	return type;
}


void nfc_nand_param_adjust(struct mtd_info *mtd, struct nand_chip *chip)
{
	struct nand_dev_t *nand_dev = &__nand_dev;

	if (!nand_dev->oobsize)
		nand_dev->oobsize = mtd->oobsize;

	if (nfc_param_adjust)
		nfc_param_adjust(mtd, chip, nand_dev);
}


void nfc_show_info(struct mtd_info *mtd, const char *vendor, char *chipname)
{
	struct nand_dev_t *nand_dev = &__nand_dev;

	if (IS_NAND_RANDOM(nand_dev))
		nfc_pr_msg("Randomizer \n");

	if (nand_dev->read_retry_type != NAND_RR_NONE)
		nfc_pr_msg("Read-Retry \n");

	if (nand_dev->start_type)
		nfc_pr_msg("Nand(%s): ", nand_dev->start_type);
	else
		nfc_pr_msg("Nand: ");

	nfc_pr_msg("OOB:%dB ", nand_dev->oobsize);
	nfc_pr_msg("ECC:%s ", nand_ecc_name(nand_dev->ecctype));
}


void nfc_show_chipsize(struct nand_chip *chip)
{
}
