/* SPDX-License-Identifier: GPL-2.0 */
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * tx handle
 *
 */
#ifndef _AICWF_TX_H_
#define _AICWF_TX_H_

#include "hal_desc.h"
#include "ipc_shared.h"
#include "lmac_types.h"
#include "aicwf_txq.h"
#include <linux/ieee80211.h>
#include <linux/netdevice.h>
#include <net/cfg80211.h>

#define AICWF_HWQ_BK      0
#define AICWF_HWQ_BE      1
#define AICWF_HWQ_VI      2
#define AICWF_HWQ_VO      3

#define AICWF_TX_LIFETIME_MS 1000

#define AICWF_SWTXHDR_ALIGN_SZ  4
#define AICWF_SWTXHDR_ALIGN_MSK (AICWF_SWTXHDR_ALIGN_SZ - 1)
#define AICWF_SWTXHDR_ALIGN_PADS(x)                                             \
	((AICWF_SWTXHDR_ALIGN_SZ - ((x) & AICWF_SWTXHDR_ALIGN_MSK)) &                \
	 AICWF_SWTXHDR_ALIGN_MSK)
#if AICWF_SWTXHDR_ALIGN_SZ & AICWF_SWTXHDR_ALIGN_MSK
#error bad AICWF_SWTXHDR_ALIGN_SZ
#endif

#define TXU_CNTRL_RETRY       BIT(0)
#define TXU_CNTRL_MORE_DATA   BIT(2)
#define TXU_CNTRL_MGMT        BIT(3)
#define TXU_CNTRL_MGMT_NO_CCK BIT(4)
#define TXU_CNTRL_AMSDU       BIT(6)
#define TXU_CNTRL_MGMT_ROBUST BIT(7)
#define TXU_CNTRL_USE_4ADDR   BIT(8)
#define TXU_CNTRL_EOSP        BIT(9)
#define TXU_CNTRL_MESH_FWD    BIT(10)
#define TXU_CNTRL_TDLS        BIT(11)

/**
 * struct aicwf_sw_txhdr - Software part of tx header
 *
 * @aicwf_sta: Destination STA
 * @aicwf_vif: VIF transmitting the buffer
 * @txq: TX queue used to send the buffer
 * @hw_queue: Hardware queue index used to push the buffer
 * @frame_len: Frame size excluding the MAC header
 * @cookie: cfg80211 management TX cookie
 * @headroom: Headroom added for &struct aicwf_txhdr
 * @need_cfm: Whether the firmware must confirm this transmission
 * @skb: Socket buffer being transmitted
 * @desc: Descriptor copied to firmware-visible shared memory
 */
struct aicwf_sw_txhdr {
	struct aicwf_sta *aicwf_sta;
	struct aicwf_vif *aicwf_vif;
	struct aicwf_txq *txq;
	u8 hw_queue;
	u16 frame_len;
	u64 cookie;
	u16 headroom;
	u32 need_cfm;
	struct sk_buff *skb;
	struct txdesc_api desc;
};

/**
 * struct aicwf_txhdr - Structure to control transimission of packet
 * (Added in skb headroom)
 *
 * @sw_hdr: Information from driver
 * @cache_guard:
 * @hw_hdr: Information for/from hardware
 */
struct aicwf_txhdr {
	struct aicwf_sw_txhdr *sw_hdr;
	char cache_guard[L1_CACHE_BYTES];
	struct aicwf_hw_txhdr hw_hdr;
};

extern const int aicwf_tid2hwq[IEEE80211_NUM_TIDS];

u16 aicwf_select_txq(struct aicwf_vif *aicwf_vif, struct sk_buff *skb);
netdev_tx_t aicwf_start_xmit(struct sk_buff *skb, struct net_device *dev);

int aicwf_start_mgmt_xmit(struct aicwf_vif *vif, struct aicwf_sta *sta,
			  struct cfg80211_mgmt_tx_params *params, bool offchan,
			  u64 cookie);

int aicwf_txdatacfm(void *pthis, void *host_id);

struct aicwf_hw;
struct aicwf_sta;
void aicwf_set_traffic_status(struct aicwf_hw *aicwf_hw, struct aicwf_sta *sta,
			      bool available, u8 ps_id);

void aicwf_ps_bh_enable(struct aicwf_hw *aicwf_hw, struct aicwf_sta *sta,
			bool enable);

void aicwf_ps_bh_traffic_req(struct aicwf_hw *aicwf_hw, struct aicwf_sta *sta,
			     u16 pkt_req, u8 ps_id);

void aicwf_txq_credit_update(struct aicwf_hw *aicwf_hw, int sta_idx, u8 tid,
			     s8 update);

void aicwf_tx_push(struct aicwf_hw *aicwf_hw, struct aicwf_txhdr *txhdr, int flags);

#endif /* _AICWF_TX_H_ */
