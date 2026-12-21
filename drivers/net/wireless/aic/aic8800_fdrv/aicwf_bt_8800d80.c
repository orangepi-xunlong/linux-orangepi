// SPDX-License-Identifier: GPL-2.0
/*
 ******************************************************************************
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * @brief AIC8800D80 Bluetooth SDIO firmware loader
 *
 ******************************************************************************
 */

/*
 * Adapted from Yanli Yang's bluetooth-next v5 btaic_sdio.c. SDIO
 * function 1 is already owned by the WLAN driver. Use its bootrom
 * commands before starting the FMAC instead of probing a second driver.
 */
#include <linux/firmware.h>
#include <linux/overflow.h>
#include <linux/unaligned.h>
#include "aicwf_compat_8800d80.h"

#define AIC_BT_FW_ADID				"aic8800d80/fw_adid_8800d80_u02.bin"
#define AIC_BT_FW_PATCH				"aic8800d80/fw_patch_8800d80_u02.bin"
#define AIC_BT_FW_TABLE				"aic8800d80/fw_patch_table_8800d80_u02.bin"

#define AIC_BT_PATCH_TAG			"AICBT_PT_TAG"
#define AIC_BT_PATCH_TAG_SIZE			16
#define AIC_BT_PATCH_RECORD_HEADER_SIZE		24
#define AIC_BT_PATCH_PAIR_SIZE			8
#define AIC_BT_PATCH_BLOCK_SIZE			1024

#define AIC_BT_MODE_ONLY_COANT			5
#define AIC_BT_PORT_UART			2
#define AIC_BT_UART_BAUD			750000
#define AIC_BT_UART_FLOW_CTRL			1
#define AIC_BT_LOW_POWER_ENABLE			0
#define AIC_BT_TX_POWER_LEVEL			0x00006f2f

enum aic_bt_patch_type {
	AIC_BT_PATCH_INFO,
	AIC_BT_PATCH_TRAP,
	AIC_BT_PATCH_B4,
	AIC_BT_PATCH_MODE,
	AIC_BT_PATCH_POWER_ON,
	AIC_BT_PATCH_AF,
	AIC_BT_PATCH_VERSION,
};

static int aic_bt_upload_firmware(struct aicwf_hw *hw, const char *name,
				  u32 address)
{
	const struct firmware *firmware;
	size_t offset = 0;
	int err;

	err = request_firmware(&firmware, name, hw->dev);
	if (err)
		return dev_err_probe(hw->dev, err,
				     "failed to load %s\n", name);

	if (!firmware->size || firmware->size > U32_MAX - address) {
		err = -EFBIG;
		goto release;
	}

	while (offset < firmware->size) {
		size_t len = min_t(size_t, AIC_BT_PATCH_BLOCK_SIZE,
				   firmware->size - offset);

		err = aicwf_send_dbg_mem_block_write_req(hw, address + offset, len,
							 firmware->data + offset);
		if (err)
			goto release;
		offset += len;
	}

	dev_dbg(hw->dev, "loaded %s (%zu bytes) at 0x%08x\n",
		name, firmware->size, address);

release:
	release_firmware(firmware);
	return err;
}

static u32 aic_bt_mode_value(unsigned int pair, u32 firmware_value)
{
	switch (pair) {
	case 0:
		return 1;
	case 1:
		return U32_MAX;
	case 2:
		return 0;
	case 3:
		return AIC_BT_MODE_ONLY_COANT;
	case 4:
		return AIC_BT_PORT_UART;
	case 5:
		return AIC_BT_UART_BAUD;
	case 6:
		return AIC_BT_UART_FLOW_CTRL;
	case 7:
		return AIC_BT_LOW_POWER_ENABLE;
	case 8:
		return AIC_BT_TX_POWER_LEVEL;
	default:
		return firmware_value;
	}
}

