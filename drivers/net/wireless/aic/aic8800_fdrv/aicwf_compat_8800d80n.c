// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * 8800d80n compatibility configuration
 *
 */

#include <linux/delay.h>
#include <linux/module.h>
#include <linux/vmalloc.h>

#include "aicwf_compat_8800d80n.h"
#include "aicwf_platform.h"

#define FW_USERCONFIG_NAME_8800D80N "aic8800d80n/aic_userconfig_8800d80n.txt"

#define FW_CINIT_NAME_8800D80N_U02     "aic8800d80n/fmacfw_cinit_8800d80n_u02.bin"
#define FW_CALIB_NAME_8800D80N_U02     "aic8800d80n/fmacfw_calib_8800d80n_u02.bin"
#define FW_PATCH_NAME_8800D80N_U02     "aic8800d80n/fmacfw_patch_8800d80n_u02.bin"
#define FW_PATCH_TBL_NAME_8800D80N_U02 "aic8800d80n/fmacfw_patch_tbl_8800d80n_u02.bin"
#define FW_CINIT_NAME_8800D80N_U02C     "aic8800d80n/fmacfw_cinit_8800d80n_u02c.bin"
#define FW_CALIB_NAME_8800D80N_U02C     "aic8800d80n/fmacfw_calib_8800d80n_u02c.bin"
#define FW_PATCH_NAME_8800D80N_U02C     "aic8800d80n/fmacfw_patch_8800d80n_u02c.bin"
#define FW_PATCH_TBL_NAME_8800D80N_U02C "aic8800d80n/fmacfw_patch_tbl_8800d80n_u02c.bin"

#define RAM_FMAC_FW_ADDR             0x00120000
#define ROM_FMAC_CINIT_ADDR_8800D80N 0x00133000
#define ROM_FMAC_CALIB_ADDR_8800D80N 0x00138000
#define ROM_FMAC_PATCH_ADDR_8800D80N 0x00188000

/* the wifisetting block address is stored here by the ROM */
#define WIFISETTING_CFG_BASE_8800D80N 0x10170
#define WIFISETTING_XTAL_CAP_OFST     0x1dc

#define CHIP_INFO_ADDR_8800D80N    0x40500184
#define CHIP_INFO_FLAG_CINIT_BEGIN BIT(12)
#define CHIP_INFO_FLAG_CINIT_DONE  BIT(13)
#define CINIT_WAIT_RETRY_MAX       2000

#define PATCH_VAR_FLAG_CALIB_BEGIN BIT(0)
#define PATCH_VAR_FLAG_CALIB_DONE  BIT(1)

#define USER_PWROFST_COVER_CALIB_FLAG BIT(0)

static const u32 patch_tbl_wifisetting_8800d80n[][2] = {
	{0x017c, USER_PWROFST_COVER_CALIB_FLAG}, /* user_ext_flags */
	{0x0170, 0x50000001},                    /* gpio_wakeup_en */
};

struct aicwf_fw_8800d80n {
	const char *cinit;
	const char *calib;
	const char *patch;
	const char *patch_tbl;
};

static const struct aicwf_fw_8800d80n fw_8800d80n_u02 = {
	.cinit = FW_CINIT_NAME_8800D80N_U02,
	.calib = FW_CALIB_NAME_8800D80N_U02,
	.patch = FW_PATCH_NAME_8800D80N_U02,
	.patch_tbl = FW_PATCH_TBL_NAME_8800D80N_U02,
};

static const struct aicwf_fw_8800d80n fw_8800d80n_u02c = {
	.cinit = FW_CINIT_NAME_8800D80N_U02C,
	.calib = FW_CALIB_NAME_8800D80N_U02C,
	.patch = FW_PATCH_NAME_8800D80N_U02C,
	.patch_tbl = FW_PATCH_TBL_NAME_8800D80N_U02C,
};

static int aicwf_userconfig_parse_8800d80n(struct aicwf_hw *aicwf_hw)
{
	u32 *dst = NULL;
	int size;

	size = aicwf_request_firmware_common(aicwf_hw, &dst,
					     FW_USERCONFIG_NAME_8800D80N);
	if (size <= 0) {
		dev_err(aicwf_hw->dev, "failed to load %s: %d\n",
			FW_USERCONFIG_NAME_8800D80N, size);
		vfree(dst);
		return size < 0 ? size : -EINVAL;
	}

	aicwf_plat_userconfig_parsing3(aicwf_hw, (char *)dst, size);
	aicwf_release_firmware_common(&dst);

	return 0;
}

