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

#include <uapi/asm/setup.h>
#include <linux/types.h>
#include <linux/io.h>
#include <linux/sched.h>
#include <linux/printk.h>
#include <linux/platform_device.h>
#include <linux/mtd/partitions.h>
#include <linux/mfd/bsp_fmc.h>
#include <linux/uaccess.h>

#include <linux/securec.h>
#include "fmc100.h"

set_read_quad(1, INFINITE, 80);

set_write_quad(0, 256, 80);

set_erase_sector_128k(0, _128K, 80);

#include "fmc100_spi_general.c"
static struct spi_drv spi_driver_general = {
	.wait_ready = spi_general_wait_ready,
	.write_enable = spi_general_write_enable,
	.qe_enable = spi_general_qe_enable,
};

/* some spi nand flash default QUAD enable, needn't to set qe enable */
__maybe_unused static struct spi_drv spi_driver_no_qe = {
	.wait_ready = spi_general_wait_ready,
	.write_enable = spi_general_write_enable,
};

#define SPI_NAND_ID_TAB_VER     "2.7"

/******************************************************************************
 * We do not guarantee the compatibility of the following device models in the
 * table.Device compatibility is based solely on the list of compatible devices
 * in the release package.
 ******************************************************************************/
static struct spi_nand_info fmc_spi_nand_flash_table[] = {
	/* name     id  id_len  chipsize(Bytes) erasesize  pagesize oobsize(Bytes) */
	/* Dosilicon 1.8V DS35Q4GM-IB 1Gb */
	{
		.name      = "DS35Q4GM-IB",
		.id        = {0xe5, 0xA4},
		.id_len    = 2,
		.chipsize  = _512M,
		.erasesize = _128K,
		.pagesize  = _2K,
		.oobsize   = 128,
		.badblock_pos = BBP_FIRST_PAGE,
		.read      = {
			&read_quad(1, INFINITE, 80), /* 104MHz */
			0
		},
		.write     = {
			&write_quad(0, 256, 80),  /* 104MHz */
			0
		},
		.erase     = {
			&erase_sector_128k(0, _128K, 80), /* 104MHz */
			0
		},
		.driver    = &spi_driver_general,
	},

	{   .id_len    = 0, },
};


static void fmc100_spi_nand_search_rw(struct spi_nand_info *spiinfo,
					struct spi_op *spiop_rw, u_int iftype, u_int max_dummy, int rw_type)
{
	int ix = 0;
	struct spi_op **spiop, **fitspiop;
	int ret;

	for (fitspiop = spiop = (rw_type ? spiinfo->write : spiinfo->read);
	     (*spiop) && ix < MAX_SPI_OP; spiop++, ix++) {
		if (((((unsigned int)(*spiop)->iftype) & iftype) != 0)
		    && ((*spiop)->dummy <= max_dummy)
		    && (*fitspiop)->iftype < (*spiop)->iftype)
			fitspiop = spiop;
	}
	ret = memcpy_s(spiop_rw, sizeof(struct spi_op), (*fitspiop),
		sizeof(struct spi_op));
	if (ret)
		printk("%s: memcpy_s failed\n", __func__);
}


static void fmc100_spi_nand_get_erase(const struct spi_nand_info *spiinfo,
					struct spi_op *spiop_erase)
{
	int ix;
	int ret;

	spiop_erase->size = 0;
	for (ix = 0; ix < MAX_SPI_OP; ix++) {
		if (spiinfo->erase[ix] == NULL)
			break;

		if (spiinfo->erasesize == spiinfo->erase[ix]->size) {
			ret = memcpy_s(&spiop_erase[ix], sizeof(struct spi_op),
				spiinfo->erase[ix], sizeof(struct spi_op));
			if (ret)
				printk("%s:memcpy_s failed\n", __func__);
			break;
		}
	}
}


