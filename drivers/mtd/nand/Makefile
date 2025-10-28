# SPDX-License-Identifier: GPL-2.0

nandcore-objs := core.o bbt.o
ifdef CONFIG_ARCH_BSP
obj-$(CONFIG_MTD_NAND_FMC100)		+= fmc100_nand/
obj-$(CONFIG_MTD_SPI_NAND_FMC100)	+= fmc100/
endif
obj-$(CONFIG_MTD_NAND_CORE) += nandcore.o
obj-$(CONFIG_MTD_NAND_ECC_MEDIATEK) += ecc-mtk.o

obj-y	+= onenand/
obj-y	+= raw/
obj-y	+= spi/

nandcore-$(CONFIG_MTD_NAND_ECC) += ecc.o
nandcore-$(CONFIG_MTD_NAND_ECC_SW_HAMMING) += ecc-sw-hamming.o
nandcore-$(CONFIG_MTD_NAND_ECC_SW_BCH) += ecc-sw-bch.o
nandcore-$(CONFIG_MTD_NAND_ECC_MXIC) += ecc-mxic.o