int aicwf_plat_userconfig_load_8800d80n(struct aicwf_hw *aicwf_hw)
{
	aicwf_userconfig_parse_8800d80n(aicwf_hw);
	return 0;
}

static int aicwf_wifisetting_addr_8800d80n(struct aicwf_hw *aicwf_hw, u32 *addr)
{
	struct dbg_mem_read_cfm cfm;
	int ret;

	ret = aicwf_send_dbg_mem_read_req(aicwf_hw, WIFISETTING_CFG_BASE_8800D80N,
					  &cfm);
	if (ret) {
		dev_err(aicwf_hw->dev, "setting base[0x%x] rd fail: %d\n",
			WIFISETTING_CFG_BASE_8800D80N, ret);
		return ret;
	}
	*addr = cfm.memdata;

	return 0;
}

/* Write the default wifi settings and the user xtal cap into the ROM. */
static int aicwf_patch_config_8800d80n(struct aicwf_hw *aicwf_hw)
{
	struct xtal_cap_conf xtal_cap = { 0 };
	u32 wifisetting_cfg_addr;
	int ret;
	int cnt;

	ret = aicwf_wifisetting_addr_8800d80n(aicwf_hw, &wifisetting_cfg_addr);
	if (ret)
		return ret;
	dev_dbg(aicwf_hw->dev, "wifisetting_cfg_addr=%x\n", wifisetting_cfg_addr);

	for (cnt = 0; cnt < ARRAY_SIZE(patch_tbl_wifisetting_8800d80n); cnt++) {
		ret = aicwf_send_dbg_mem_write_req(aicwf_hw,
						   wifisetting_cfg_addr +
						   patch_tbl_wifisetting_8800d80n[cnt][0],
						   patch_tbl_wifisetting_8800d80n[cnt][1]);
		if (ret) {
			dev_err(aicwf_hw->dev, "wifisetting %x write fail\n",
				patch_tbl_wifisetting_8800d80n[cnt][0]);
			return ret;
		}
	}

	get_userconfig_xtal_cap(aicwf_hw, &xtal_cap);
	if (xtal_cap.enable) {
		dev_dbg(aicwf_hw->dev, "user xtal cap: %d, cap_fine: %d\n",
			xtal_cap.xtal_cap, xtal_cap.xtal_cap_fine);
		ret = aicwf_send_dbg_mem_write_req(aicwf_hw,
						   wifisetting_cfg_addr +
						   WIFISETTING_XTAL_CAP_OFST,
						   (35 << 16) |
						   (xtal_cap.xtal_cap_fine << 8) |
						   xtal_cap.xtal_cap);
		if (ret) {
			dev_err(aicwf_hw->dev, "set user xtal cap fail\n");
			return ret;
		}
	}

	return 0;
}

/* Run the chip init code once, unless the ROM already did it. */
static int aicwf_cinit_exec_8800d80n(struct aicwf_hw *aicwf_hw,
				     const struct aicwf_fw_8800d80n *fw)
{
	struct dbg_mem_read_cfm cfm;
	int retry = 0;
	int ret;

	ret = aicwf_send_dbg_mem_read_req(aicwf_hw, CHIP_INFO_ADDR_8800D80N, &cfm);
	if (ret) {
		dev_err(aicwf_hw->dev, "%x rd fail: %d\n", CHIP_INFO_ADDR_8800D80N, ret);
		return ret;
	}

	if (cfm.memdata & CHIP_INFO_FLAG_CINIT_BEGIN) {
		while (!(cfm.memdata & CHIP_INFO_FLAG_CINIT_DONE)) {
			if (++retry > CINIT_WAIT_RETRY_MAX) {
				dev_err(aicwf_hw->dev, "cinit wait timeout, chipinfo=%x\n",
					cfm.memdata);
				return -ETIMEDOUT;
			}
			usleep_range(500, 1000);
			ret = aicwf_send_dbg_mem_read_req(aicwf_hw,
							  CHIP_INFO_ADDR_8800D80N, &cfm);
			if (ret) {
				dev_err(aicwf_hw->dev, "%x rd fail: %d\n",
					CHIP_INFO_ADDR_8800D80N, ret);
				return ret;
			}
		}
		dev_dbg(aicwf_hw->dev, "cinit executed, chipinfo=%x\n", cfm.memdata);
		return 0;
	}

	ret = aicwf_plat_bin_fw_upload(aicwf_hw, ROM_FMAC_CINIT_ADDR_8800D80N,
				       fw->cinit);
	if (ret) {
		dev_err(aicwf_hw->dev, "load cinit bin fail: %d\n", ret);
		return ret;
	}

	ret = aicwf_send_dbg_start_app_req(aicwf_hw,
					   ROM_FMAC_CINIT_ADDR_8800D80N + 0x0009,
					   HOST_START_APP_FNCALL);
	if (ret)
		dev_err(aicwf_hw->dev, "cinit start app fail: %d\n", ret);

	return ret;
}