static void fmc100_map_spi_op(struct fmc_spi *spi)
{
	unsigned char ix;
	const int iftype_read[] = {
		SPI_IF_READ_STD,    IF_TYPE_STD,
		SPI_IF_READ_FAST,   IF_TYPE_STD,
		SPI_IF_READ_DUAL,   IF_TYPE_DUAL,
		SPI_IF_READ_DUAL_ADDR,  IF_TYPE_DIO,
		SPI_IF_READ_QUAD,   IF_TYPE_QUAD,
		SPI_IF_READ_QUAD_ADDR,  IF_TYPE_QIO,
		0,          0,
	};
	const int iftype_write[] = {
		SPI_IF_WRITE_STD,   IF_TYPE_STD,
		SPI_IF_WRITE_QUAD,  IF_TYPE_QUAD,
		0,          0,
	};
	const char *if_str[] = {"STD", "DUAL", "DIO", "QUAD", "QIO"};

	fmc_pr(BT_DBG, "\t||*-Start Get SPI operation iftype\n");

	for (ix = 0; iftype_write[ix]; ix += 2) { /* 2 is row1 of iftype_write[] */
		if (spi->write->iftype == iftype_write[ix]) {
			spi->write->iftype = iftype_write[ix + 1];
			break;
		}
	}
	fmc_pr(BT_DBG, "\t|||-Get best write iftype: %s \n",
	       if_str[spi->write->iftype]);

	for (ix = 0; iftype_read[ix]; ix += 2) { /* 2 is row1 of iftype_read[] */
		if (spi->read->iftype == iftype_read[ix]) {
			spi->read->iftype = iftype_read[ix + 1];
			break;
		}
	}
	fmc_pr(BT_DBG, "\t|||-Get best read iftype: %s \n",
	       if_str[spi->read->iftype]);

	spi->erase->iftype = IF_TYPE_STD;
	fmc_pr(BT_DBG, "\t|||-Get best erase iftype: %s \n",
	       if_str[spi->erase->iftype]);

	fmc_pr(BT_DBG, "\t||*-End Get SPI operation iftype \n");
}

static void fmc100_spi_nand_op_cmd_init(struct spi_nand_info *spi_dev,
		struct fmc_spi *spi)
{
	fmc100_spi_nand_search_rw(spi_dev, spi->read,
				    FMC_SPI_NAND_SUPPORT_READ,
				    FMC_SPI_NAND_SUPPORT_MAX_DUMMY, RW_OP_READ);
	fmc_pr(BT_DBG, "\t||-Save spi->read op cmd:%#x\n", spi->read->cmd);

	fmc100_spi_nand_search_rw(spi_dev, spi->write,
				    FMC_SPI_NAND_SUPPORT_WRITE,
				    FMC_SPI_NAND_SUPPORT_MAX_DUMMY, RW_OP_WRITE);
	fmc_pr(BT_DBG, "\t||-Save spi->write op cmd:%#x\n", spi->write->cmd);

	fmc100_spi_nand_get_erase(spi_dev, spi->erase);
	fmc_pr(BT_DBG, "\t||-Save spi->erase op cmd:%#x\n", spi->erase->cmd);

	fmc100_map_spi_op(spi);
}


static int fmc100_spi_nand_dis_wr_protect(struct fmc_spi *spi, u_char *reg)
{
	int ret;

	ret = spi_nand_feature_op(spi, GET_OP, PROTECT_ADDR, reg);
	if (ret)
		return ret;
	fmc_pr(BT_DBG, "\t||-Get protect status[%#x]: %#x\n", PROTECT_ADDR,
	       *reg);
	if (any_bp_enable(*reg)) {
		*reg &= ~ALL_BP_MASK;
		ret = spi_nand_feature_op(spi, SET_OP, PROTECT_ADDR, reg);
		if (ret)
			return ret;
		fmc_pr(BT_DBG, "\t||-Set [%#x]FT %#x\n", PROTECT_ADDR, *reg);

		spi->driver->wait_ready(spi);

		ret = spi_nand_feature_op(spi, GET_OP, PROTECT_ADDR, reg);
		if (ret)
			return ret;
		fmc_pr(BT_DBG, "\t||-Check BP disable result: %#x\n", *reg);
		if (any_bp_enable(*reg))
			db_msg("Error: Write protection disable failed!\n");
	}
	return ret;
}

static int fmc100_spi_nand_dis_chip_inner_ecc(struct fmc_spi *spi, u_char *reg)
{
	int ret;

	ret = spi_nand_feature_op(spi, GET_OP, FEATURE_ADDR, reg);
	if (ret)
		return ret;
	fmc_pr(BT_DBG, "\t||-Get feature status[%#x]: %#x\n", FEATURE_ADDR,
	       *reg);
	if (*reg & FEATURE_ECC_ENABLE) {
		*reg &= ~FEATURE_ECC_ENABLE;
		ret = spi_nand_feature_op(spi, SET_OP, FEATURE_ADDR, reg);
		if (ret)
			return ret;
		fmc_pr(BT_DBG, "\t||-Set [%#x]FT: %#x\n", FEATURE_ADDR, *reg);

		spi->driver->wait_ready(spi);

		ret = spi_nand_feature_op(spi, GET_OP, FEATURE_ADDR, reg);
		if (ret)
			return ret;
		fmc_pr(BT_DBG, "\t||-Check internal ECC disable result: %#x\n",
		       *reg);
		if (*reg & FEATURE_ECC_ENABLE)
			db_msg("Error: Chip internal ECC disable failed!\n");
	}
	return ret;
}

