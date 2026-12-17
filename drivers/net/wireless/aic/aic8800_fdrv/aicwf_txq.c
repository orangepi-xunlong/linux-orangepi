// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * tx queue function
 *
 */

#include "aicwf_defs.h"
#include "aicwf_tx.h"

/*
 * Utils functions
 */
const int nx_tid_prio[NX_NB_TID_PER_STA] = {7, 6, 5, 4, 3, 0, 2, 1};

static int aicwf_txq_sta_idx(struct aicwf_sta *sta, u8 tid)
{
	if (is_multicast_sta(sta->sta_idx))
		return NX_FIRST_VIF_TXQ_IDX + sta->vif_idx;

	return (sta->sta_idx * NX_NB_TXQ_PER_STA) + tid;
}

static int aicwf_txq_vif_idx(struct aicwf_vif *vif, u8 type)
{
	return NX_FIRST_VIF_TXQ_IDX + master_vif_idx(vif) +
	       (type * NX_VIRT_DEV_MAX);
}

struct aicwf_txq *aicwf_txq_sta_get(struct aicwf_sta *sta, u8 tid,
				    struct aicwf_hw *aicwf_hw)
{
	if (tid >= NX_NB_TXQ_PER_STA)
		tid = 0;

	return &aicwf_hw->txq[aicwf_txq_sta_idx(sta, tid)];
}

struct aicwf_txq *aicwf_txq_vif_get(struct aicwf_vif *vif, u8 type)
{
	if (type > NX_UNK_TXQ_TYPE)
		type = NX_BCMC_TXQ_TYPE;

	return &vif->aicwf_hw->txq[aicwf_txq_vif_idx(vif, type)];
}

/*
 * Init/Deinit functions
 */
/*
 * aicwf_txq_init - Initialize a TX queue
 *
 * @txq: TX queue to be initialized
 * @idx: TX queue index
 * @status: TX queue initial status
 * @hwq: Associated HW queue
 * @ndev: Net device this queue belongs to
 *        (may be null for non netdev txq)
 *
 * Each queue is initialized with the credit of @NX_TXQ_INITIAL_CREDITS.
 */
static void aicwf_txq_init(struct aicwf_txq *txq, int idx, u8 status,
			   struct aicwf_hwq *hwq, int tid,
			   struct aicwf_sta *sta, struct net_device *ndev)
{
	int i;

	txq->idx = idx;
	txq->status = status;
	txq->credits = NX_TXQ_INITIAL_CREDITS;
	txq->pkt_sent = 0;
	skb_queue_head_init(&txq->sk_list);
	txq->last_retry_skb = NULL;
	txq->nb_retry = 0;
	txq->hwq = hwq;
	txq->sta = sta;
	for (i = 0; i < NX_USER_MAX; i++)
		txq->pkt_pushed[i] = 0;
	txq->push_limit = 0;
	txq->tid = tid;
	txq->ps_id = LEGACY_PS_ID;
	if (idx < NX_FIRST_VIF_TXQ_IDX) {
		int sta_idx = sta->sta_idx;
		int tid = idx - (sta_idx * NX_NB_TXQ_PER_STA);

		if (tid < NX_NB_TID_PER_STA)
			txq->ndev_idx = NX_STA_NDEV_IDX(tid, sta_idx);
		else
			txq->ndev_idx = NDEV_NO_TXQ;
	} else if (idx < NX_FIRST_UNK_TXQ_IDX) {
		txq->ndev_idx = NX_BCMC_TXQ_NDEV_IDX;
	} else {
		txq->ndev_idx = NDEV_NO_TXQ;
	}
	txq->ndev = ndev;
}

/**
 * aicwf_txq_flush - Flush all buffers queued for a TXQ
 *
 * @aicwf_hw: main driver data
 * @txq: txq to flush
 */
void aicwf_txq_flush(struct aicwf_hw *aicwf_hw, struct aicwf_txq *txq)
{
	struct sk_buff *skb;

	while ((skb = skb_dequeue(&txq->sk_list)) != NULL) {
		struct aicwf_sw_txhdr *sw_txhdr =
			((struct aicwf_txhdr *)skb->data)->sw_hdr;

		kmem_cache_free(aicwf_hw->sw_txhdr_cache, sw_txhdr);

		dev_kfree_skb_any(skb);
	}
}

