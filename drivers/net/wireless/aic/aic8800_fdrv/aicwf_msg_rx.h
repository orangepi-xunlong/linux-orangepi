/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2020 AIC semiconductor.
 */

#ifndef _AICWF_MSG_RX_H_
#define _AICWF_MSG_RX_H_

void aicwf_rx_handle_msg(struct aicwf_hw *aicwf_hw, struct ipc_e2a_msg *msg);
void aicwf_rx_handle_print(struct aicwf_hw *aicwf_hw, u8 *msg, u32 len);

#endif /* _AICWF_MSG_RX_H_ */
