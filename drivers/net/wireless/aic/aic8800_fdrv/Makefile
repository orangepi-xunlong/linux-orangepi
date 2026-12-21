# SPDX-License-Identifier: GPL-2.0


obj-$(CONFIG_AIC8800_WLAN_SUPPORT) += aic8800_fdrv.o

aic8800_fdrv-y := \
	aicwf_msg_tx.o \
	aicwf_msg_rx.o \
	aicwf_utils.o \
	aicwf_cmds.o \
	aicwf_strs.o \
	aicwf_rx.o \
	aicwf_tx.o \
	aicwf_txq.o \
	aicwf_main.o \
	aicwf_mod_params.o \
	aicwf_platform.o \
	aicwf_chip_8800d80.o \
	aicwf_chip_8800d80n.o \
	aicwf_chip_ops.o \
	aicwf_bt_8800d80.o \
	aicwf_compat_8800d80.o \
	aicwf_compat_8800d80n.o

aic8800_fdrv-$(CONFIG_AIC8800_SDIO_SUPPORT) += \
	sdio_host.o \
	aicwf_txrxif.o \
	aicwf_sdio.o

ccflags-y += -I$(srctree)
ccflags-y += -I$(src)
