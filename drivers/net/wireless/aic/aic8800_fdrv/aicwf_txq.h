/* SPDX-License-Identifier: GPL-2.0 */
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * tx queue function
 *
 */
#ifndef _AICWF_TXQ_H_
#define _AICWF_TXQ_H_

#include <linux/bitops.h>
#include <linux/ieee80211.h>
#include <linux/types.h>
#include "aicwf_config.h"

/*
 * Fullmac TXQ configuration:
 *  - STA: 1 TXQ per TID (limited to 8)
 *         1 TXQ for bufferable MGT frames
 *  - VIF: 1 TXQ for Multi/Broadcast +
 *         1 TXQ for MGT for unknown STAs or non-bufferable MGT frames
 *  - 1 TXQ for offchannel transmissions
 *
 *
 * Txq mapping looks like
 * for NX_REMOTE_STA_MAX=32 and NX_VIRT_DEV_MAX=4
 *
 * | TXQ | NDEV_ID | VIF |   STA |  TID | HWQ |
 * |-----+---------+-----+-------+------+-----|-
 * |   0 |       0 |     |     0 |    0 |   1 | 9 TXQ per STA
 * |   1 |       1 |     |     0 |    1 |   0 | (8 data + 1 mgmt)
 * |   2 |       2 |     |     0 |    2 |   0 |
 * |   3 |       3 |     |     0 |    3 |   1 |
 * |   4 |       4 |     |     0 |    4 |   2 |
 * |   5 |       5 |     |     0 |    5 |   2 |
 * |   6 |       6 |     |     0 |    6 |   3 |
 * |   7 |       7 |     |     0 |    7 |   3 |
 * |   8 |     N/A |     |     0 | MGMT |   3 |
 * |-----+---------+-----+-------+------+-----|-
 * | ... |         |     |       |      |     | Same for all STAs
 * |-----+---------+-----+-------+------+-----|-
 * | 288 |     256 |   0 | BC/MC |    0 |   1 | 1 TXQ for BC/MC per VIF
 * | ... |         |     |       |      |     |
 * | 291 |     256 |   3 | BC/MC |    0 |   1 |
 * |-----+---------+-----+-------+------+-----|-
 * | 292 |     N/A |   0 |   N/A | MGMT |   3 | 1 TXQ for unknown STA per VIF
 * | ... |         |     |       |      |     |
 * | 295 |     N/A |   3 |   N/A | MGMT |   3 |
 * |-----+---------+-----+-------+------+-----|-
 * | 296 |     N/A |     |   N/A | MGMT |   3 | 1 TXQ for offchannel frame
 */

#define NX_NB_TID_PER_STA 8
#define NX_NB_TXQ_PER_STA (NX_NB_TID_PER_STA + 1)
#define NX_NB_TXQ_PER_VIF 2
#define NX_NB_TXQ                                                              \
	((NX_NB_TXQ_PER_STA * NX_REMOTE_STA_MAX) +                                 \
	 (NX_NB_TXQ_PER_VIF * NX_VIRT_DEV_MAX) + 1)

#define NX_FIRST_VIF_TXQ_IDX  (NX_REMOTE_STA_MAX * NX_NB_TXQ_PER_STA)
#define NX_FIRST_BCMC_TXQ_IDX NX_FIRST_VIF_TXQ_IDX
#define NX_FIRST_UNK_TXQ_IDX  (NX_FIRST_BCMC_TXQ_IDX + NX_VIRT_DEV_MAX)

#define NX_OFF_CHAN_TXQ_IDX                                                    \
	(NX_FIRST_VIF_TXQ_IDX + (NX_VIRT_DEV_MAX * NX_NB_TXQ_PER_VIF))

#define NX_BCMC_TXQ_TYPE 0
#define NX_UNK_TXQ_TYPE  1

/*
 * Each data TXQ is a netdev queue. TXQ to send MGT are not data TXQ as
 * they did not received buffer from netdev interface.
 * Need to allocate the maximum case.
 * AP : all STAs + 1 BC/MC
 */
#define NX_NB_NDEV_TXQ ((NX_NB_TID_PER_STA * NX_REMOTE_STA_MAX) + 1)

