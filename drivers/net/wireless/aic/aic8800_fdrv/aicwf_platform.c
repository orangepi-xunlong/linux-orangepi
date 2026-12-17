// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * Platform profile
 *
 */

#include <linux/delay.h>
#include <crypto/md5.h>
#include <linux/firmware.h>
#include <linux/kstrtox.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/sprintf.h>
#include <linux/string.h>
#include <linux/vmalloc.h>

#include "hal_desc.h"
#include "aicwf_main.h"
#include "aicwf_platform.h"
#include "aicwf_msg_tx.h"

#include "aicwf_sdio.h"

#include "aicwf_compat_8800d80.h"
#include "aicwf_chip_ops.h"

/* Parser state */
#define INIT      0
#define CMD       1
#define PRINT     2
#define GET_VALUE 3

static const struct userconfig_info_t userconfig_defaults = {
	.txpwr_lvl = { .enable = 1,
				  .dsss = 9,
				  .ofdmlowrate_2g4 = 8,
				  .ofdm64qam_2g4 = 8,
				  .ofdm256qam_2g4 = 8,
				  .ofdm1024qam_2g4 = 8,
				  .ofdmlowrate_5g = 11,
				  .ofdm64qam_5g = 10,
				  .ofdm256qam_5g = 9,
				  .ofdm1024qam_5g = 9},
	.txpwr_lvl_v2 =	{ .enable = 1,
			.pwrlvl_11b_11ag_2g4 =
				/* 1M,   2M,   5M5,  11M,  6M,   9M,   12M,  18M,  24M,  36M, */
				/* 48M,  54M */
			{20, 20, 20, 20, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_2g4 =
				/* MCS0, MCS1, MCS2, MCS3, MCS4, MCS5, MCS6, MCS7, MCS8, MCS9 */
			{20, 20, 20, 20, 18, 18, 16, 16, 16, 16},
			.pwrlvl_11ax_2g4 =
				/* MCS0, MCS1, MCS2, MCS3, MCS4, MCS5, MCS6, MCS7, MCS8, MCS9, */
				/* MCS10,MCS11 */
			{20, 20, 20, 20, 18, 18, 16, 16, 16, 16, 15, 15},
		},
	.txpwr_lvl_v3 =	{ .enable = 1,
			.pwrlvl_11b_11ag_2g4 =
				/* 1M,   2M,   5M5,  11M,  6M,   9M,   12M,  18M,  24M,  36M, */
				/* 48M,  54M */
			{20, 20, 20, 20, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_2g4 =
				/* MCS0, MCS1, MCS2, MCS3, MCS4, MCS5, MCS6, MCS7, MCS8, MCS9 */
			{20, 20, 20, 20, 18, 18, 16, 16, 16, 16},
			.pwrlvl_11ax_2g4 =
				/* MCS0, MCS1, MCS2, MCS3, MCS4, MCS5, MCS6, MCS7, MCS8, MCS9, */
				/* MCS10,MCS11 */
			{20, 20, 20, 20, 18, 18, 16, 16, 16, 16, 15, 15},
			.pwrlvl_11a_5g =
				/* NA,   NA,   NA,   NA,   6M,   9M,   12M,  18M,  24M,  36M, */
				/* 48M,  54M */
			{0x80, 0x80, 0x80, 0x80, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_5g =
				/* MCS0, MCS1, MCS2, MCS3, MCS4, MCS5, MCS6, MCS7, MCS8, MCS9 */
			{20, 20, 20, 20, 18, 18, 16, 16, 16, 15},
			.pwrlvl_11ax_5g =
				/* MCS0, MCS1, MCS2, MCS3, MCS4, MCS5, MCS6, MCS7, MCS8, MCS9, */
				/* MCS10,MCS11 */
			{20, 20, 20, 20, 18, 18, 16, 16, 16, 15, 14, 14},
		},
	.txpwr_lvl_v3_gp[0] = { .enable = 1,
			.pwrlvl_11b_11ag_2g4 =
				/* 1M,   2M,   5M5,  11M,  6M,   9M,   12M,  18M,  24M,  36M, */
				/* 48M,  54M */
			{20, 20, 20, 20, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_2g4 =
				/* MCS0, MCS1, MCS2, MCS3, MCS4, MCS5, MCS6, MCS7, MCS8, MCS9 */
			{20, 20, 20, 20, 18, 18, 16, 16, 16, 16},
			.pwrlvl_11ax_2g4 =
				/* MCS0, MCS1, MCS2, MCS3, MCS4, MCS5, MCS6, MCS7, MCS8, MCS9, */
				/* MCS10,MCS11 */
			{20, 20, 20, 20, 18, 18, 16, 16, 16, 16, 15, 15},
			.pwrlvl_11a_5g =
				/* NA,   NA,   NA,   NA,   6M,   9M,   12M,  18M,  24M,  36M, */
				/* 48M,  54M */
			{0x80, 0x80, 0x80, 0x80, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_5g =
				/* MCS0, MCS1, MCS2, MCS3, MCS4, MCS5, MCS6, MCS7, MCS8, MCS9 */
			{20, 20, 20, 20, 18, 18, 16, 16, 16, 15},
			.pwrlvl_11ax_5g =
				/* MCS0, MCS1, MCS2, MCS3, MCS4, MCS5, MCS6, MCS7, MCS8, MCS9, */
				/* MCS10,MCS11 */
			{20, 20, 20, 20, 18, 18, 16, 16, 16, 15, 14, 14},
		},
	.txpwr_lvl_v3_gp[1] = { .enable = 1,
			.pwrlvl_11b_11ag_2g4 = {20, 20, 20, 20, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_2g4 = {20, 20, 20, 20, 18, 18, 16, 16, 16, 16},
			.pwrlvl_11ax_2g4 = {20, 20, 20, 20, 18, 18, 16, 16, 16, 16, 15, 15},
			.pwrlvl_11a_5g = {0x80, 0x80, 0x80, 0x80, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_5g = {20, 20, 20, 20, 18, 18, 16, 16, 16, 15},
			.pwrlvl_11ax_5g = {20, 20, 20, 20, 18, 18, 16, 16, 16, 15, 14, 14},
		},
	.txpwr_lvl_v3_gp[2] = { .enable = 1,
			.pwrlvl_11b_11ag_2g4 = {20, 20, 20, 20, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_2g4 = {20, 20, 20, 20, 18, 18, 16, 16, 16, 16},
			.pwrlvl_11ax_2g4 = {20, 20, 20, 20, 18, 18, 16, 16, 16, 16, 15, 15},
			.pwrlvl_11a_5g = {0x80, 0x80, 0x80, 0x80, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_5g = {20, 20, 20, 20, 18, 18, 16, 16, 16, 15},
			.pwrlvl_11ax_5g = {20, 20, 20, 20, 18, 18, 16, 16, 16, 15, 14, 14},
		},
	.txpwr_lvl_v3_gp[3] = { .enable = 1,
			.pwrlvl_11b_11ag_2g4 = {20, 20, 20, 20, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_2g4 = {20, 20, 20, 20, 18, 18, 16, 16, 16, 16},
			.pwrlvl_11ax_2g4 = {20, 20, 20, 20, 18, 18, 16, 16, 16, 16, 15, 15},
			.pwrlvl_11a_5g = {0x80, 0x80, 0x80, 0x80, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_5g = {20, 20, 20, 20, 18, 18, 16, 16, 16, 15},
			.pwrlvl_11ax_5g = {20, 20, 20, 20, 18, 18, 16, 16, 16, 15, 14, 14},
		},
	.txpwr_lvl_v3_gp[4] = { .enable = 1,
			.pwrlvl_11b_11ag_2g4 = {20, 20, 20, 20, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_2g4 = {20, 20, 20, 20, 18, 18, 16, 16, 16, 16},
			.pwrlvl_11ax_2g4 = {20, 20, 20, 20, 18, 18, 16, 16, 16, 16, 15, 15},
			.pwrlvl_11a_5g = {0x80, 0x80, 0x80, 0x80, 20, 20, 20, 20, 18, 18, 16, 16},
			.pwrlvl_11n_11ac_5g = {20, 20, 20, 20, 18, 18, 16, 16, 16, 15},
			.pwrlvl_11ax_5g = {20, 20, 20, 20, 18, 18, 16, 16, 16, 15, 14, 14},
		},
	.txpwr_loss = { .loss_enable_2g4 = 1,
			.loss_value_2g4 = 0,
			.loss_enable_5g = 1,
			.loss_value_5g = 0,
		},
	.txpwr_ofst = { .enable = 1,
			.chan_1_4 = 0,
			.chan_5_9 = 0,
			.chan_10_13 = 0,
			.chan_36_64 = 0,
			.chan_100_120 = 0,
			.chan_122_140 = 0,
			.chan_142_165 = 0,
		},
	.txpwr_ofst2x = { .enable = 0,
			.pwrofst2x_tbl_2g4 = {
					/* ch1-4, ch5-9, ch10-13 */
					{0, 0, 0}, /* 11b */
					{0, 0, 0}, /* ofdm_highrate */
					{0, 0, 0}, /* ofdm_lowrate */
				},
			.pwrofst2x_tbl_5g = {
					/* ch42,  ch58, ch106,ch122,ch138,ch155 */
					{0, 0, 0, 0, 0, 0}, /* ofdm_lowrate */
					{0, 0, 0, 0, 0, 0}, /* ofdm_highrate */
					{0, 0, 0, 0, 0, 0}, /* ofdm_midrate */
				},
		},
	.xtal_cap = { .enable = 0,
			.xtal_cap = 24,
			.xtal_cap_fine = 31,
		},
};

int aicwf_request_firmware(const struct firmware **fw, const char *name,
			   struct device *dev)
{
	char *fw_name;
	int ret;

	if (!name || !name[0])
		return -EINVAL;

	fw_name = kasprintf(GFP_KERNEL, AIC8800_FW_DIR "%s", name);
	if (!fw_name)
		return -ENOMEM;

	ret = request_firmware(fw, fw_name, dev);
	kfree(fw_name);

	return ret;
}

#define MD5PINRT                                                               \
	"file "                                                                    \
	"md5:%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x\n"

static int aicwf_load_firmware(u32 **fw_buf, const char *name,
			       struct device *device)
{
	const struct firmware *fw = NULL;
	u32 *dst = NULL;
	void *buffer = NULL;
	u8 digest[MD5_DIGEST_SIZE];
	int size = 0;
	int ret = 0;

	dev_dbg(device, "request firmware = %s\n", name);

	ret = aicwf_request_firmware(&fw, name, device);

	if (ret < 0) {
		dev_dbg(device, "load %s fail\n", name);
		return ret;
	}

	size = fw->size;
	dst = (u32 *)fw->data;

	if (size <= 0) {
		dev_dbg(device, "wrong size of firmware file\n");
		release_firmware(fw);
		return -1;
	}

	buffer = vmalloc(size);
	if (!buffer) {
		release_firmware(fw);
		return -ENOMEM;
	}
	memset(buffer, 0, size);
	memcpy(buffer, dst, size);

	*fw_buf = buffer;

	md5(buffer, size, digest);
	dev_dbg(device, MD5PINRT, digest[0], digest[1], digest[2], digest[3],
		digest[4], digest[5], digest[6], digest[7], digest[8], digest[9],
		digest[10], digest[11], digest[12], digest[13], digest[14], digest[15]);

	release_firmware(fw);

	return size;
}

/* buffer is allocated by kzalloc */
int aicwf_request_firmware_common(struct aicwf_hw *aicwf_hw, u32 **buffer,
				  const char *filename)
{
	int size;

	dev_dbg(aicwf_hw->dev, "load file %s\n", filename);

	size = aicwf_load_firmware(buffer, filename, aicwf_hw->dev);

	return size;
}

static void aicwf_restore_firmware(u32 **fw_buf)
{
	vfree(*fw_buf);
	*fw_buf = NULL;
}

void aicwf_release_firmware_common(u32 **buffer)
{
	aicwf_restore_firmware(buffer);
}

/**
 * aicwf_plat_bin_fw_upload_chunk - Load the requested binary FW into embedded
 * side.
 *
 * @aicwf_hw: Main driver data
 * @fw_addr: Address where the fw must be loaded
 * @filename: Name of the fw.
 * @chunk: Number of bytes written per DBG_MEM_BLOCK_WRITE_REQ (at most 1024)
 *
 * Load a fw, stored as a binary file, into the specified address.
 *
 * Return: 0 on success, or a negative error code.
 */
int aicwf_plat_bin_fw_upload_chunk(struct aicwf_hw *aicwf_hw, u32 fw_addr,
				   const char *filename, int chunk)
{
	u32 *dst = NULL;
	int i;
	int size;
	int err = 0;

	dev_dbg(aicwf_hw->dev, "upload %s firmware, @ = %x\n", filename, fw_addr);

	size = aicwf_request_firmware_common(aicwf_hw, &dst, filename);
	if (size <= 0) {
		dev_err(aicwf_hw->dev, "failed to load %s: %d\n", filename, size);
		vfree(dst);
		return size < 0 ? size : -EINVAL;
	}

	for (i = 0; i < size; i += chunk) {
		err = aicwf_send_dbg_mem_block_write_req(aicwf_hw, fw_addr + i,
							 min(size - i, chunk),
							 dst + i / 4);
		if (err) {
			dev_err(aicwf_hw->dev, "bin upload fail: %x, err:%d\n",
				fw_addr + i, err);
			break;
		}
	}

	aicwf_release_firmware_common(&dst);

	return err;
}

/**
 * aicwf_plat_bin_fw_upload - Load the requested binary FW into embedded
 * side, 1KB at a time.
 *
 * @aicwf_hw: Main driver data
 * @fw_addr: Address where the fw must be loaded
 * @filename: Name of the fw.
 *
 * Return: 0 on success, or a negative error code.
 */
int aicwf_plat_bin_fw_upload(struct aicwf_hw *aicwf_hw, u32 fw_addr,
			     const char *filename)
{
	return aicwf_plat_bin_fw_upload_chunk(aicwf_hw, fw_addr, filename, 1024);
}

static const struct nvram_info_t nvram_defaults = {
	.txpwr_idx = {.enable = 1,
			.dsss = 9,
			.ofdmlowrate_2g4 = 8,
			.ofdm64qam_2g4 = 8,
			.ofdm256qam_2g4 = 8,
			.ofdm1024qam_2g4 = 8,
			.ofdmlowrate_5g = 11,
			.ofdm64qam_5g = 10,
			.ofdm256qam_5g = 9,
			.ofdm1024qam_5g = 9},
	.txpwr_ofst = { .enable = 1,
			.chan_1_4 = 0,
			.chan_5_9 = 0,
			.chan_10_13 = 0,
			.chan_36_64 = 0,
			.chan_100_120 = 0,
			.chan_122_140 = 0,
			.chan_142_165 = 0,
		},
	.xtal_cap = { .enable = 0,
			.xtal_cap = 24,
			.xtal_cap_fine = 31,
		},
};

/**
 * aicwf_plat_userconfig_init - Start from the built-in configuration
 * @aicwf_hw: Main driver data
 *
 * The userconfig and nvram files parsed later only override these values.
 */
void aicwf_plat_userconfig_init(struct aicwf_hw *aicwf_hw)
{
	aicwf_hw->userconfig = userconfig_defaults;
	aicwf_hw->nvram = nvram_defaults;
}

void get_userconfig_txpwr_ofst2x_in_fdrv(struct aicwf_hw *aicwf_hw,
					 struct txpwr_ofst2x_conf *txpwr_ofst2x)
{
	struct userconfig_info_t *uc = &aicwf_hw->userconfig;
	int type, ch_grp;
	*txpwr_ofst2x = uc->txpwr_ofst2x;
	pr_debug("enable      :%d\n", txpwr_ofst2x->enable);
	pr_debug("pwrofst2x 2.4g: [0]:11b, [1]:ofdm_highrate, [2]:ofdm_lowrate\n  chan=\t1-4\t5-9\t10-13");

	for (type = 0; type < 3; type++) {
		pr_debug("\n  [%d] =", type);
		for (ch_grp = 0; ch_grp < 3; ch_grp++) {
			pr_debug("\t%d",
				 txpwr_ofst2x->pwrofst2x_tbl_2g4[type][ch_grp]);
		}
	}
	pr_debug("\npwrofst2x 5g: [0]:ofdm_lowrate, [1]:ofdm_highrate, [2]:ofdm_midrate\n  chan=\t36-50\t51-64\t98-114\t115-130\t131-146\t147-166");
	for (type = 0; type < 3; type++) {
		pr_debug("\n  [%d] =", type);
		for (ch_grp = 0; ch_grp < 6; ch_grp++) {
			pr_debug("\t%d",
				 txpwr_ofst2x->pwrofst2x_tbl_5g[type][ch_grp]);
		}
	}
	pr_debug("\n");
}

void get_userconfig_xtal_cap(struct aicwf_hw *aicwf_hw,
			     struct xtal_cap_conf *xtal_cap)
{
	struct userconfig_info_t *uc = &aicwf_hw->userconfig;

	if (aicwf_hw->nvram.xtal_cap.enable)
		*xtal_cap = aicwf_hw->nvram.xtal_cap;

	if (uc->xtal_cap.enable)
		*xtal_cap = uc->xtal_cap;

	pr_debug("enable       :%d\n", xtal_cap->enable);
	pr_debug("xtal_cap     :%d\n", xtal_cap->xtal_cap);
	pr_debug("xtal_cap_fine:%d\n",
		 xtal_cap->xtal_cap_fine);
}

int aicwf_atoi(char *value)
{
	int result;

	if (kstrtoint(value, 10, &result))
		return 0;

	return result;
}

static int aicwf_parse_mul_value(char *line, char *val[])
{
	int nargs = 0;

	while (nargs < 10) {
		while ((*line == ' ') || (*line == '\t'))
			++line;

		if (*line == '\0') { /* end of line, no more args    */
			return nargs;
		}

		val[nargs++] = line; /* begin of argument string    */

		/* find end of string */
		while (*line && (*line != ' ') && (*line != '\t'))
			++line;

		if (*line == '\0') { /* end of line, no more args    */
			return nargs;
		}

		*line++ = '\0'; /* terminate current arg     */
	}

	pr_debug("nargs: %d\n", nargs);
	return nargs;
}

static void aicwf_plat_nvram_set_value_group(struct aicwf_hw *aicwf_hw,
					     char *command, char *value)
{
	struct userconfig_info_t *uc = &aicwf_hw->userconfig;
	char *mul_val[10];
	int i;

	/* Store parsed user configuration values for later firmware setup. */
	pr_debug("command=%s value=%s\n", command, value);
	if (!strcmp(command, "enable")) {
		uc->txpwr_lvl.enable = aicwf_atoi(value);
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].enable = aicwf_atoi(value);
	} else if (!strcmp(command, "dsss")) {
		uc->txpwr_lvl.dsss = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdmlowrate_2g4")) {
		uc->txpwr_lvl.ofdmlowrate_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm64qam_2g4")) {
		uc->txpwr_lvl.ofdm64qam_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm256qam_2g4")) {
		uc->txpwr_lvl.ofdm256qam_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm1024qam_2g4")) {
		uc->txpwr_lvl.ofdm1024qam_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdmlowrate_5g")) {
		uc->txpwr_lvl.ofdmlowrate_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm64qam_5g")) {
		uc->txpwr_lvl.ofdm64qam_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm256qam_5g")) {
		uc->txpwr_lvl.ofdm256qam_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm1024qam_5g")) {
		uc->txpwr_lvl.ofdm1024qam_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_1m_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[0] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11b_11ag_2m_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[1] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11b_11ag_5m5_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[2] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11b_11ag_11m_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[3] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11b_11ag_6m_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[4] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11b_11ag_9m_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[5] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11b_11ag_12m_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[6] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11b_11ag_18m_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[7] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11b_11ag_24m_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[8] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11b_11ag_36m_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[9] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11b_11ag_48m_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[10] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11b_11ag_54m_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11b_11ag_2g4[11] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs0_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_2g4[0] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs1_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_2g4[1] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs2_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_2g4[2] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs3_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_2g4[3] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs4_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_2g4[4] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs5_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_2g4[5] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs6_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_2g4[6] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs7_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_2g4[7] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs8_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_2g4[8] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs9_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_2g4[9] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs0_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[0] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs1_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[1] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs2_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[2] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs3_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[3] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs4_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[4] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs5_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[5] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs6_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[6] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs7_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[7] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs8_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[8] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs9_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[9] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs10_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[10] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs11_2g4")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_2g4[11] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_1m_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[0] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_2m_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[1] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_5m5_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[2] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_11m_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[3] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_6m_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[4] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_9m_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[5] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_12m_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[6] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_18m_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[7] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_24m_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[8] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_36m_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[9] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_48m_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[10] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11a_54m_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11a_5g[11] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs0_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_5g[0] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs1_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_5g[1] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs2_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_5g[2] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs3_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_5g[3] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs4_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_5g[4] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs5_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_5g[5] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs6_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_5g[6] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs7_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_5g[7] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs8_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_5g[8] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs9_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11n_11ac_5g[9] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs0_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[0] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs1_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[1] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs2_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[2] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs3_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[3] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs4_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[4] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs5_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[5] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs6_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[6] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs7_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[7] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs8_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[8] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs9_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[9] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs10_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[10] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_11ax_mcs11_5g")) {
		if (aicwf_parse_mul_value(value, mul_val) < REGION_NUM_MAX)
			return;
		for (i = 0; i < REGION_NUM_MAX; i++)
			uc->txpwr_lvl_v3_gp[i].pwrlvl_11ax_5g[11] =
				aicwf_atoi(mul_val[i]);
	} else if (!strcmp(command, "lvl_adj_enable")) {
		uc->txpwr_lvl_adj.enable = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_2g4_chan_1_4")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_2g4[0] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_2g4_chan_5_9")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_2g4[1] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_2g4_chan_10_13")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_2g4[2] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_42")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[0] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_58")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[1] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_106")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[2] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_122")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[3] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_138")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[4] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_155")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[5] = aicwf_atoi(value);
	} else if (!strcmp(command, "loss_enable_2g4")) {
		uc->txpwr_loss.loss_enable_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "loss_value_2g4")) {
		uc->txpwr_loss.loss_value_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "loss_enable_5g")) {
		uc->txpwr_loss.loss_enable_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "loss_value_5g")) {
		uc->txpwr_loss.loss_value_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_enable")) {
		uc->txpwr_ofst.enable = aicwf_atoi(value);
		uc->txpwr_ofst2x.enable = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_1_4")) {
		uc->txpwr_ofst.chan_1_4 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_5_9")) {
		uc->txpwr_ofst.chan_5_9 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_10_13")) {
		uc->txpwr_ofst.chan_10_13 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_36_64")) {
		uc->txpwr_ofst.chan_36_64 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_100_120")) {
		uc->txpwr_ofst.chan_100_120 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_122_140")) {
		uc->txpwr_ofst.chan_122_140 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_142_165")) {
		uc->txpwr_ofst.chan_142_165 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_11b_chan_1_4")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[0][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_11b_chan_5_9")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[0][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_11b_chan_10_13")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[0][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_highrate_chan_1_4")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[1][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_highrate_chan_5_9")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[1][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_highrate_chan_10_13")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[1][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_lowrate_chan_1_4")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[2][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_lowrate_chan_5_9")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[2][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_lowrate_chan_10_13")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[2][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_42")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_58")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_106")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_122")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][3] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_138")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][4] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_155")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][5] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_42")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_58")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_106")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_122")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][3] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_138")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][4] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_155")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][5] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_42")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_58")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_106")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_122")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][3] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_138")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][4] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_155")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][5] = aicwf_atoi(value);
	} else if (!strcmp(command, "xtal_enable")) {
		uc->xtal_cap.enable = aicwf_atoi(value);
	} else if (!strcmp(command, "xtal_cap")) {
		uc->xtal_cap.xtal_cap = aicwf_atoi(value);
	} else if (!strcmp(command, "xtal_cap_fine")) {
		uc->xtal_cap.xtal_cap_fine = aicwf_atoi(value);
	} else {
		pr_err("invalid cmd: %s\n", command);
	}
}

