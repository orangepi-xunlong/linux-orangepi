// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * IPC utility function declarations
 *
 */

#include "aicwf_utils.h"
#include "aicwf_defs.h"
#include "aicwf_msg_rx.h"
#include "aicwf_rx.h"
#include "aicwf_tx.h"

int aicwf_init_aic(struct aicwf_hw *aicwf_hw)
{
	int ret;

	aicwf_sdio_host_init(&aicwf_hw->sdio_env, aicwf_hw);
	ret = aicwf_cmd_mgr_init(aicwf_hw->cmd_mgr);
	if (ret)
		return ret;

	return 0;
}
