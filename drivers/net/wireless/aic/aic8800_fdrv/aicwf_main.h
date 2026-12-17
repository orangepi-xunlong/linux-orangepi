/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2020 AIC semiconductor.
 */

#ifndef _AICWF_MAIN_H_
#define _AICWF_MAIN_H_

#include <linux/delay.h>

#include "aicwf_defs.h"

int aicwf_cfg80211_init(struct aicwf_plat *aicwf_plat, void **platform_data);
void aicwf_cfg80211_deinit(struct aicwf_hw *aicwf_hw);
int aicwf_ic_rf_init(struct aicwf_hw *aicwf_hw);
int aicwf_ic_system_init(struct aicwf_hw *aicwf_hw);

#endif /* _AICWF_MAIN_H_ */