static void aicwf_plat_nvram_set_value_v3(struct aicwf_hw *aicwf_hw,
					  char *command, char *value)
{
	struct userconfig_info_t *uc = &aicwf_hw->userconfig;

	/* Store parsed user configuration values for later firmware setup. */
	pr_debug("command=%s value=%s\n", command, value);
	if (!strcmp(command, "enable")) {
		uc->txpwr_lvl.enable = aicwf_atoi(value);
		uc->txpwr_lvl_v3.enable = aicwf_atoi(value);
	} else if (!strcmp(command, "dsss")) {
		uc->txpwr_lvl.dsss = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdmlowrate_2g4")) {
		uc->txpwr_lvl.ofdmlowrate_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm64qam_2g4")) {
		uc->txpwr_lvl.ofdm64qam_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm256qam_2g4")) {
		uc->txpwr_lvl.ofdm256qam_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm1024qam_2g4")) {
		uc->txpwr_lvl.ofdm1024qam_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdmlowrate_5g")) {
		uc->txpwr_lvl.ofdmlowrate_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm64qam_5g")) {
		uc->txpwr_lvl.ofdm64qam_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm256qam_5g")) {
		uc->txpwr_lvl.ofdm256qam_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "ofdm1024qam_5g")) {
		uc->txpwr_lvl.ofdm1024qam_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_1m_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[0] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_2m_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[1] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_5m5_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[2] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_11m_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[3] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_6m_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[4] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_9m_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[5] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_12m_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[6] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_18m_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[7] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_24m_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[8] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_36m_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[9] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_48m_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[10] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11b_11ag_54m_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11b_11ag_2g4[11] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs0_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_2g4[0] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs1_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_2g4[1] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs2_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_2g4[2] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs3_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_2g4[3] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs4_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_2g4[4] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs5_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_2g4[5] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs6_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_2g4[6] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs7_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_2g4[7] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs8_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_2g4[8] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs9_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_2g4[9] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs0_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[0] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs1_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[1] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs2_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[2] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs3_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[3] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs4_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[4] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs5_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[5] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs6_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[6] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs7_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[7] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs8_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[8] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs9_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[9] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs10_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[10] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs11_2g4")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_2g4[11] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_1m_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[0] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_2m_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[1] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_5m5_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[2] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_11m_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[3] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_6m_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[4] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_9m_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[5] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_12m_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[6] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_18m_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[7] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_24m_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[8] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_36m_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[9] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_48m_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[10] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11a_54m_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11a_5g[11] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs0_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_5g[0] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs1_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_5g[1] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs2_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_5g[2] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs3_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_5g[3] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs4_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_5g[4] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs5_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_5g[5] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs6_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_5g[6] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs7_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_5g[7] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs8_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_5g[8] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11n_11ac_mcs9_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11n_11ac_5g[9] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs0_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[0] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs1_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[1] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs2_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[2] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs3_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[3] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs4_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[4] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs5_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[5] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs6_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[6] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs7_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[7] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs8_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[8] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs9_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[9] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs10_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[10] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_11ax_mcs11_5g")) {
		uc->txpwr_lvl_v3.pwrlvl_11ax_5g[11] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_enable")) {
		uc->txpwr_lvl_adj.enable = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_2g4_chan_1_4")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_2g4[0] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_2g4_chan_5_9")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_2g4[1] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_2g4_chan_10_13")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_2g4[2] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_42")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[0] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_58")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[1] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_106")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[2] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_122")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[3] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_138")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[4] = aicwf_atoi(value);
	} else if (!strcmp(command, "lvl_adj_5g_chan_155")) {
		uc->txpwr_lvl_adj.pwrlvl_adj_tbl_5g[5] = aicwf_atoi(value);
	} else if (!strcmp(command, "loss_enable_2g4")) {
		uc->txpwr_loss.loss_enable_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "loss_value_2g4")) {
		uc->txpwr_loss.loss_value_2g4 = aicwf_atoi(value);
	} else if (!strcmp(command, "loss_enable_5g")) {
		uc->txpwr_loss.loss_enable_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "loss_value_5g")) {
		uc->txpwr_loss.loss_value_5g = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_enable")) {
		uc->txpwr_ofst.enable = aicwf_atoi(value);
		uc->txpwr_ofst2x.enable = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_1_4")) {
		uc->txpwr_ofst.chan_1_4 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_5_9")) {
		uc->txpwr_ofst.chan_5_9 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_10_13")) {
		uc->txpwr_ofst.chan_10_13 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_36_64")) {
		uc->txpwr_ofst.chan_36_64 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_100_120")) {
		uc->txpwr_ofst.chan_100_120 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_122_140")) {
		uc->txpwr_ofst.chan_122_140 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_chan_142_165")) {
		uc->txpwr_ofst.chan_142_165 = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_11b_chan_1_4")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[0][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_11b_chan_5_9")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[0][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_11b_chan_10_13")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[0][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_highrate_chan_1_4")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[1][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_highrate_chan_5_9")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[1][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_highrate_chan_10_13")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[1][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_lowrate_chan_1_4")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[2][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_lowrate_chan_5_9")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[2][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_2g4_ofdm_lowrate_chan_10_13")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_2g4[2][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_42")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_58")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_106")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_122")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][3] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_138")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][4] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_lowrate_chan_155")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[0][5] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_42")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_58")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_106")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_122")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][3] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_138")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][4] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_highrate_chan_155")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[1][5] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_42")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][0] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_58")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][1] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_106")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][2] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_122")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][3] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_138")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][4] = aicwf_atoi(value);
	} else if (!strcmp(command, "ofst_5g_ofdm_midrate_chan_155")) {
		uc->txpwr_ofst2x.pwrofst2x_tbl_5g[2][5] = aicwf_atoi(value);
	} else if (!strcmp(command, "xtal_enable")) {
		uc->xtal_cap.enable = aicwf_atoi(value);
	} else if (!strcmp(command, "xtal_cap")) {
		uc->xtal_cap.xtal_cap = aicwf_atoi(value);
	} else if (!strcmp(command, "xtal_cap_fine")) {
		uc->xtal_cap.xtal_cap_fine = aicwf_atoi(value);
	} else {
		pr_err("invalid cmd: %s\n", command);
	}
}