/**
 * aicwf_txq_deinit - De-initialize a TX queue
 *
 * @aicwf_hw: Driver main data
 * @txq: TX queue to be de-initialized
 * Any buffer stuck in a queue will be freed.
 */
static void aicwf_txq_deinit(struct aicwf_hw *aicwf_hw, struct aicwf_txq *txq)
{
	if (txq->idx == TXQ_INACTIVE)
		return;

	spin_lock_bh(&aicwf_hw->tx_lock);
	aicwf_txq_del_from_hw_list(txq);
	txq->idx = TXQ_INACTIVE;
	spin_unlock_bh(&aicwf_hw->tx_lock);

	aicwf_txq_flush(aicwf_hw, txq);
}

/**
 * aicwf_txq_sta_init - Initialize TX queues for a STA
 *
 * @aicwf_hw: Main driver data
 * @aicwf_sta: STA for which tx queues need to be initialized
 * @status: Initial txq status
 *
 * Initialize one TX queue per TID (up to eight) and one management TX
 * queue for a unicast station, or one TX queue for a multicast station.
 */
void aicwf_txq_sta_init(struct aicwf_hw *aicwf_hw, struct aicwf_sta *aicwf_sta,
			u8 status)
{
	struct aicwf_txq *txq;
	int tid, idx;

	struct aicwf_vif *aicwf_vif = aicwf_hw->vif_table[aicwf_sta->vif_idx];

	idx = aicwf_txq_sta_idx(aicwf_sta, 0);

	for (tid = 0, txq = aicwf_txq_sta_get(aicwf_sta, 0, aicwf_hw);
	     tid < (is_multicast_sta(aicwf_sta->sta_idx) ? 1 : NX_NB_TXQ_PER_STA);
	     tid++, txq++) {
		aicwf_txq_init(txq, idx, status, &aicwf_hw->hwq[aicwf_tid2hwq[tid]], tid,
			       aicwf_sta, aicwf_vif->ndev);
		txq->ps_id =
			aicwf_sta->uapsd_tids & BIT(tid) ? UAPSD_ID : LEGACY_PS_ID;
		idx++;
	}
}

/**
 * aicwf_txq_sta_deinit - Deinitialize TX queues for a STA
 *
 * @aicwf_hw: Main driver data
 * @aicwf_sta: STA for which tx queues need to be deinitialized
 */
void aicwf_txq_sta_deinit(struct aicwf_hw *aicwf_hw, struct aicwf_sta *aicwf_sta)
{
	struct aicwf_txq *txq;
	int tid;

	for (tid = 0, txq = aicwf_txq_sta_get(aicwf_sta, 0, aicwf_hw);
	     tid < (is_multicast_sta(aicwf_sta->sta_idx) ? 1 : NX_NB_TXQ_PER_STA);
	     tid++, txq++) {
		aicwf_txq_deinit(aicwf_hw, txq);
	}
}

/**
 * aicwf_txq_unk_vif_init - Initialize TXQ for unknown STA linked to a vif
 *
 * @aicwf_vif: Pointer on VIF
 */
void aicwf_txq_unk_vif_init(struct aicwf_vif *aicwf_vif)
{
	struct aicwf_hw *aicwf_hw = aicwf_vif->aicwf_hw;
	struct aicwf_txq *txq;
	int idx;

	txq = aicwf_txq_vif_get(aicwf_vif, NX_UNK_TXQ_TYPE);
	idx = aicwf_txq_vif_idx(aicwf_vif, NX_UNK_TXQ_TYPE);
	aicwf_txq_init(txq, idx, 0, &aicwf_hw->hwq[AICWF_HWQ_VO], TID_MGT, NULL,
		       aicwf_vif->ndev);
}

/**
 * aicwf_txq_unk_vif_deinit - Deinitialize the unknown-STA TX queue for a VIF
 *
 * @aicwf_vif: VIF that owns the queue
 */
void aicwf_txq_unk_vif_deinit(struct aicwf_vif *aicwf_vif)
{
	struct aicwf_txq *txq;

	txq = aicwf_txq_vif_get(aicwf_vif, NX_UNK_TXQ_TYPE);
	aicwf_txq_deinit(aicwf_vif->aicwf_hw, txq);
}