static void fmc100_spi_ids_probe(struct mtd_info *mtd,
				   struct spi_nand_info *spi_dev)
{
	u_char reg;
	int ret;
	struct nand_chip *chip = NULL;
	struct fmc_host *host = NULL;
	struct fmc_spi *spi = NULL;

	if (mtd == NULL || spi_dev == NULL) {
		db_msg("Error: mtd or spi_dev is NULL!\n");
		return;
	}
	chip = mtd_to_nand(mtd);
	if (chip == NULL || chip->priv == NULL) {
		db_msg("Error: chip is NULL!\n");
		return;
	}
	host = chip->priv;
	if (host->spi == NULL) {
		db_msg("Error: host->spi is NULL!\n");
		return;
	}
	spi = host->spi;
	fmc_pr(BT_DBG, "\t|*-Start match SPI operation & chip init\n");

	spi->host = host;
	spi->name = spi_dev->name;
	spi->driver = spi_dev->driver;
	if (!spi->driver) {
		db_msg("Error: host->driver is NULL!\n");
		return;
	}

	fmc100_spi_nand_op_cmd_init(spi_dev, spi);

	if (spi->driver->qe_enable)
		spi->driver->qe_enable(spi);

	/* Disable write protection */
	ret = fmc100_spi_nand_dis_wr_protect(spi, &reg);
	if (ret)
		return;

	/* Disable chip internal ECC */
	ret = fmc100_spi_nand_dis_chip_inner_ecc(spi, &reg);
	if (ret)
		return;

	fmc_cs_user[host->cmd_op.cs]++;

	fmc_pr(BT_DBG, "\t|*-End match SPI operation & chip init\n");
}

static struct nand_flash_dev spi_nand_dev;

static struct nand_flash_dev *spi_nand_get_flash_info(struct mtd_info *mtd,
		unsigned char *id)
{
	unsigned char ix;
	int len;
	char buffer[BUFF_LEN];
	struct nand_chip *chip = mtd_to_nand(mtd);
	struct fmc_host *host = chip->priv;
	struct spi_nand_info *spi_dev = fmc_spi_nand_flash_table;
	struct nand_flash_dev *type = &spi_nand_dev;
	int ret;

	fmc_pr(BT_DBG, "\t*-Start find SPI Nand flash\n");

	len = sprintf_s(buffer, BUFF_LEN, "SPI Nand(cs %d) ID: %#x %#x",
		      host->cmd_op.cs, id[0], id[1]);
	if (len < 0)
		printk("%s, line: %d, sprintf_s failed\n", __func__, __LINE__);

	for (; spi_dev->id_len; spi_dev++) {
		unsigned long long tmp;
		if (memcmp(id, spi_dev->id, spi_dev->id_len))
			continue;

		for (ix = 2; ix < spi_dev->id_len; ix++) { /* star from id[2] */
			if ((spi_dev->id_len <= MAX_SPI_NAND_ID_LEN)) {
				len += sprintf_s(buffer + len, BUFF_LEN - len, " %#x",
					id[ix]);
				if (len < 0)
					printk("%s,line: %d, sprintf_s failed\n",
						__func__, __LINE__);
			}
		}
		pr_info("%s\n", buffer);

		fmc_pr(BT_DBG, "\t||-CS(%d) found SPI Nand: %s\n",
		       host->cmd_op.cs, spi_dev->name);

		type->name = spi_dev->name;
		ret = memcpy_s(type->id, MAX_SPI_NAND_ID_LEN, spi_dev->id,
			spi_dev->id_len);
		if (ret) {
			printk("%s: memcpy_s failed\n", __func__);
			return NULL;
		}
		type->pagesize = spi_dev->pagesize;
		type->chipsize = (unsigned int)(spi_dev->chipsize >>
			20); /* 1M unit shift right 20 bit */
		type->erasesize = spi_dev->erasesize;
		type->id_len = spi_dev->id_len;
		type->oobsize = spi_dev->oobsize;
		fmc_pr(BT_DBG, "\t|-Save struct nand_flash_dev info\n");

		mtd->oobsize = spi_dev->oobsize;
		mtd->erasesize = spi_dev->erasesize;
		mtd->writesize = spi_dev->pagesize;

		chip->base.memorg.pagesize = spi_dev->pagesize;
		chip->base.memorg.pages_per_eraseblock = spi_dev->erasesize / spi_dev->pagesize;

		tmp = spi_dev->chipsize;
		do_div(tmp, spi_dev->erasesize);
		chip->base.memorg.eraseblocks_per_lun = tmp;

		chip->base.memorg.oobsize = spi_dev->oobsize;
		fmc100_spi_ids_probe(mtd, spi_dev);

		fmc_pr(BT_DBG, "\t*-Found SPI nand: %s\n", spi_dev->name);

		return type;
	}

	fmc_pr(BT_DBG, "\t*-Not found SPI nand flash, %s\n", buffer);

	return NULL;
}


