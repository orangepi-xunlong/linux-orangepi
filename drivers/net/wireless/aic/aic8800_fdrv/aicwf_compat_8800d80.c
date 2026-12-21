// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * 8800d80 compatibility configuration
 *
 */

#include <linux/module.h>

#include "aicwf_compat_8800d80.h"
#include "aicwf_platform.h"

#define FW_USERCONFIG_NAME_8800D80 "aic8800d80/aic_userconfig_8800d80.txt"
#define FW_NAME_8800D80_U02        "aic8800d80/fmacfw_8800d80_u02.bin"

#define RAM_FMAC_FW_ADDR 0x00120000
#define CHIP_REV_U02     3

#define AIC_PATCH_MAGIC_NUM   0x48435450 /* "PTCH" */
#define AIC_PATCH_MAGIC_NUM_2 0x50544348 /* "HCTP" */
#define AIC_PATCH_BLOCK_MAX   4

struct aic_patch_t {
	u32 magic_num;
	u32 pair_start;
	u32 magic_num_2;
	u32 pair_count;
	u32 block_dst[AIC_PATCH_BLOCK_MAX];
	u32 block_src[AIC_PATCH_BLOCK_MAX];
	u32 block_size[AIC_PATCH_BLOCK_MAX]; /* word count */
};

#define AIC_PATCH_ADDR(mem) ((u32)(aic_patch_str_base + offsetof(struct aic_patch_t, mem)))

#define USER_CHAN_MAX_TXPWR_EN_FLAG BIT(1)

static const u32 patch_tbl_8800d80[][2] = {
	{0x00b4, 0xf3010001},
	{0x0188, 0x00000001 | USER_CHAN_MAX_TXPWR_EN_FLAG}, /* user_ext_flags */
};

#define AIC_BT_CHIP_REV_U02 3
#define AIC_BT_CHIP_REV_U03 7

static int aicwf_chip_revision_8800d80(struct aicwf_hw *aicwf_hw)
{
	struct dbg_mem_read_cfm cfm;
	u8 chip_rev;
	bool is_chip_id_h;
	int ret;

	ret = aicwf_send_dbg_mem_read_req(aicwf_hw, 0x40500000, &cfm);
	if (ret)
		return ret;

	chip_rev = (u8)((cfm.memdata >> 16) & 0x3F);
	is_chip_id_h = ((cfm.memdata >> 16) & 0xC0) == 0xC0;
	if (is_chip_id_h) {
		dev_err(aicwf_hw->dev, "AIC8800D80 U02 is required (revision %u)\n",
			chip_rev);
		return -ENODEV;
	}
	dev_dbg(aicwf_hw->dev, "chip rev: %d\n", chip_rev);

	return chip_rev;
}

static int aicwf_patch_config_8800d80(struct aicwf_hw *aicwf_hw)
{
	const u32 rd_patch_addr = RAM_FMAC_FW_ADDR + 0x0198;
	const u32 patch_cnt = ARRAY_SIZE(patch_tbl_8800d80);
	struct dbg_mem_read_cfm cfm;
	u32 config_base, aic_patch_str_base;
	u32 start_addr = 0x0016F800;
	u32 version;
	int ret;
	int cnt;

	ret = aicwf_send_dbg_mem_read_req(aicwf_hw, rd_patch_addr, &cfm);
	if (ret) {
		dev_err(aicwf_hw->dev, "patch rd fail\n");
		return ret;
	}
	config_base = cfm.memdata;

	ret = aicwf_send_dbg_mem_read_req(aicwf_hw, rd_patch_addr + 8, &cfm);
	if (ret) {
		dev_err(aicwf_hw->dev, "patch str rd fail\n");
		return ret;
	}
	aic_patch_str_base = cfm.memdata;

	ret = aicwf_send_dbg_mem_read_req(aicwf_hw, RAM_FMAC_FW_ADDR + 0x01C, &cfm);
	if (ret) {
		dev_err(aicwf_hw->dev, "version val[0x%x] rd fail: %d\n",
			RAM_FMAC_FW_ADDR + 0x01C, ret);
		return ret;
	}
	version = cfm.memdata;
	dev_dbg(aicwf_hw->dev, "rd_version_val=%08X\n", version);
	if (version > 0x06090100) {
		ret = aicwf_send_dbg_mem_read_req(aicwf_hw, rd_patch_addr + 12, &cfm);
		if (ret) {
			dev_err(aicwf_hw->dev, "patch buf rd fail\n");
			return ret;
		}
		start_addr = cfm.memdata;
	}

	ret = aicwf_send_dbg_mem_write_req(aicwf_hw, AIC_PATCH_ADDR(magic_num),
					   AIC_PATCH_MAGIC_NUM);
	if (ret)
		goto write_fail;
	ret = aicwf_send_dbg_mem_write_req(aicwf_hw, AIC_PATCH_ADDR(magic_num_2),
					   AIC_PATCH_MAGIC_NUM_2);
	if (ret)
		goto write_fail;
	ret = aicwf_send_dbg_mem_write_req(aicwf_hw, AIC_PATCH_ADDR(pair_start),
					   start_addr);
	if (ret)
		goto write_fail;
	ret = aicwf_send_dbg_mem_write_req(aicwf_hw, AIC_PATCH_ADDR(pair_count),
					   patch_cnt);
	if (ret)
		goto write_fail;

	for (cnt = 0; cnt < patch_cnt; cnt++) {
		ret = aicwf_send_dbg_mem_write_req(aicwf_hw, start_addr + 8 * cnt,
						   patch_tbl_8800d80[cnt][0] + config_base);
		if (ret)
			goto write_fail;
		ret = aicwf_send_dbg_mem_write_req(aicwf_hw, start_addr + 8 * cnt + 4,
						   patch_tbl_8800d80[cnt][1]);
		if (ret)
			goto write_fail;
	}

	for (cnt = 0; cnt < AIC_PATCH_BLOCK_MAX; cnt++) {
		ret = aicwf_send_dbg_mem_write_req(aicwf_hw,
						   AIC_PATCH_ADDR(block_size[cnt]), 0);
		if (ret)
			goto write_fail;
	}

	return 0;

write_fail:
	dev_err(aicwf_hw->dev, "patch config write fail: %d\n", ret);
	return ret;
}