/**
 * aicwf_txq_offchan_init - Initialize the off-channel TX queue
 *
 * @aicwf_vif: VIF that owns the queue
 *
 * The off-channel queue is active only for the duration of remain-on-channel.
 */
void aicwf_txq_offchan_init(struct aicwf_vif *aicwf_vif)
{
	struct aicwf_hw *aicwf_hw = aicwf_vif->aicwf_hw;
	struct aicwf_txq *txq;

	txq = &aicwf_hw->txq[NX_OFF_CHAN_TXQ_IDX];
	aicwf_txq_init(txq, NX_OFF_CHAN_TXQ_IDX, AICWF_TXQ_STOP_CHAN,
		       &aicwf_hw->hwq[AICWF_HWQ_VO], TID_MGT, NULL, aicwf_vif->ndev);
}

/**
 * aicwf_txq_offchan_deinit - Deinitialize the off-channel TX queue
 *
 * @aicwf_vif: Interface that owns the queue
 *
 * Any buffer remaining in the queue is freed.
 */
void aicwf_txq_offchan_deinit(struct aicwf_vif *aicwf_vif)
{
	struct aicwf_txq *txq;

	txq = &aicwf_vif->aicwf_hw->txq[NX_OFF_CHAN_TXQ_IDX];
	aicwf_txq_deinit(aicwf_vif->aicwf_hw, txq);
}

/*
 * Start/Stop functions
 */
/**
 * aicwf_txq_add_to_hw_list - Add TX queue to a HW queue schedule list.
 *
 * @txq: TX queue to add
 *
 * Add the TX queue if not already present in the HW queue list.
 * To be called with tx_lock hold
 */
void aicwf_txq_add_to_hw_list(struct aicwf_txq *txq)
{
	if (!(txq->status & AICWF_TXQ_IN_HWQ_LIST)) {
		txq->status |= AICWF_TXQ_IN_HWQ_LIST;
		list_add_tail(&txq->sched_list, &txq->hwq->list);
		txq->hwq->need_processing = true;
	}
}

/**
 * aicwf_txq_del_from_hw_list - Delete TX queue from a HW queue schedule list.
 *
 * @txq: TX queue to delete
 *
 * Remove the TX queue from the HW queue list if present.
 * To be called with tx_lock hold
 */
void aicwf_txq_del_from_hw_list(struct aicwf_txq *txq)
{
	if (txq->status & AICWF_TXQ_IN_HWQ_LIST) {
		txq->status &= ~AICWF_TXQ_IN_HWQ_LIST;
		list_del(&txq->sched_list);
	}
}

/**
 * aicwf_txq_skb_ready - Check if skb are available for the txq
 *
 * @txq: Pointer on txq
 * Return: %true if buffers are ready to be pushed, otherwise %false.
 */
static bool aicwf_txq_skb_ready(struct aicwf_txq *txq)
{
	return !skb_queue_empty(&txq->sk_list);
}

/**
 * aicwf_txq_start - Try to Start one TX queue
 *
 * @txq: TX queue to start
 * @reason: reason why the TX queue is started (among AICWF_TXQ_STOP_xxx)
 *
 * Re-start the TX queue for one reason.
 * If after this the txq is no longer stopped and some buffers are ready,
 * the TX queue is also added to HW queue list.
 * To be called with tx_lock hold
 */
void aicwf_txq_start(struct aicwf_txq *txq, u16 reason)
{
	WARN_ON_ONCE(!txq);
	if (txq->idx != TXQ_INACTIVE && (txq->status & reason)) {
		txq->status &= ~reason;
		if (!aicwf_txq_is_stopped(txq) && aicwf_txq_skb_ready(txq))
			aicwf_txq_add_to_hw_list(txq);
	}
}

/**
 * aicwf_txq_stop - Stop one TX queue
 *
 * @txq: TX queue to stop
 * @reason: reason why the TX queue is stopped (among AICWF_TXQ_STOP_xxx)
 *
 * Stop the TX queue. It will remove the TX queue from HW queue list
 * To be called with tx_lock hold
 */
void aicwf_txq_stop(struct aicwf_txq *txq, u16 reason)
{
	WARN_ON_ONCE(!txq);
	if (txq->idx != TXQ_INACTIVE) {
		txq->status |= reason;
		aicwf_txq_del_from_hw_list(txq);
	}
}