#define NX_BCMC_TXQ_NDEV_IDX (NX_NB_TID_PER_STA * NX_REMOTE_STA_MAX)
#define NX_STA_NDEV_IDX(tid, sta_idx) ((tid) + (sta_idx) * NX_NB_TID_PER_STA)
#define NDEV_NO_TXQ                   0xffff
#if (NX_NB_NDEV_TXQ >= NDEV_NO_TXQ)
#error("Need to increase struct aicwf_txq->ndev_idx size")
#endif

/* stop netdev queue when number of queued buffers if greater than this  */
#define AICWF_NDEV_FLOW_CTRL_STOP    64
/* restart netdev queue when number of queued buffers is lower than this */
#define AICWF_NDEV_FLOW_CTRL_RESTART 64

#define TXQ_INACTIVE 0xffff
#if (NX_NB_TXQ >= TXQ_INACTIVE)
#error("Need to increase struct aicwf_txq->idx size")
#endif

#define NX_TXQ_INITIAL_CREDITS 64

/*
 * TXQ tid sorted by decreasing priority
 */
extern const int nx_tid_prio[NX_NB_TID_PER_STA];

/**
 * struct aicwf_hwq - Structure used to save information relative to
 *                   an AC TX queue (aka HW queue)
 * @list: TX queues with buffers ready for this hardware queue
 * @size: Queue capacity
 * @id: Hardware queue identifier
 * @need_processing: Whether the queue needs processing
 */
struct aicwf_hwq {
	struct list_head list;
	u8 size;
	u8 id;
	bool need_processing;
};

/**
 * enum aicwf_push_flags - Flags of pushed buffer
 *
 * @AICWF_PUSH_RETRY: Push a buffer for retry
 * @AICWF_PUSH_IMMEDIATE: Push a buffer without queuing it first
 */
enum aicwf_push_flags {
	AICWF_PUSH_RETRY = BIT(0),
	AICWF_PUSH_IMMEDIATE = BIT(1),
};

/**
 * enum aicwf_txq_flags - TXQ status flag
 *
 * @AICWF_TXQ_IN_HWQ_LIST: The queue is scheduled for transmission
 * @AICWF_TXQ_STOP_FULL: No more credits for the queue
 * @AICWF_TXQ_STOP_CSA: CSA is in progress
 * @AICWF_TXQ_STOP_STA_PS: Destiniation sta is currently in power save mode
 * @AICWF_TXQ_STOP_VIF_PS: Vif owning this queue is currently in power save mode
 * @AICWF_TXQ_STOP_CHAN: Channel of this queue is not the current active channel
 * @AICWF_TXQ_STOP: All possible reason to have a txq stopped
 * @AICWF_TXQ_NDEV_FLOW_CTRL: associated netdev queue is currently stopped.
 *                          Note: when a TXQ is flowctrl it is NOT stopped
 */
enum aicwf_txq_flags {
	AICWF_TXQ_IN_HWQ_LIST = BIT(0),
	AICWF_TXQ_STOP_FULL = BIT(1),
	AICWF_TXQ_STOP_CSA = BIT(2),
	AICWF_TXQ_STOP_STA_PS = BIT(3),
	AICWF_TXQ_STOP_VIF_PS = BIT(4),
	AICWF_TXQ_STOP_CHAN = BIT(5),
	AICWF_TXQ_STOP =
		(AICWF_TXQ_STOP_FULL | AICWF_TXQ_STOP_CSA | AICWF_TXQ_STOP_STA_PS |
		 AICWF_TXQ_STOP_VIF_PS | AICWF_TXQ_STOP_CHAN),
	AICWF_TXQ_NDEV_FLOW_CTRL = BIT(7),
};

/**
 * struct aicwf_txq - Structure used to save information relative to
 *                   a RA/TID TX queue
 *
 * @idx: Unique txq idx. Set to TXQ_INACTIVE if txq is not used.
 * @status: Bitfield of &enum aicwf_txq_flags
 * @credits: Number of buffers that can be pushed to the firmware
 * @pkt_sent: Number of consecutive packets sent while on the HW queue list
 * @pkt_pushed: Number of packets awaiting transmission confirmation per user
 * @sched_list: Node in the hardware queue scheduling list
 * @sk_list: Buffers waiting to be pushed to the firmware
 * @last_retry_skb: Last retry buffer in @sk_list, or %NULL when none is queued
 * @nb_retry: Number of queued retry packets
 * @hwq: Associated hardware queue
 * @push_limit: Maximum packets to push before leaving the hardware queue list
 * @tid: TID
 * @sta: STA associated with the queue
 * @ps_id: Power-save queue identifier (legacy or U-APSD)
 * @ndev_idx: Netdev queue index, or %NDEV_NO_TXQ for a non-netdev queue
 * @ndev: Net device of the corresponding VIF
 */