void fmc_spi_nand_ids_register(void)
{
	pr_info("SPI Nand ID Table Version %s\n", SPI_NAND_ID_TAB_VER);
	get_spi_nand_flash_type_hook = spi_nand_get_flash_info;
}

#ifdef CONFIG_PM


static int fmc100_spi_nand_dis_wp(struct fmc_spi *spi, u_char *reg)
{
	int ret;

	ret = spi_nand_feature_op(spi, GET_OP, PROTECT_ADDR, reg);
	if (ret)
		return ret;
	fmc_pr(PM_DBG, "\t|-Get protect status[%#x]: %#x\n", PROTECT_ADDR,
	       *reg);
	if (any_bp_enable(*reg)) {
		*reg &= ~ALL_BP_MASK;
		ret = spi_nand_feature_op(spi, SET_OP, PROTECT_ADDR, reg);
		if (ret)
			return ret;
		fmc_pr(PM_DBG, "\t|-Set [%#x]FT %#x\n", PROTECT_ADDR, *reg);

		spi->driver->wait_ready(spi);

		ret = spi_nand_feature_op(spi, GET_OP, PROTECT_ADDR, reg);
		if (ret)
			return ret;
		fmc_pr(PM_DBG, "\t|-Check BP disable result: %#x\n", *reg);
		if (any_bp_enable(*reg))
			db_msg("Error: Write protection disable failed!\n");
	}
	return ret;
}

void fmc100_spi_nand_config(struct fmc_host *host)
{
	u_char reg;
	int ret;
	struct fmc_spi *spi = NULL;
	static const char *str[] = {"STD", "DUAL", "DIO", "QUAD", "QIO"};

	if ((host == NULL) || (host->spi == NULL)) {
		db_msg("Error: host or host->spi is NULL!\n");
		return;
	}
	spi = host->spi;
	/* judge whether support QUAD read/write or not, set it if yes */
	fmc_pr(PM_DBG, "\t|-SPI read iftype: %s write iftype: %s\n",
	       str[spi->read->iftype], str[spi->write->iftype]);

	if (spi->driver->qe_enable)
		spi->driver->qe_enable(spi);

	/* Disable write protection */
	ret = fmc100_spi_nand_dis_wp(spi, &reg);
	if (ret)
		return;
	/* Disable chip internal ECC */
	ret = spi_nand_feature_op(spi, GET_OP, FEATURE_ADDR, &reg);
	if (ret)
		return;
	fmc_pr(PM_DBG, "\t|-Get feature status[%#x]: %#x\n", FEATURE_ADDR,
	       reg);
	if (reg & FEATURE_ECC_ENABLE) {
		reg &= ~FEATURE_ECC_ENABLE;
		ret = spi_nand_feature_op(spi, SET_OP, FEATURE_ADDR, &reg);
		if (ret)
			return;
		fmc_pr(PM_DBG, "\t|-Set [%#x]FT: %#x\n", FEATURE_ADDR, reg);

		spi->driver->wait_ready(spi);

		ret = spi_nand_feature_op(spi, GET_OP, FEATURE_ADDR, &reg);
		if (ret)
			return;
		fmc_pr(PM_DBG, "\t|-Check internal ECC disable result: %#x\n",
		       reg);
		if (reg & FEATURE_ECC_ENABLE)
			db_msg("Error: Chip internal ECC disable failed!\n");
	}
}

#endif /* CONFIG_PM */