/**
 * aicwf_txq_sta_start - Start all TX queues linked to a STA
 *
 * @aicwf_sta: STA whose TX queues must be re-started
 * @reason: Stop-reason bits to clear
 * @aicwf_hw: Driver main data
 *
 * Restart all the TX queues of the STA for the specified reason:
 * - AICWF_TXQ_STOP_STA_PS: the STA is no longer in power save mode
 * - AICWF_TXQ_STOP_VIF_PS: the VIF is in power save mode (p2p absence)
 * - AICWF_TXQ_STOP_CHAN: the STA's VIF is now on the current active channel
 *
 * A queue with a ready buffer and no other stop reason is added to its hardware
 * queue list.
 *
 * Context: Called with the TX lock held.
 */
void aicwf_txq_sta_start(struct aicwf_sta *aicwf_sta, u16 reason
						,
						struct aicwf_hw *aicwf_hw
)
{
	struct aicwf_txq *txq;
	int tid;

	for (tid = 0, txq = aicwf_txq_sta_get(aicwf_sta, 0, aicwf_hw);
	     tid < (is_multicast_sta(aicwf_sta->sta_idx) ? 1 : NX_NB_TXQ_PER_STA);
	     tid++, txq++) {
		aicwf_txq_start(txq, reason);
	}
}

/**
 * aicwf_txq_sta_stop - Stop all TX queues linked to a STA
 *
 * @aicwf_sta: STA whose TX queues must be stopped
 * @reason: Stop-reason bits to set
 * @aicwf_hw: Driver main data
 *
 * Stop all the TX queues of the STA for the specified reason:
 * - AICWF_TXQ_STOP_STA_PS: the STA is in power save mode
 * - AICWF_TXQ_STOP_VIF_PS: the VIF is in power save mode (p2p absence)
 * - AICWF_TXQ_STOP_CHAN: the STA's VIF is not on the current active channel
 *
 * Affected queues are removed from their hardware queue lists.
 *
 * Context: Called with the TX lock held.
 */
void aicwf_txq_sta_stop(struct aicwf_sta *aicwf_sta, u16 reason
					   ,
					   struct aicwf_hw *aicwf_hw
)
{
	struct aicwf_txq *txq;
	int tid;

	if (!aicwf_sta)
		return;

	for (tid = 0, txq = aicwf_txq_sta_get(aicwf_sta, 0, aicwf_hw);
	     tid < (is_multicast_sta(aicwf_sta->sta_idx) ? 1 : NX_NB_TXQ_PER_STA);
	     tid++, txq++) {
		aicwf_txq_stop(txq, reason);
	}
}

static void aicwf_txq_vif_apply_sta(struct aicwf_hw *aicwf_hw,
				    struct aicwf_vif *aicwf_vif,
				    void (*f)(struct aicwf_sta *, u16,
					      struct aicwf_hw *),
				    u16 reason)
{
	switch (AICWF_VIF_TYPE(aicwf_vif)) {
	case NL80211_IFTYPE_STATION: {
		if (!WARN_ON(!aicwf_vif->sta.ap))
			f(aicwf_vif->sta.ap, reason, aicwf_hw);
		break;
	}
	default:
		break;
	}
}

/**
 * aicwf_txq_vif_start - Start the TX queues associated with a VIF
 *
 * @aicwf_vif: VIF whose queues should be started
 * @reason: Stop-reason bits to clear
 * @aicwf_hw: Driver main data
 *
 * Iterate over all STAs associated with the VIF and restart their queues for
 * @reason. This function takes the TX lock.
 */
void aicwf_txq_vif_start(struct aicwf_vif *aicwf_vif, u16 reason,
			 struct aicwf_hw *aicwf_hw)
{
	struct aicwf_txq *txq;

	spin_lock_bh(&aicwf_hw->tx_lock);

	aicwf_txq_vif_apply_sta(aicwf_hw, aicwf_vif, aicwf_txq_sta_start,
				reason);

	txq = aicwf_txq_vif_get(aicwf_vif, NX_BCMC_TXQ_TYPE);
	aicwf_txq_start(txq, reason);
	txq = aicwf_txq_vif_get(aicwf_vif, NX_UNK_TXQ_TYPE);
	aicwf_txq_start(txq, reason);