/**
 * aicwf_fw_download_8800d80() - Boot the AIC8800D80 firmware
 * @aicwf_hw: Main driver data
 *
 * Talk to the bootrom to check the chip revision, upload the firmware,
 * configure its patch table and start it.
 *
 * Return: 0 on success, or a negative error code.
 */
int aicwf_fw_download_8800d80(struct aicwf_hw *aicwf_hw)
{
	int ret;

	ret = aicwf_chip_revision_8800d80(aicwf_hw);
	if (ret < 0)
		return ret;

	/* The optional Bluetooth patch must run before starting the WLAN FMAC. */
	if (ret == AIC_BT_CHIP_REV_U02 || ret == AIC_BT_CHIP_REV_U03) {
		ret = aicwf_bt_download_8800d80(aicwf_hw);
		if (ret)
			dev_warn(aicwf_hw->dev, "Bluetooth firmware setup failed: %d\n", ret);
	}

	dev_dbg(aicwf_hw->dev, "8800d80 u02 wifi firmware: %s\n",
		FW_NAME_8800D80_U02);
	ret = aicwf_plat_bin_fw_upload(aicwf_hw, RAM_FMAC_FW_ADDR,
				       FW_NAME_8800D80_U02);
	if (ret) {
		dev_err(aicwf_hw->dev, "8800d80 download wifi fw fail\n");
		return ret;
	}

	ret = aicwf_patch_config_8800d80(aicwf_hw);
	if (ret)
		return ret;

	ret = aicwf_send_dbg_start_app_req(aicwf_hw, RAM_FMAC_FW_ADDR,
					   HOST_START_APP_AUTO);
	if (ret)
		dev_err(aicwf_hw->dev, "8800d80 wifi start fail\n");

	return ret;
}

int aicwf_set_rf_config_8800d80(struct aicwf_hw *aicwf_hw,
				struct mm_set_rf_calib_cfm *cfm)
{
	int ret = 0;

	/* Preserve the existing rate-power settings; cfg80211 supplies channel limits. */
	ret = aicwf_send_txpwr_lvl_v3_req(aicwf_hw, 0);
	if (ret)
		return -1;

	ret = aicwf_send_txpwr_lvl_adj_req(aicwf_hw);
	if (ret)
		return -1;

	ret = aicwf_send_txpwr_ofst2x_req(aicwf_hw);
	if (ret)
		return -1;

	ret = aicwf_send_rf_calib_req(aicwf_hw, cfm);
	if (ret)
		return -1;

	return 0;
}

int aicwf_plat_userconfig_load_8800d80(struct aicwf_hw *aicwf_hw)
{
	int size;
	u32 *dst = NULL;
	char *filename = FW_USERCONFIG_NAME_8800D80;

	dev_dbg(aicwf_hw->dev, "userconfig file path:%s\n", filename);

	/* load file */
	size = aicwf_request_firmware_common(aicwf_hw, &dst, filename);
	if (size <= 0) {
		dev_err(aicwf_hw->dev, "wrong size of firmware file\n");
		dst = NULL;
		return 0;
	}

	/* Copy the file on the Embedded side */
	dev_dbg(aicwf_hw->dev, "load file done: %s, size=%d\n", filename, size);

	aicwf_plat_userconfig_parsing3(aicwf_hw, (char *)dst, size);

	aicwf_release_firmware_common(&dst);

	dev_dbg(aicwf_hw->dev, "userconfig download complete\n");
	return 0;
}

MODULE_FIRMWARE(AIC8800_FW_DIR FW_USERCONFIG_NAME_8800D80);
MODULE_FIRMWARE(AIC8800_FW_DIR FW_NAME_8800D80_U02);
