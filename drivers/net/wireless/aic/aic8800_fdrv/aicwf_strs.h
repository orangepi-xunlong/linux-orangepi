/* SPDX-License-Identifier: GPL-2.0 */
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * Miscellaneous debug strings
 *
 */

#ifndef _AICWF_STRS_H_
#define _AICWF_STRS_H_

#include "lmac_msg.h"

#define AICWF_ID2STR(tag)                                               \
	({                                                                 \
		const typeof(tag) __tag = (tag);                               \
		((MSG_T(__tag) < ARRAY_SIZE(aicwf_id2str)) &&                   \
		 (aicwf_id2str[MSG_T(__tag)]) &&                                \
		 ((aicwf_id2str[MSG_T(__tag)])[MSG_I(__tag)]))                  \
		 ? (aicwf_id2str[MSG_T(__tag)])[MSG_I(__tag)]                \
		 : "unknown";                                               \
	})

extern const char *const *const aicwf_id2str[TASK_LAST_EMB + 1];

#endif /* _AICWF_STRS_H_ */