	spin_unlock_bh(&aicwf_hw->tx_lock);
}

/**
 * aicwf_txq_vif_stop - Stop the TX queues associated with a VIF
 *
 * @aicwf_vif: VIF whose queues should be stopped
 * @reason: Stop-reason bits to set
 * @aicwf_hw: Driver main data
 *
 * Iterate over all STAs associated with the VIF and stop their queues for
 * @reason. This function takes the TX lock.
 */
void aicwf_txq_vif_stop(struct aicwf_vif *aicwf_vif, u16 reason,
			struct aicwf_hw *aicwf_hw)
{
	struct aicwf_txq *txq;

	spin_lock_bh(&aicwf_hw->tx_lock);

	aicwf_txq_vif_apply_sta(aicwf_hw, aicwf_vif, aicwf_txq_sta_stop, reason);

	txq = aicwf_txq_vif_get(aicwf_vif, NX_BCMC_TXQ_TYPE);
	aicwf_txq_stop(txq, reason);
	txq = aicwf_txq_vif_get(aicwf_vif, NX_UNK_TXQ_TYPE);
	aicwf_txq_stop(txq, reason);

	spin_unlock_bh(&aicwf_hw->tx_lock);
}

/**
 * aicwf_txq_offchan_start - Start the TX queue for off-channel frames
 *
 * @aicwf_hw: Driver main data
 */
void aicwf_txq_offchan_start(struct aicwf_hw *aicwf_hw)
{
	struct aicwf_txq *txq;

	txq = &aicwf_hw->txq[NX_OFF_CHAN_TXQ_IDX];
	spin_lock_bh(&aicwf_hw->tx_lock);
	aicwf_txq_start(txq, AICWF_TXQ_STOP_CHAN);
	spin_unlock_bh(&aicwf_hw->tx_lock);
}

/*
 * TXQ queue/schedule functions
 */
/**
 * aicwf_txq_queue_skb - Queue a buffer in a TX queue
 *
 * @skb: Buffer to queue
 * @txq: TX Queue in which the buffer must be added
 * @aicwf_hw: Driver main data
 * @retry: Should it be queued in the retry list
 *
 * Return: Return 1 if txq has been added to hwq list, 0 otherwise
 *
 * Add a buffer in the buffer list of the TX queue
 * and add this TX queue in the HW queue list if the txq is not stopped.
 * If this is a retry packet it is added after the last retry packet or at the
 * beginning if there is no retry packet queued.
 *
 * If the STA is in PS mode and this is the first packet queued for this txq
 * update TIM.
 *
 * To be called with tx_lock hold
 */
int aicwf_txq_queue_skb(struct sk_buff *skb, struct aicwf_txq *txq,
			struct aicwf_hw *aicwf_hw, bool retry)
{
	if (unlikely(txq->sta && txq->sta->ps.active)) {
		txq->sta->ps.pkt_ready[txq->ps_id]++;
		if (txq->sta->ps.pkt_ready[txq->ps_id] == 1)
			aicwf_set_traffic_status(aicwf_hw, txq->sta, true, txq->ps_id);
	}

	if (!retry) {
		/* add buffer in the sk_list */
		skb_queue_tail(&txq->sk_list, skb);
	} else {
		if (txq->last_retry_skb)
			skb_append(txq->last_retry_skb, skb, &txq->sk_list);
		else
			skb_queue_head(&txq->sk_list, skb);

		txq->last_retry_skb = skb;
		txq->nb_retry++;
	}

	/* Flowctrl corresponding netdev queue if needed */

	/* If too many buffer are queued for this TXQ stop netdev queue */
	if (txq->ndev_idx != NDEV_NO_TXQ &&
	    (skb_queue_len(&txq->sk_list) > AICWF_NDEV_FLOW_CTRL_STOP)) {
		txq->status |= AICWF_TXQ_NDEV_FLOW_CTRL;
		netif_stop_subqueue(txq->ndev, txq->ndev_idx);
	}

	/* add it in the hwq list if not stopped and not yet present */
	if (!aicwf_txq_is_stopped(txq)) {
		aicwf_txq_add_to_hw_list(txq);
		return 1;
	}