void aicwf_plat_userconfig_parsing3(struct aicwf_hw *aicwf_hw, char *buffer,
				    int size)
{
	int i = 0;
	int parse_state = 0;
	char command[64];
	char value[100];
	int char_counter = 0;
	u8 area_pw = 0;
	bool skip_line = false;

	memset(command, 0, 64);
	memset(value, 0, 100);

	for (i = 0; i < size; i++) {
		/* Send command or print nvram log when char is \r or \n */
		if (buffer[i] == 0x0a || buffer[i] == 0x0d) {
			if (!skip_line && command[0] != 0 && value[0] != 0) {
				if (parse_state == PRINT) {
					if (area_pw == 0 &&
					    strnstr(value, "SRRC", strlen(value))) {
						area_pw = 1;
						pr_debug("use diff_area_power userconfig\n");
					}
					pr_debug("%s\n", value);
				} else if (parse_state == GET_VALUE) {
					if (area_pw)
						aicwf_plat_nvram_set_value_group(aicwf_hw, command,
										 value);
					else
						aicwf_plat_nvram_set_value_v3(aicwf_hw, command,
									      value);
				}
			}
			/* Reset command value and char_counter */
			memset(command, 0, 64);
			memset(value, 0, 100);
			char_counter = 0;
			parse_state = INIT;
			skip_line = false;
			continue;
		}

		if (skip_line)
			continue;

		/* Switch parser state */
		if (parse_state == INIT) {
			if (buffer[i] == '#') {
				parse_state = PRINT;
				continue;
			} else if (buffer[i] == 0x0a || buffer[i] == 0x0d) {
				parse_state = INIT;
				continue;
			} else {
				parse_state = CMD;
			}
		}

		/* Fill data to command and value */
		if (parse_state == PRINT) {
			command[0] = 0x01;
			if (char_counter >= sizeof(value) - 1) {
				skip_line = true;
				continue;
			}
			value[char_counter] = buffer[i];
			char_counter++;
		} else if (parse_state == CMD) {
			if (command[0] != 0 && buffer[i] == '=') {
				parse_state = GET_VALUE;
				char_counter = 0;
				continue;
			}
			if (char_counter >= sizeof(command) - 1) {
				skip_line = true;
				continue;
			}
			command[char_counter] = buffer[i];
			char_counter++;
		} else if (parse_state == GET_VALUE) {
			if (buffer[i] != 0x2D &&
			    (buffer[i] < 0x30 || buffer[i] > 0x39) &&
			    buffer[i] != 0x20)
				continue;
			if (char_counter >= sizeof(value) - 1) {
				skip_line = true;
				continue;
			}
			value[char_counter] = buffer[i];
			char_counter++;
		}
	}
}

