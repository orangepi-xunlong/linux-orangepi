// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2024 AIC semiconductor.
 *
 * Wrapper function implementations for chip-specific operations.
 */

#include <linux/errno.h>
#include <linux/types.h>
#include "aicwf_chip_ops.h"
#include "aicwf_defs.h"
#include "aicwf_sdio.h"
#include "lmac_msg.h"

/* ========== SDIO chip properties ========== */
static const struct aic_sdio_chip_hw aic_sdio_chip_tbl[] = {
	[PRODUCT_ID_AIC8800D80] = {
		.use_func2 = false,
		.use_sdiov3_func = true,
		.need_flowctrl_mask = false,
		.use_flowctrl_msg = true,
		.hdr_cksum = true,
		.need_func0_intr = true,
		.auto_ps_support = true,
		.wakeup_reg_val = 0x11,
		.use_hdr_checksum = true,
		.need_fix_hdr_len = false,
		.sdio_clock = SDIOWIFI_CLOCK_V3,
	},
	[PRODUCT_ID_AIC8800D80N] = {
		.use_func2 = false,
		.use_sdiov3_func = true,
		.need_flowctrl_mask = false,
		/* commands are sent without polling the flow control register */
		.use_flowctrl_msg = false,
		.hdr_cksum = true,
		.need_func0_intr = true,
		.auto_ps_support = true,
		.wakeup_reg_val = 0x11,
		.use_hdr_checksum = true,
		.need_fix_hdr_len = false,
		.sdio_clock = SDIOWIFI_CLOCK_V3,
	},
};

int aicwf_sdio_chipmatch(u16 vid, u16 did, u16 *chipid)
{
	if (vid == SDIO_VENDOR_ID_AIC8800D80 &&
	    did == SDIO_DEVICE_ID_AIC8800D80) {
		*chipid = PRODUCT_ID_AIC8800D80;
		pr_debug("use AIC8800D80\n");
		return 0;
	}

	if (vid == SDIO_VENDOR_ID_AIC8800D80N &&
	    (did == SDIO_DEVICE_ID_AIC8800D80N ||
	     did == SDIO_DEVICE_ID_AIC8800D80LN ||
	     did == SDIO_DEVICE_ID_AIC8800D40N ||
	     did == SDIO_DEVICE_ID_AIC8800D40LN)) {
		*chipid = PRODUCT_ID_AIC8800D80N;
		pr_debug("use AIC8800D80N\n");
		return 0;
	}

	return -ENODEV;
}

const struct aic_sdio_chip_hw *aic_sdio_get_props(u16 chipid)
{
	if (chipid < ARRAY_SIZE(aic_sdio_chip_tbl))
		return &aic_sdio_chip_tbl[chipid];
	return NULL;
}

/*========== Chip ops wrappers ========== */
int aic_chip_init_capa(struct aicwf_hw *aicwf_hw)
{
	if (aicwf_hw->chip_ops && aicwf_hw->chip_ops->init_capa)
		return aicwf_hw->chip_ops->init_capa(aicwf_hw);
	return 0;
}

int aic_chip_userconfig_load(struct aicwf_hw *aicwf_hw)
{
	if (aicwf_hw->chip_ops && aicwf_hw->chip_ops->userconfig_load)
		return aicwf_hw->chip_ops->userconfig_load(aicwf_hw);
	return -1;
}

void aic_chip_set_rf_calib_cfg(struct aicwf_hw *aicwf_hw,
			       struct mm_set_rf_calib_req *rf_calib_req)
{
	if (aicwf_hw->chip_ops && aicwf_hw->chip_ops->set_rf_calib_cfg)
		aicwf_hw->chip_ops->set_rf_calib_cfg(rf_calib_req);
}

int aic_chip_set_rf_config(struct aicwf_hw *aicwf_hw,
			   struct mm_set_rf_calib_cfm *cfm)
{
	if (aicwf_hw->chip_ops && aicwf_hw->chip_ops->set_rf_config)
		return aicwf_hw->chip_ops->set_rf_config(aicwf_hw, cfm);
	return -1;
}

u8 aic_chip_cmd_hdr_checksum(struct aicwf_hw *aicwf_hw, u8 *hdr, int len)
{
	if (aicwf_hw->chip_ops && aicwf_hw->chip_ops->cmd_hdr_checksum)
		return aicwf_hw->chip_ops->cmd_hdr_checksum(hdr, len);
	return 0x00;
}

int aic_chip_set_stack_start(struct aicwf_hw *aicwf_hw,
			     struct mm_set_stack_start_cfm *cfm)
{
	if (aicwf_hw->chip_ops && aicwf_hw->chip_ops->set_stack_start)
		return aicwf_hw->chip_ops->set_stack_start(aicwf_hw, cfm);
	return 0;
}

int aic_chip_get_userconfig_txpwr_ofst2x(struct aicwf_hw *aicwf_hw,
					 struct txpwr_ofst2x_conf *txpwr_ofst2x)
{
	if (aicwf_hw->chip_ops && aicwf_hw->chip_ops->get_userconfig_txpwr_ofst2x)
		return aicwf_hw->chip_ops->get_userconfig_txpwr_ofst2x(aicwf_hw,
								      txpwr_ofst2x);
	return 0;
}

int aic_chip_set_rx_gain(struct aicwf_hw *aicwf_hw, u8 aicwf_rx_gain)
{
	if (aicwf_hw->chip_ops && aicwf_hw->chip_ops->set_rx_gain)
		return aicwf_hw->chip_ops->set_rx_gain(aicwf_hw, aicwf_rx_gain);
	return 0;
}

int aic_chip_fw_download(struct aicwf_hw *aicwf_hw)
{
	if (aicwf_hw->chip_ops && aicwf_hw->chip_ops->fw_download)
		return aicwf_hw->chip_ops->fw_download(aicwf_hw);
	return -ENODEV;
}

const struct aic_chip_ops *aic_chip_ops_select(u16 chipid)
{
	if (chipid == PRODUCT_ID_AIC8800D80)
		return &aic_chip_aic8800d80_ops;
	if (chipid == PRODUCT_ID_AIC8800D80N)
		return &aic_chip_aic8800d80n_ops;

	return NULL;
}