	return 0;
}

/**
 * aicwf_txq_confirm_any - Process buffer confirmed by fw
 *
 * @aicwf_hw: Driver main data
 * @txq: TX Queue
 * @hwq: HW Queue
 *
 * Process a buffer returned by the fw. It doesn't check buffer status
 * and only does systematic counter update:
 * - hw credit
 * - buffer pushed to fw
 *
 * To be called with tx_lock hold
 */
void aicwf_txq_confirm_any(struct aicwf_hw *aicwf_hw, struct aicwf_txq *txq,
			   struct aicwf_hwq *hwq)
{
	if (txq->pkt_pushed[0])
		txq->pkt_pushed[0]--;

	hwq->need_processing = true;
	aicwf_hw->stats.cfm_balance[hwq->id]--;
}

/*
 * HWQ processing
 */
static s8 aicwf_txq_get_credits(struct aicwf_txq *txq)
{
	s8 cred = txq->credits;
	/*
	 * if destination is in PS mode, push_limit indicates the maximum
	 * number of packet that can be pushed on this txq.
	 */
	if (txq->push_limit && cred > txq->push_limit)
		cred = txq->push_limit;
	return cred;
}

/**
 * skb_queue_extract - Extract buffer from skb list
 *
 * @list: List of skb to extract from
 * @head: List of skb to append to
 * @nb_elt: Number of skb to extract
 *
 * extract the first @nb_elt of @list and append them to @head
 * It is assume that:
 * - @list contains more that @nb_elt
 * - There is no need to take @list nor @head lock to modify them
 */
static void skb_queue_extract(struct sk_buff_head *list,
			      struct sk_buff_head *head, int nb_elt)
{
	int i;
	struct sk_buff *first, *last, *ptr;

	ptr = list->next;
	first = ptr;
	for (i = 0; i < nb_elt; i++)
		ptr = ptr->next;

	last = ptr->prev;

	/* unlink nb_elt in list */
	list->qlen -= nb_elt;
	list->next = ptr;
	ptr->prev = (struct sk_buff *)list;

	/* append nb_elt at end of head */
	head->qlen += nb_elt;
	last->next = (struct sk_buff *)head;
	head->prev->next = first;
	first->prev = head->prev;
	head->prev = last;
}

/**
 * aicwf_txq_get_skb_to_push - Get list of buffer to push for one txq
 *
 * @txq: TXQ to get buffers from
 * @sk_list_push: list to update
 *
 *
 * This function will returned a list of buffer to push for one txq.
 * It takes into account TXQ credits and the power-save push limit.
 * This allow to get a list that can be pushed without having to test for
 * hwq/txq status after each push
 *
 * Return: %true if the TX queue has no ready buffer after this batch,
 * otherwise %false.
 */
static bool aicwf_txq_get_skb_to_push(struct aicwf_txq *txq,
				      struct sk_buff_head *sk_list_push)
{
	int nb_ready = skb_queue_len(&txq->sk_list);
	int credits = aicwf_txq_get_credits(txq);
	bool res = false;

	__skb_queue_head_init(sk_list_push);

	if (credits >= nb_ready) {
		skb_queue_splice_init(&txq->sk_list, sk_list_push);
		res = true;
	} else {
		skb_queue_extract(&txq->sk_list, sk_list_push, credits);

		/*
		 * When processing PS service period (i.e. push_limit != 0), no longer
		 * process this txq if the buffers extracted will complete the SP for
		 * this txq
		 */
		if (txq->push_limit && credits == txq->push_limit)
			res = true;
	}

	return res;
}

/**
 * aicwf_hwq_process - Process one HW queue list
 *
 * @aicwf_hw: Driver main data
 * @hwq: HW queue to process
 *
 * Iterate over all TX queues linked to this hardware queue and push as many
 * buffers as possible. A TX queue on the list has at least one buffer.
 * - If a TX queue has no buffer, remove it and process the next queue.
 * - If a TX queue has no credit or reaches its push limit, remove it and
 *   process the next queue.
 * - If the hardware queue is full, preserve fair ordering for the next call.
 *
 * To be called when HW queue list is modified:
 * - when a buffer is pushed on a TX queue
 * - when new credits are received
 * - when a STA returns from Power Save mode or receives traffic request.
 * - when Channel context change
 *
 * Context: Called with the TX lock held.
 */