void get_userconfig_txpwr_lvl_group_in_fdrv(struct aicwf_hw *aicwf_hw,
					    struct txpwr_lvl_conf_v3 *txpwr_lvl_v3,
					    int index_reg)
{
	struct userconfig_info_t *uc = &aicwf_hw->userconfig;

	*txpwr_lvl_v3 = uc->txpwr_lvl_v3_gp[index_reg];

	pr_debug("enable:%d\n", txpwr_lvl_v3->enable);
	pr_debug("lvl_11b_11ag_1m_2g4:%d\n", txpwr_lvl_v3->pwrlvl_11b_11ag_2g4[0]);
}

void get_userconfig_txpwr_lvl_adj_in_fdrv(struct aicwf_hw *aicwf_hw,
					  struct txpwr_lvl_adj_conf *txpwr_lvl_adj)
{
	struct userconfig_info_t *uc = &aicwf_hw->userconfig;

	*txpwr_lvl_adj = uc->txpwr_lvl_adj;

	pr_debug("enable:%d\n", txpwr_lvl_adj->enable);
	pr_debug("lvl_adj_2g4_chan_1_4:%d\n", txpwr_lvl_adj->pwrlvl_adj_tbl_2g4[0]);
}

/* Load user configuration through the selected chip operations. */
static int aicwf_plat_userconfig_load(struct aicwf_hw *aicwf_hw)
{
	aic_chip_userconfig_load(aicwf_hw);
	return 0;
}

