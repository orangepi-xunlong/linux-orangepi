/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2020 AIC semiconductor.
 */

#ifndef _AICWF_TXRXIF_H_
#define _AICWF_TXRXIF_H_

#include "ipc_shared.h"
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/skbuff.h>
#include "aicwf_sdio.h"
#include "aic_bus.h"

#define CMD_BUF_MAX        1536
#define TXPKT_BLOCKSIZE    512
#define MAX_AGGR_TXPKT_LEN (1536 * 64)
#define TX_ALIGNMENT       4

#define RX_HWHRD_LEN     60 /* 58->60 word allined */
#define CCMP_OR_WEP_INFO 8
#define MAX_RXQLEN       2000
#define RX_ALIGNMENT     4

#define DEFRAG_MAX_WAIT 40 /* 100 */

#define MAX_REORD_RXFRAME     250
#define REORDER_UPDATE_TIME   100/* 50 */
#define AICWF_REORDER_WINSIZE 64
#define SN_LESS(a, b)         ((((a) - (b)) & 0x800) != 0)
#define SN_EQUAL(a, b)        ((a) == (b))

struct frame_queue {
	u16 num_prio;
	u16 hi_prio;
	u16 qmax; /* max number of queued frames */
	u16 qcnt;
	struct sk_buff_head queuelist[8];
};

struct aicwf_tx_priv {
	struct aic_sdio_dev *sdiodev;
	int fw_avail_bufcnt;
	/* for cmd tx */
	u8 *cmd_buf;
	uint cmd_len;
	bool cmd_txstate;
	bool cmd_tx_succ;
	struct semaphore cmd_txsema;
	wait_queue_head_t cmd_txdone_wait;
	/* for data tx */
	atomic_t tx_pktcnt;

	struct frame_queue txq;
	/* lock for tx */
	spinlock_t txqlock;
	struct semaphore txctl_sema;
	struct sk_buff *aggr_buf;
	atomic_t aggr_count;
	u8 *head;
	u8 *tail;
};

struct reord_ctrl {
	struct aicwf_rx_priv *rx_priv;
	u8 enable;
	u16 ind_sn;
	u8 wsize_b;
	/* lock for reord_list */
	spinlock_t reord_list_lock;
	struct list_head reord_list;
	struct timer_list reord_timer;
	struct work_struct reord_timer_work;
};

struct reord_ctrl_info {
	u8 mac_addr[6];
	struct reord_ctrl preorder_ctrl[8];
	struct list_head list;
};

struct recv_msdu {
	struct sk_buff *pkt;
	u8 tid;
	u16 seq_num;
	u8 forward;
	u32 is_amsdu;
	u8 *rx_data;
	/* for pending rx reorder list */
	struct list_head reord_pending_list;
	/* for total frame list, when rxframe from busif, dequeue, when submit frame */
	/* to net, enqueue */
	struct list_head rxframe_list;
	struct reord_ctrl *preorder_ctrl;
};

struct aicwf_rx_priv {
	struct aic_sdio_dev *sdiodev;
	void *aicwf_vif;
	atomic_t rx_cnt;
	u32 data_len;
	/* lock for aicwf_rx */
	spinlock_t rxqlock;
	struct frame_queue rxq;

	/* lock for freeq */
	spinlock_t freeq_lock;
	struct list_head rxframes_freequeue;
	struct list_head stas_reord_list;
	/* Protects station lookup, use and removal; acquired before TID locks. */
	struct mutex stas_reord_mutex;
	struct recv_msdu *recv_frames;
};

void aicwf_tx_deinit(struct aicwf_tx_priv *tx_priv);
void aicwf_rx_deinit(struct aicwf_rx_priv *rx_priv);
struct aicwf_tx_priv *aicwf_tx_init(void *arg);
struct aicwf_rx_priv *aicwf_rx_init(void *arg);
void aicwf_frame_queue_init(struct frame_queue *pq, int num_prio, int max_len);
void aicwf_frame_queue_flush(struct frame_queue *pq);
bool aicwf_frame_enq(struct device *dev, struct frame_queue *q,
		     struct sk_buff *pkt, int prio);
bool aicwf_rxframe_enqueue(struct device *dev, struct frame_queue *q,
			   struct sk_buff *pkt);
bool aicwf_is_framequeue_empty(struct frame_queue *pq);
void aicwf_frame_tx(void *dev, struct sk_buff *skb);
void aicwf_dev_skb_free(struct sk_buff *skb);
struct sk_buff *aicwf_frame_dequeue(struct frame_queue *pq);

#endif /* _AICWF_TXRXIF_H_ */