static int aicwf_patch_table_load_8800d80n(struct aicwf_hw *aicwf_hw,
					   const char *filename)
{
	u32 *dst = NULL;
	int size;
	int err = 0;
	int i;

	size = aicwf_request_firmware_common(aicwf_hw, &dst, filename);
	if (size <= 0) {
		dev_err(aicwf_hw->dev, "failed to load %s: %d\n", filename, size);
		vfree(dst);
		return size < 0 ? size : -EINVAL;
	}

	for (i = 0; i + 1 < size / 4; i += 2) {
		if (dst[i] == 0x0 || dst[i] == 0xFFFFFFFF)
			break; /* end of table */
		err = aicwf_send_dbg_mem_write_req(aicwf_hw, dst[i], dst[i + 1]);
		if (err) {
			dev_err(aicwf_hw->dev, "patch_tbl %x write fail: %d\n",
				dst[i], err);
			break;
		}
	}

	aicwf_release_firmware_common(&dst);

	return err;
}

/* Run the RF calibration once, unless the patch already did it. */
static int aicwf_calib_exec_8800d80n(struct aicwf_hw *aicwf_hw,
				     const struct aicwf_fw_8800d80n *fw)
{
	const u32 patch_var_flags_addr = ROM_FMAC_PATCH_ADDR_8800D80N + 0x08;
	struct dbg_mem_read_cfm cfm;
	int ret;

	ret = aicwf_send_dbg_mem_read_req(aicwf_hw, patch_var_flags_addr, &cfm);
	if (ret) {
		dev_err(aicwf_hw->dev, "%x rd fail: %d\n", patch_var_flags_addr, ret);
		return ret;
	}
	if (cfm.memdata & (PATCH_VAR_FLAG_CALIB_BEGIN | PATCH_VAR_FLAG_CALIB_DONE)) {
		dev_dbg(aicwf_hw->dev, "calib executed, var_flags=%x\n", cfm.memdata);
		return 0;
	}

	ret = aicwf_plat_bin_fw_upload(aicwf_hw, ROM_FMAC_CALIB_ADDR_8800D80N,
				       fw->calib);
	if (ret) {
		dev_err(aicwf_hw->dev, "load calib bin fail: %d\n", ret);
		return ret;
	}

	ret = aicwf_send_dbg_start_app_req(aicwf_hw,
					   ROM_FMAC_CALIB_ADDR_8800D80N + 0x0009,
					   HOST_START_APP_FNCALL);
	if (ret)
		dev_err(aicwf_hw->dev, "calib start app fail: %d\n", ret);

	return ret;
}

/**
 * aicwf_fw_download_8800d80n() - Boot the AIC8800D80N firmware
 * @aicwf_hw: Main driver data
 *
 * The AIC8800D80N runs its firmware from ROM: configure the ROM settings,
 * run the chip init code, upload the ROM patch and its table, run the RF
 * calibration and start the firmware.
 *
 * Return: 0 on success, or a negative error code.
 */
