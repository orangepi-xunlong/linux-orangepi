/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2024 AIC semiconductor.
 *
 * Chip-specific operation interfaces for AIC8800 series.
 */
#ifndef _AICWF_CHIP_OPS_H_
#define _AICWF_CHIP_OPS_H_

#include <linux/types.h>
#include "lmac_types.h"
#include "lmac_msg.h"

struct aicwf_hw;
struct mm_set_rf_calib_req;
struct mm_set_rf_calib_cfm;
struct mm_set_stack_start_cfm;
struct aic_sdio_dev;

/* SDIO chip hardware properties */
struct aic_sdio_chip_hw {
	bool use_func2;
	bool use_sdiov3_func;
	bool need_flowctrl_mask;
	bool use_flowctrl_msg;
	bool hdr_cksum;
	bool need_func0_intr;
	bool auto_ps_support;
	u8 wakeup_reg_val;
	bool use_hdr_checksum;
	bool need_fix_hdr_len;
	u32 sdio_clock;
};

/*
 * struct aic_chip_ops - Chip-specific operations
 *
 * Each chip variant provides an instance of this struct.
 * Selected at probe time based on chipid, then used to
 * eliminate chipid-based if-else branching throughout the driver.
 */
struct aic_chip_ops {
	const char *name;

	const bool use_80_bandwidth;

	/* Initialize chip-specific capabilities in mod_params */
	int (*init_capa)(struct aicwf_hw *aicwf_hw);

	/* Load chip-specific user configuration */
	int (*userconfig_load)(struct aicwf_hw *aicwf_hw);

	/* Set RF calibration config values (cal_cfg_24g / cal_cfg_5g) */
	void (*set_rf_calib_cfg)(struct mm_set_rf_calib_req *rf_calib_req);

	/* Chip-specific RF init sequence (txpwr, RF config, etc.) */
	int (*set_rf_config)(struct aicwf_hw *aicwf_hw,
			     struct mm_set_rf_calib_cfm *cfm);

	/* Compute checksum for firmware command header */
	u8 (*cmd_hdr_checksum)(u8 *hdr, int len);

	/* Initialize the FW stack start (params differ per chip) */
	int (*set_stack_start)(struct aicwf_hw *aicwf_hw,
			       struct mm_set_stack_start_cfm *cfm);

	/* Get userconfig TX power offset values */
	int (*get_userconfig_txpwr_ofst2x)(struct aicwf_hw *aicwf_hw,
					   struct txpwr_ofst2x_conf *txpwr_ofst2x);

	/* Set RX gain */
	int (*set_rx_gain)(struct aicwf_hw *aicwf_hw, u8 aicwf_rx_gain);

	/* Download and start the firmware from the bootrom */
	int (*fw_download)(struct aicwf_hw *aicwf_hw);
};

extern const struct aic_chip_ops aic_chip_aic8800d80_ops;
extern const struct aic_chip_ops aic_chip_aic8800d80n_ops;

/* Match SDIO vendor/device IDs to a chip product ID */
int aicwf_sdio_chipmatch(u16 vendor, u16 device, u16 *chipid);

/* Get SDIO hardware properties for a given chip product ID */
const struct aic_sdio_chip_hw *aic_sdio_get_props(u16 chipid);

/* Select the appropriate chip ops based on chip product ID */
const struct aic_chip_ops *aic_chip_ops_select(u16 chipid);

/* Wrapper function declarations (implemented in aic_chip_ops.c) */
int aic_chip_init_capa(struct aicwf_hw *aicwf_hw);
int aic_chip_userconfig_load(struct aicwf_hw *aicwf_hw);
void aic_chip_set_rf_calib_cfg(struct aicwf_hw *aicwf_hw,
			       struct mm_set_rf_calib_req *rf_calib_req);
int aic_chip_set_rf_config(struct aicwf_hw *aicwf_hw,
			   struct mm_set_rf_calib_cfm *cfm);
u8 aic_chip_cmd_hdr_checksum(struct aicwf_hw *aicwf_hw, u8 *hdr, int len);
int aic_chip_set_stack_start(struct aicwf_hw *aicwf_hw,
			     struct mm_set_stack_start_cfm *cfm);
int aic_chip_get_userconfig_txpwr_ofst2x(struct aicwf_hw *aicwf_hw,
					 struct txpwr_ofst2x_conf *txpwr_ofst2x);
int aic_chip_set_rx_gain(struct aicwf_hw *aicwf_hw, u8 aicwf_rx_gain);
int aic_chip_fw_download(struct aicwf_hw *aicwf_hw);
#endif /* _AICWF_CHIP_OPS_H_ */