void get_userconfig_txpwr_loss(struct aicwf_hw *aicwf_hw,
			       struct txpwr_loss_conf *txpwr_loss)
{
	struct userconfig_info_t *uc = &aicwf_hw->userconfig;

	txpwr_loss->loss_enable_2g4 = uc->txpwr_loss.loss_enable_2g4;
	txpwr_loss->loss_value_2g4 = uc->txpwr_loss.loss_value_2g4;
	txpwr_loss->loss_enable_5g = uc->txpwr_loss.loss_enable_5g;
	txpwr_loss->loss_value_5g = uc->txpwr_loss.loss_value_5g;

	pr_debug("loss_enable_2g4: %d, val_2g4: %d, loss_enable_5g: %d, val_5g: %d\n",
		 txpwr_loss->loss_enable_2g4, txpwr_loss->loss_value_2g4,
		 txpwr_loss->loss_enable_5g, txpwr_loss->loss_value_5g);
}

/**
 * aicwf_platform_on - Load chip-specific user configuration
 *
 * @aicwf_hw: Main driver data
 *
 * Return: 0.
 */
int aicwf_platform_on(struct aicwf_hw *aicwf_hw)
{
	struct aicwf_plat *aicwf_plat = aicwf_hw->plat;

	if (aicwf_plat->enabled)
		return 0;

	aicwf_plat_userconfig_load(aicwf_hw);
	return 0;
}