int aicwf_fw_download_8800d80n(struct aicwf_hw *aicwf_hw)
{
	const struct aicwf_fw_8800d80n *fw;
	struct dbg_mem_read_cfm cfm;
	u8 chip_sub_id;
	int ret;

	ret = aicwf_send_dbg_mem_read_req(aicwf_hw, 0x40500000, &cfm);
	if (ret)
		return ret;
	dev_dbg(aicwf_hw->dev, "chip rev: %d, mcu id: %d\n",
		(cfm.memdata >> 16) & 0x3F, !((cfm.memdata >> 25) & 0x01));

	ret = aicwf_send_dbg_mem_read_req(aicwf_hw, 0x00000020, &cfm);
	if (ret) {
		dev_err(aicwf_hw->dev, "[0x00000020] rd fail: %d\n", ret);
		return ret;
	}
	chip_sub_id = (u8)cfm.memdata;
	fw = chip_sub_id == 1 ? &fw_8800d80n_u02 : &fw_8800d80n_u02c;
	dev_dbg(aicwf_hw->dev, "chip_sub_id=%x\n", chip_sub_id);

	ret = aicwf_userconfig_parse_8800d80n(aicwf_hw);
	if (ret)
		return ret;

	ret = aicwf_patch_config_8800d80n(aicwf_hw);
	if (ret)
		return ret;

	ret = aicwf_cinit_exec_8800d80n(aicwf_hw, fw);
	if (ret)
		return ret;

	ret = aicwf_plat_bin_fw_upload_chunk(aicwf_hw, ROM_FMAC_PATCH_ADDR_8800D80N,
					     fw->patch, 512);
	if (ret) {
		dev_err(aicwf_hw->dev, "load patch bin fail: %d\n", ret);
		return ret;
	}

	ret = aicwf_patch_table_load_8800d80n(aicwf_hw, fw->patch_tbl);
	if (ret)
		return ret;

	ret = aicwf_calib_exec_8800d80n(aicwf_hw, fw);
	if (ret)
		return ret;

	ret = aicwf_send_dbg_mem_read_req(aicwf_hw, RAM_FMAC_FW_ADDR, &cfm);
	if (ret)
		return ret;

	ret = aicwf_send_dbg_start_app_req(aicwf_hw, RAM_FMAC_FW_ADDR,
					   HOST_START_APP_DUMMY);
	if (ret)
		dev_err(aicwf_hw->dev, "8800d80n wifi start fail\n");

	return ret;
}

/* Write the user xtal cap into the running firmware. */
static int aicwf_set_xtal_cap_8800d80n(struct aicwf_hw *aicwf_hw)
{
	struct xtal_cap_conf xtal_cap = { 0 };
	u32 wifisetting_cfg_addr;
	int ret;

	ret = aicwf_wifisetting_addr_8800d80n(aicwf_hw, &wifisetting_cfg_addr);
	if (ret)
		return ret;

	get_userconfig_xtal_cap(aicwf_hw, &xtal_cap);
	if (!xtal_cap.enable)
		return 0;

	dev_dbg(aicwf_hw->dev, "user xtal cap: %d, cap_fine: %d\n",
		xtal_cap.xtal_cap, xtal_cap.xtal_cap_fine);
	ret = aicwf_send_dbg_mem_write_req(aicwf_hw,
					   wifisetting_cfg_addr + WIFISETTING_XTAL_CAP_OFST,
					   (xtal_cap.xtal_cap_fine << 8) |
					   xtal_cap.xtal_cap);
	if (ret)
		dev_err(aicwf_hw->dev, "set user xtal cap fail\n");

	return ret;
}

int aicwf_set_rf_config_8800d80n(struct aicwf_hw *aicwf_hw,
				 struct mm_set_rf_calib_cfm *cfm)
{
	/* The RF calibration was already run during the firmware boot. */
	if (aicwf_send_txpwr_lvl_v3_req(aicwf_hw, 0))
		return -1;

	if (aicwf_send_txpwr_ofst2x_req(aicwf_hw))
		return -1;

	if (aicwf_set_xtal_cap_8800d80n(aicwf_hw))
		return -1;

	if (aicwf_send_txpwr_lvl_adj_req(aicwf_hw))
		return -1;

	return 0;
}

MODULE_FIRMWARE(AIC8800_FW_DIR FW_USERCONFIG_NAME_8800D80N);
MODULE_FIRMWARE(AIC8800_FW_DIR FW_CINIT_NAME_8800D80N_U02);
MODULE_FIRMWARE(AIC8800_FW_DIR FW_CALIB_NAME_8800D80N_U02);
MODULE_FIRMWARE(AIC8800_FW_DIR FW_PATCH_NAME_8800D80N_U02);
MODULE_FIRMWARE(AIC8800_FW_DIR FW_PATCH_TBL_NAME_8800D80N_U02);
MODULE_FIRMWARE(AIC8800_FW_DIR FW_CINIT_NAME_8800D80N_U02C);
MODULE_FIRMWARE(AIC8800_FW_DIR FW_CALIB_NAME_8800D80N_U02C);
MODULE_FIRMWARE(AIC8800_FW_DIR FW_PATCH_NAME_8800D80N_U02C);
MODULE_FIRMWARE(AIC8800_FW_DIR FW_PATCH_TBL_NAME_8800D80N_U02C);
