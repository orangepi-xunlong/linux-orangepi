/* SPDX-License-Identifier: GPL-2.0 */
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * IPC utility function declarations
 *
 */

#ifndef _AICWF_IPC_UTILS_H_
#define _AICWF_IPC_UTILS_H_

#include <linux/dma-mapping.h>
#include <linux/skbuff.h>
#include "lmac_msg.h"
#include "aicwf_config.h"

struct aicwf_hw;
struct aicwf_sta;

enum aicwf_dev_flag {
	AICWF_DEV_RESTARTING,
	AICWF_DEV_STACK_RESTARTING,
	AICWF_DEV_STARTED,
};

int aicwf_init_aic(struct aicwf_hw *aicwf_hw);

#endif /* _AICWF_IPC_UTILS_H_ */