void aicwf_hwq_process(struct aicwf_hw *aicwf_hw, struct aicwf_hwq *hwq)
{
	struct aicwf_txq *txq, *next;

	hwq->need_processing = false;

	list_for_each_entry_safe(txq, next, &hwq->list, sched_list) {
		struct aicwf_txhdr *txhdr = NULL;
		struct sk_buff_head sk_list_push;
		struct sk_buff *skb;
		bool txq_empty;

		/* sanity check for debug */
		WARN_ON_ONCE(!(txq->status & AICWF_TXQ_IN_HWQ_LIST));
		if (txq->idx == TXQ_INACTIVE) {
			dev_dbg(aicwf_hw->dev, "txq->idx == TXQ_INACTIVE\n");
			aicwf_txq_del_from_hw_list(txq);
			aicwf_txq_flush(aicwf_hw, txq);
			continue;
		}
		WARN_ON_ONCE(txq->idx == TXQ_INACTIVE);
		WARN_ON_ONCE(txq->credits <= 0);
		WARN_ON_ONCE(!aicwf_txq_skb_ready(txq));

		txq_empty =
			aicwf_txq_get_skb_to_push(txq, &sk_list_push);
		while ((skb = __skb_dequeue(&sk_list_push)) != NULL) {
			txhdr = (struct aicwf_txhdr *)skb->data;
			aicwf_tx_push(aicwf_hw, txhdr, 0);
		}

		if (txq_empty) {
			aicwf_txq_del_from_hw_list(txq);
			txq->pkt_sent = 0;
		} else if (aicwf_txq_is_scheduled(txq)) {
			/* txq not empty,
			 * To avoid starving need to process other txq in the list
			 * For better aggregation, need to send "as many consecutive
			 * pkt as possible" for he same txq
			 * ==> Add counter to trigger txq switch
			 */
			if (txq->pkt_sent > hwq->size) {
				txq->pkt_sent = 0;
				list_rotate_left(&hwq->list);
			}
		}

		/* Unable to complete PS traffic request because of hwq credit */
		if (txq->push_limit && txq->sta) {
			if (txq->ps_id == LEGACY_PS_ID) {
				/* for legacy PS abort SP and wait next ps-poll */
				txq->sta->ps.sp_cnt[txq->ps_id] -= txq->push_limit;
				txq->push_limit = 0;
			}
			/* for u-apsd need to complete the SP to send EOSP frame */
		}
		/* restart netdev queue if number of queued buffer is below threshold */
		if (unlikely(txq->status & AICWF_TXQ_NDEV_FLOW_CTRL) &&
		    skb_queue_len(&txq->sk_list) < AICWF_NDEV_FLOW_CTRL_RESTART) {
			txq->status &= ~AICWF_TXQ_NDEV_FLOW_CTRL;
			netif_wake_subqueue(txq->ndev, txq->ndev_idx);
		}
	}
}

/**
 * aicwf_hwq_process_all - Process all HW queue list
 *
 * @aicwf_hw: Driver main data
 *
 * Loop over all HWQ, and process them if needed
 * To be called with tx_lock hold
 */
void aicwf_hwq_process_all(struct aicwf_hw *aicwf_hw)
{
	int id;

	for (id = ARRAY_SIZE(aicwf_hw->hwq) - 1; id >= 0; id--) {
		if (aicwf_hw->hwq[id].need_processing)
			aicwf_hwq_process(aicwf_hw, &aicwf_hw->hwq[id]);
	}
}

static const int nx_txdesc_cnt[] = {
	NX_TXDESC_CNT0, NX_TXDESC_CNT1, NX_TXDESC_CNT2, NX_TXDESC_CNT3,
};

/**
 * aicwf_hwq_init - Initialize all hwq structures
 *
 * @aicwf_hw: Driver main data
 *
 */
void aicwf_hwq_init(struct aicwf_hw *aicwf_hw)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(aicwf_hw->hwq); i++) {
		struct aicwf_hwq *hwq = &aicwf_hw->hwq[i];

		hwq->id = i;
		hwq->size = nx_txdesc_cnt[i];
		INIT_LIST_HEAD(&hwq->list);
	}
}
