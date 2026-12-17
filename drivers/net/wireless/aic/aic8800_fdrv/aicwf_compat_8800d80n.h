/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2020 AIC semiconductor.
 */

#ifndef _AICWF_COMPAT_8800D80N_H_
#define _AICWF_COMPAT_8800D80N_H_
#include "aicwf_main.h"
#include "aicwf_msg_tx.h"
#include <linux/types.h>

int aicwf_set_rf_config_8800d80n(struct aicwf_hw *aicwf_hw,
				 struct mm_set_rf_calib_cfm *cfm);
int aicwf_plat_userconfig_load_8800d80n(struct aicwf_hw *aicwf_hw);
int aicwf_fw_download_8800d80n(struct aicwf_hw *aicwf_hw);

#endif
