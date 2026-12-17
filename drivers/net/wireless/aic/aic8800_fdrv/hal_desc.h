/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2020 AIC semiconductor.
 *
 * Hardware descriptor definitions.
 */

#ifndef _HAL_DESC_H_
#define _HAL_DESC_H_

#include "lmac_types.h"
#include "aicwf_config.h"

/* Rate definitions */

#define N_CCK   8
#define N_OFDM  8
#define N_HT    (8 * 2 * 2 * 4)
#define N_VHT   (10 * 4 * 2 * 8)
#define N_HE_SU (12 * 4 * 3 * 8)

/* Values for formatModTx */
#define FORMATMOD_NON_HT          0
#define FORMATMOD_NON_HT_DUP_OFDM 1
#define FORMATMOD_HT_MF           2
#define FORMATMOD_HT_GF           3
#define FORMATMOD_VHT             4
#define FORMATMOD_HE_SU           5
#define FORMATMOD_HE_MU           6
#define FORMATMOD_HE_ER           7
#define FORMATMOD_HE_TB           8

/* c.f RW-WLAN-nX-MAC-HW-UM */
union aicwf_rate_ctrl_info {
	struct {
		u32 mcs_index_tx : 7;
		u32 bw_tx : 2;
		u32 gi_and_pre_type_tx : 2;
		u32 format_mod_tx : 3;
		u32 nav_prot_frm_ex : 3;
		u32 mcs_index_prot_tx : 7;
		u32 bw_prot_tx : 2;
		u32 format_mod_prot_tx : 3;
		u32 n_retry : 3;
	};
	u32 value;
};

/**
 * union aicwf_hw_txstatus - Bitfield of confirmation status
 *
 * @tx_done: Packet has been processed by the firmware
 * @retry_required: Packet was transmitted but not acknowledged and must be
 *                  submitted again by the driver
 * @sw_retry_required: Packet was not transmitted by the firmware and must be
 *                     submitted again by the driver
 * @acknowledged: Packet was acknowledged by the peer
 * @reserved: Reserved status bits
 * @value: Complete status word
 */
union aicwf_hw_txstatus {
	struct {
		u32 tx_done : 1;
		u32 retry_required : 1;
		u32 sw_retry_required : 1;
		u32 acknowledged : 1;
		u32 reserved : 28;
	};
	u32 value;
};

/**
 * struct tx_cfm_tag - Structure indicating the status and other
 * information about the transmission
 *
 * @credits: Number of credits returned to the TX queue (0 or 1)
 * @ampdu_size: Number of frames in the A-MPDU when this was its last frame,
 *              0 when this was not the last frame, or 1 for a singleton
 * @status: Transmission status
 * @hostid: Host identifier of the transmitted buffer
 */
struct tx_cfm_tag {
	s8 credits;
	u8 ampdu_size;
	union aicwf_hw_txstatus status;
	u32 hostid;
};

/**
 * struct aicwf_hw_txhdr - Hardware part of tx header
 *
 * @cfm: Information updated by fw/hardware after sending a frame
 */
struct aicwf_hw_txhdr {
	struct tx_cfm_tag cfm;
};

/* Modem */

#define __MDM_MAJOR_VERSION(v) (((v) & 0xFF000000) >> 24)

/* conversion table from NL80211 to MACHW enum */
extern const int chnl2bw[];

/* conversion table from MACHW to NL80211 enum */
extern const int bw2chnl[];

#endif /* _HAL_DESC_H_ */