static int aic_bt_process_patch_table(struct aicwf_hw *hw,
				      const struct firmware *firmware,
				      bool apply, u32 *adid_addr,
				      u32 *patch_addr)
{
	const u8 *data = firmware->data;
	size_t offset = AIC_BT_PATCH_TAG_SIZE;
	bool have_record = false;
	bool have_info = false;

	if (firmware->size < AIC_BT_PATCH_TAG_SIZE ||
	    memcmp(data, AIC_BT_PATCH_TAG, sizeof(AIC_BT_PATCH_TAG)))
		return -EBADMSG;

	while (offset < firmware->size) {
		const u8 *record;
		const u8 *pairs_data;
		size_t pairs_size;
		unsigned int pair;
		u32 pair_count;
		u32 type;
		int err;

		if (firmware->size - offset <
		    AIC_BT_PATCH_RECORD_HEADER_SIZE)
			return -EBADMSG;

		record = data + offset;
		type = get_unaligned_le32(record + 16);
		pair_count = get_unaligned_le32(record + 20);
		offset += AIC_BT_PATCH_RECORD_HEADER_SIZE;

		if (type >= 1000) {
			pairs_size = 0;
			pair_count = 0;
		} else if (check_mul_overflow((size_t)pair_count,
					      (size_t)AIC_BT_PATCH_PAIR_SIZE,
					      &pairs_size)) {
			return -EOVERFLOW;
		}

		if (pairs_size > firmware->size - offset)
			return -EBADMSG;

		pairs_data = data + offset;
		have_record = true;

		if (type == AIC_BT_PATCH_INFO) {
			if (pair_count < 2)
				return -EBADMSG;

			if (!have_info) {
				if (adid_addr)
					*adid_addr = get_unaligned_le32(pairs_data + 4);
				if (patch_addr)
					*patch_addr = get_unaligned_le32(pairs_data + 12);
				have_info = true;
			}
		}

		if (type == AIC_BT_PATCH_MODE && pair_count < 9)
			return -EBADMSG;

		if (!apply)
			goto next_record;

		if (type == AIC_BT_PATCH_VERSION) {
			dev_info(hw->dev, "BT patch version: %.*s\n",
				 (int)min_t(size_t, pairs_size, 80),
				 pairs_data);
			goto next_record;
		}

		for (pair = 0; pair < pair_count; pair++) {
			u32 address;
			u32 value;

			address = get_unaligned_le32(pairs_data +
						    pair * AIC_BT_PATCH_PAIR_SIZE);
			value = get_unaligned_le32(pairs_data +
						  pair * AIC_BT_PATCH_PAIR_SIZE + 4);
			if (type == AIC_BT_PATCH_MODE)
				value = aic_bt_mode_value(pair, value);

			err = aicwf_send_dbg_mem_write_req(hw, address, value);
			if (err)
				return err;
		}

		if (type == AIC_BT_PATCH_POWER_ON)
			usleep_range(50, 100);

next_record:
		offset += pairs_size;
	}

	if (!have_record || ((adid_addr || patch_addr) && !have_info))
		return -EBADMSG;

	return 0;
}

int aicwf_bt_download_8800d80(struct aicwf_hw *hw)
{
	const struct firmware *table;
	u32 adid_addr = 0, patch_addr = 0;
	int err;

	err = firmware_request_nowarn(&table, AIC_BT_FW_TABLE, hw->dev);
	if (err == -ENOENT)
		return 0;
	if (err)
		return err;

	err = aic_bt_process_patch_table(hw, table, false,
					 &adid_addr, &patch_addr);
	if (err) {
		dev_err(hw->dev, "invalid BT patch table: %d\n", err);
		goto release_table;
	}

	err = aic_bt_upload_firmware(hw, AIC_BT_FW_ADID, adid_addr);
	if (err)
		goto release_table;

	err = aic_bt_upload_firmware(hw, AIC_BT_FW_PATCH, patch_addr);
	if (err)
		goto release_table;

	err = aic_bt_process_patch_table(hw, table, true, NULL, NULL);
	if (!err)
		dev_info(hw->dev, "AIC8800D80 Bluetooth firmware ready\n");

release_table:
	release_firmware(table);
	return err;
}

MODULE_FIRMWARE(AIC_BT_FW_ADID);
MODULE_FIRMWARE(AIC_BT_FW_PATCH);
MODULE_FIRMWARE(AIC_BT_FW_TABLE);