/**
 * aicwf_platform_off - Stop deferred packet processing
 *
 * @aicwf_hw: Main driver data
 */
void aicwf_platform_off(struct aicwf_hw *aicwf_hw)
{
	tasklet_kill(&aicwf_hw->task);
	aicwf_hw->plat->enabled = false;
}

/**
 * aicwf_platform_init() - Initialize the platform
 *
 * @aicwf_plat: platform data (already updated by platform driver)
 * @platform_data: Pointer to store the main driver data pointer (aka aicwf_hw)
 *                That will be set as driver data for the platform driver
 * Return: 0 on success, < 0 otherwise
 *
 * Called by the platform driver after it has been probed
 */
int aicwf_platform_init(struct aicwf_plat *aicwf_plat, void **platform_data)
{
	int ret;

	aicwf_plat->enabled = false;

	ret = aicwf_cfg80211_init(aicwf_plat, platform_data);
	if (ret)
		return ret;

	aicwf_plat->enabled = true;
	return 0;
}

/**
 * aicwf_platform_deinit() - Deinitialize the platform
 *
 * @aicwf_hw: main driver data
 *
 * Called by the platform driver after it is removed
 */
void aicwf_platform_deinit(struct aicwf_hw *aicwf_hw)
{
	aicwf_cfg80211_deinit(aicwf_hw);
}

struct device *aicwf_platform_get_dev(struct aicwf_plat *aicwf_plat)
{
	return aicwf_plat->sdiodev->dev;
}