struct aicwf_txq {
	u16 idx;
	u8 status;
	s8 credits;
	u8 pkt_sent;
	u8 pkt_pushed[NX_USER_MAX];
	struct list_head sched_list;
	struct sk_buff_head sk_list;
	struct sk_buff *last_retry_skb;
	struct aicwf_hwq *hwq;
	int nb_retry;
	u8 push_limit;
	u8 tid;
	struct aicwf_sta *sta;
	u8 ps_id;
	u16 ndev_idx;
	struct net_device *ndev;
};

struct aicwf_sta;
struct aicwf_vif;
struct aicwf_hw;

static inline bool aicwf_txq_is_stopped(struct aicwf_txq *txq)
{
	return (txq->status & AICWF_TXQ_STOP);
}

static inline bool aicwf_txq_is_full(struct aicwf_txq *txq)
{
	return (txq->status & AICWF_TXQ_STOP_FULL);
}

static inline bool aicwf_txq_is_scheduled(struct aicwf_txq *txq)
{
	return (txq->status & AICWF_TXQ_IN_HWQ_LIST);
}

struct aicwf_txq *aicwf_txq_sta_get(struct aicwf_sta *sta, u8 tid,
				    struct aicwf_hw *aicwf_hw);
struct aicwf_txq *aicwf_txq_vif_get(struct aicwf_vif *vif, u8 type);

void aicwf_txq_sta_init(struct aicwf_hw *aicwf_hw, struct aicwf_sta *aicwf_sta,
			u8 status);
void aicwf_txq_sta_deinit(struct aicwf_hw *aicwf_hw, struct aicwf_sta *aicwf_sta);
void aicwf_txq_unk_vif_init(struct aicwf_vif *aicwf_vif);
void aicwf_txq_unk_vif_deinit(struct aicwf_vif *vif);
void aicwf_txq_offchan_init(struct aicwf_vif *aicwf_vif);
void aicwf_txq_offchan_deinit(struct aicwf_vif *aicwf_vif);

void aicwf_txq_add_to_hw_list(struct aicwf_txq *txq);
void aicwf_txq_del_from_hw_list(struct aicwf_txq *txq);
void aicwf_txq_stop(struct aicwf_txq *txq, u16 reason);
void aicwf_txq_start(struct aicwf_txq *txq, u16 reason);
void aicwf_txq_vif_start(struct aicwf_vif *vif, u16 reason,
			 struct aicwf_hw *aicwf_hw);
void aicwf_txq_vif_stop(struct aicwf_vif *vif, u16 reason,
			struct aicwf_hw *aicwf_hw);

void aicwf_txq_sta_start(struct aicwf_sta *sta, u16 reason,
			 struct aicwf_hw *aicwf_hw);
void aicwf_txq_sta_stop(struct aicwf_sta *sta, u16 reason,
			struct aicwf_hw *aicwf_hw);
void aicwf_txq_offchan_start(struct aicwf_hw *aicwf_hw);

int aicwf_txq_queue_skb(struct sk_buff *skb, struct aicwf_txq *txq,
			struct aicwf_hw *aicwf_hw, bool retry);
void aicwf_txq_confirm_any(struct aicwf_hw *aicwf_hw, struct aicwf_txq *txq,
			   struct aicwf_hwq *hwq);

void aicwf_hwq_init(struct aicwf_hw *aicwf_hw);
void aicwf_hwq_process(struct aicwf_hw *aicwf_hw, struct aicwf_hwq *hwq);
void aicwf_hwq_process_all(struct aicwf_hw *aicwf_hw);
void aicwf_txq_flush(struct aicwf_hw *aicwf_hw, struct aicwf_txq *txq);

#endif /* _AICWF_TXQ_H_ */
