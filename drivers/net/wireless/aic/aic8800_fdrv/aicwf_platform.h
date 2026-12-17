/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2020 AIC semiconductor.
 */

#ifndef _AICWF_PLATFORM_H_
#define _AICWF_PLATFORM_H_

#include "lmac_msg.h"

#define AIC8800_FW_DIR "aic/"

struct aicwf_hw;
struct device;
struct firmware;

/* Transmit power and crystal settings parsed from the userconfig file */
struct userconfig_info_t {
	struct txpwr_lvl_conf txpwr_lvl;
	struct txpwr_lvl_conf_v2 txpwr_lvl_v2;
	struct txpwr_lvl_conf_v3 txpwr_lvl_v3;
	struct txpwr_lvl_conf_v3 txpwr_lvl_v3_gp[REGION_NUM_MAX];
	struct txpwr_lvl_adj_conf txpwr_lvl_adj;
	struct txpwr_loss_conf txpwr_loss;
	struct txpwr_ofst_conf txpwr_ofst;
	struct txpwr_ofst2x_conf txpwr_ofst2x;
	struct xtal_cap_conf xtal_cap;
};

/* Settings parsed from the nvram file */
struct nvram_info_t {
	struct txpwr_idx_conf txpwr_idx;
	struct txpwr_ofst_conf txpwr_ofst;
	struct xtal_cap_conf xtal_cap;
};

/**
 * struct aicwf_plat - State of the platform the firmware runs on
 *
 * @sdiodev: SDIO device data
 * @enabled: Platform state flag checked before loading user configuration
 */
struct aicwf_plat {
	struct aic_sdio_dev *sdiodev;
	bool enabled;
};

int aicwf_request_firmware(const struct firmware **fw, const char *name,
			   struct device *dev);

int aicwf_platform_init(struct aicwf_plat *aicwf_plat, void **platform_data);
void aicwf_platform_deinit(struct aicwf_hw *aicwf_hw);

int aicwf_platform_on(struct aicwf_hw *aicwf_hw);
void aicwf_platform_off(struct aicwf_hw *aicwf_hw);

struct device *aicwf_platform_get_dev(struct aicwf_plat *aicwf_plat);

void aicwf_release_firmware_common(u32 **buffer);
int aicwf_request_firmware_common(struct aicwf_hw *aicwf_hw, u32 **buffer,
				  const char *filename);
int aicwf_plat_bin_fw_upload_chunk(struct aicwf_hw *aicwf_hw, u32 fw_addr,
				   const char *filename, int chunk);
int aicwf_plat_bin_fw_upload(struct aicwf_hw *aicwf_hw, u32 fw_addr,
			     const char *filename);

int aicwf_atoi(char *value);
void aicwf_plat_userconfig_init(struct aicwf_hw *aicwf_hw);
void aicwf_plat_userconfig_parsing3(struct aicwf_hw *aicwf_hw, char *buffer,
				    int size);

void get_userconfig_xtal_cap(struct aicwf_hw *aicwf_hw,
			     struct xtal_cap_conf *xtal_cap);

void get_userconfig_txpwr_lvl_group_in_fdrv(struct aicwf_hw *aicwf_hw,
					    struct txpwr_lvl_conf_v3 *txpwr_lvl_v3,
					    int index_reg);
void get_userconfig_txpwr_lvl_adj_in_fdrv(struct aicwf_hw *aicwf_hw,
					  struct txpwr_lvl_adj_conf *txpwr_lvl_adj);
void get_userconfig_txpwr_ofst2x_in_fdrv(struct aicwf_hw *aicwf_hw,
					 struct txpwr_ofst2x_conf *txpwr_ofst2x);
void get_userconfig_txpwr_loss(struct aicwf_hw *aicwf_hw,
			       struct txpwr_loss_conf *txpwr_loss);

#endif /* _AICWF_PLATFORM_H_ */
