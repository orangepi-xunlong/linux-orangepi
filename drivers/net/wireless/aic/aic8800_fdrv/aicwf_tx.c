// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * tx handle
 *
 */

#include <linux/etherdevice.h>
#include <net/sock.h>

#include "aicwf_txrxif.h"
#include "aicwf_config.h"
#include "aicwf_defs.h"
#include "aicwf_msg_tx.h"
#include "aicwf_tx.h"

/*
 * Power Save functions
 */
/**
 * aicwf_set_traffic_status - Inform FW if traffic is available for STA in PS
 *
 * @aicwf_hw: Driver main data
 * @sta: Sta in PS mode
 * @available: whether traffic is buffered for the STA
 * @ps_id: type of PS data requested (@LEGACY_PS_ID or @UAPSD_ID)
 */
void aicwf_set_traffic_status(struct aicwf_hw *aicwf_hw, struct aicwf_sta *sta,
			      bool available, u8 ps_id)
{
	bool uapsd = (ps_id != LEGACY_PS_ID);

	aicwf_send_me_traffic_ind(aicwf_hw, sta->sta_idx, uapsd, available);
}

/**
 * aicwf_ps_bh_enable - Enable/disable PS mode for one STA
 *
 * @aicwf_hw: Driver main data
 * @sta: Sta which enters/leaves PS mode
 * @enable: PS mode status
 *
 * This function will enable/disable PS mode for one STA.
 * When enabling PS mode:
 *  - Stop all STA's txq for AICWF_TXQ_STOP_STA_PS reason
 *  - Count how many buffers are already ready for this STA
 *  - Update TIM if some packet are ready
 *
 * When disabling PS mode:
 *  - Start all STA's txq for AICWF_TXQ_STOP_STA_PS reason
 *  - For BC/MC sta, update all queued SKB to use hw_queue AC_BE
 *  - Update TIM if some packet are ready (otherwise fw will not update TIM
 *    in beacon for this STA)
 *
 * All counter/skb updates are protected from TX path by taking tx_lock
 *
 * NOTE: _bh_ in function name indicates that this function is called
 * from a bottom_half tasklet.
 */
void aicwf_ps_bh_enable(struct aicwf_hw *aicwf_hw, struct aicwf_sta *sta,
			bool enable)
{
	struct aicwf_txq *txq;

	if (enable) {
		spin_lock_bh(&aicwf_hw->tx_lock);
		sta->ps.active = true;
		sta->ps.sp_cnt[LEGACY_PS_ID] = 0;
		sta->ps.sp_cnt[UAPSD_ID] = 0;
		aicwf_txq_sta_stop(sta, AICWF_TXQ_STOP_STA_PS, aicwf_hw);

		if (is_multicast_sta(sta->sta_idx)) {
			txq = aicwf_txq_sta_get(sta, 0, aicwf_hw);
			sta->ps.pkt_ready[LEGACY_PS_ID] = skb_queue_len(&txq->sk_list);
			sta->ps.pkt_ready[UAPSD_ID] = 0;
		} else {
			int i;

			sta->ps.pkt_ready[LEGACY_PS_ID] = 0;
			sta->ps.pkt_ready[UAPSD_ID] = 0;

			for (i = 0, txq = aicwf_txq_sta_get(sta,
							    0, aicwf_hw);
			     i < (is_multicast_sta(sta->sta_idx) ? 1 : NX_NB_TXQ_PER_STA);
			     i++, txq++) {
				sta->ps.pkt_ready[txq->ps_id] += skb_queue_len(&txq->sk_list);
			}
		}

		spin_unlock_bh(&aicwf_hw->tx_lock);
	} else {
		spin_lock_bh(&aicwf_hw->tx_lock);
		sta->ps.active = false;

		if (is_multicast_sta(sta->sta_idx)) {
			txq = aicwf_txq_sta_get(sta, 0, aicwf_hw);
			txq->hwq = &aicwf_hw->hwq[AICWF_HWQ_BE];
			txq->push_limit = 0;
		} else {
			int i;

			for (i = 0, txq = aicwf_txq_sta_get(sta,
							    0, aicwf_hw);
			     i < (is_multicast_sta(sta->sta_idx) ? 1 : NX_NB_TXQ_PER_STA);
			     i++, txq++) {
				txq->push_limit = 0;
			}
		}

		aicwf_txq_sta_start(sta, AICWF_TXQ_STOP_STA_PS, aicwf_hw);
		spin_unlock_bh(&aicwf_hw->tx_lock);
		tasklet_schedule(&aicwf_hw->task);
	}
}

/**
 * aicwf_ps_bh_traffic_req - Handle traffic request for STA in PS mode
 *
 * @aicwf_hw: Driver main data
 * @sta: Sta which enters/leaves PS mode
 * @pkt_req: number of pkt to push
 * @ps_id: type of PS data requested (@LEGACY_PS_ID or @UAPSD_ID)
 *
 * This function will make sure that @pkt_req are pushed to fw
 * whereas the STA is in PS mode.
 * If request is 0, send all traffic
 * If request is greater than available pkt, reduce request
 * Note: request will also be reduce if txq credits are not available
 *
 * All counter updates are protected from TX path by taking tx_lock
 *
 * NOTE: _bh_ in function name indicates that this function is called
 * from the bottom_half tasklet.
 */
void aicwf_ps_bh_traffic_req(struct aicwf_hw *aicwf_hw, struct aicwf_sta *sta,
			     u16 pkt_req, u8 ps_id)
{
	int pkt_ready_all;
	struct aicwf_txq *txq;
	int schedule = 0;

	if (!sta->ps.active) {
		dev_dbg(aicwf_hw->dev, "sta %pM is not in Power Save mode", sta->mac_addr);
		return;
	}
	spin_lock_bh(&aicwf_hw->tx_lock);

	/*
	 * Fw may ask to stop a service period with PS_SP_INTERRUPTED. This only
	 * happens for p2p-go interface if NOA starts during a service period
	 */
	if (pkt_req == PS_SP_INTERRUPTED && ps_id == UAPSD_ID) {
		int tid;

		sta->ps.sp_cnt[ps_id] = 0;
		for (tid = 0, txq = aicwf_txq_sta_get(sta, 0, aicwf_hw);
		     tid < (is_multicast_sta(sta->sta_idx) ? 1 : NX_NB_TXQ_PER_STA);
		     tid++, txq++) {
			txq->push_limit = 0;
		}

		goto done;
	}

	pkt_ready_all = (sta->ps.pkt_ready[ps_id] - sta->ps.sp_cnt[ps_id]);

	/*
	 * Don't start SP until previous one is finished or we don't have
	 * packet ready (which must not happen for U-APSD)
	 */
	if (sta->ps.sp_cnt[ps_id] || pkt_ready_all <= 0)
		goto done;

	/* Adapt request to what is available. */
	if (pkt_req == 0 || pkt_req > pkt_ready_all)
		pkt_req = pkt_ready_all;

	/* Reset the SP counter */
	sta->ps.sp_cnt[ps_id] = 0;
	schedule = 1;

	/* "dispatch" the request between txq */
	if (is_multicast_sta(sta->sta_idx)) {
		txq = aicwf_txq_sta_get(sta, 0, aicwf_hw);
		if (pkt_req > txq->credits)
			pkt_req = txq->credits;
		txq->push_limit = pkt_req;
		sta->ps.sp_cnt[ps_id] = pkt_req;
		aicwf_txq_add_to_hw_list(txq);
	} else {
		int i, tid;

		for (i = 0, tid = nx_tid_prio[0],
		     txq = aicwf_txq_sta_get(sta, tid, aicwf_hw);
		     i < NX_NB_TID_PER_STA;
		     i++, tid = nx_tid_prio[i], txq = aicwf_txq_sta_get(sta, tid, aicwf_hw)) {
			u16 txq_len = skb_queue_len(&txq->sk_list);

			if (txq->ps_id != ps_id)
				continue;

			if (txq_len > txq->credits)
				txq_len = txq->credits;

			if (txq_len == 0)
				continue;

			if (txq_len < pkt_req) {
				/*
				 * Not enough pkt queued in this txq, add this
				 * txq to hwq list and process next txq
				 */
				pkt_req -= txq_len;
				txq->push_limit = txq_len;
				sta->ps.sp_cnt[ps_id] += txq_len;
				aicwf_txq_add_to_hw_list(txq);
			} else {
				/*
				 * Enough pkt in this txq to comlete the request
				 * add this txq to hwq list and stop processing txq
				 */
				txq->push_limit = pkt_req;
				sta->ps.sp_cnt[ps_id] += pkt_req;
				aicwf_txq_add_to_hw_list(txq);
				break;
			}
		}
	}

done:
	spin_unlock_bh(&aicwf_hw->tx_lock);
	if (schedule)
		tasklet_schedule(&aicwf_hw->task);
}

/*
 * TX functions
 */
#define PRIO_STA_NULL 0xAA

static const int aicwf_down_hwq2tid[3] = {
	[AICWF_HWQ_BK] = 2,
	[AICWF_HWQ_BE] = 3,
	[AICWF_HWQ_VI] = 5,
};

static void aicwf_downgrade_ac(struct aicwf_sta *sta, struct sk_buff *skb)
{
	s8 ac = aicwf_tid2hwq[skb->priority];

	if (WARN(ac > AICWF_HWQ_VO, "Unexepcted ac %d for skb before downgrade", ac))
		ac = AICWF_HWQ_VO;

	while (sta->acm & BIT(ac)) {
		if (ac == AICWF_HWQ_BK) {
			skb->priority = 1;
			return;
		}
		ac--;
		skb->priority = aicwf_down_hwq2tid[ac];
	}
}

u16 aicwf_select_txq(struct aicwf_vif *aicwf_vif, struct sk_buff *skb)
{
	struct aicwf_hw *aicwf_hw = aicwf_vif->aicwf_hw;
	struct wireless_dev *wdev = &aicwf_vif->wdev;
	struct aicwf_sta *sta = NULL;
	struct aicwf_txq *txq;
	u16 netdev_queue;

	switch (wdev->iftype) {
	case NL80211_IFTYPE_STATION:
		sta = aicwf_vif->sta.ap;
		break;
	default:
		break;
	}

	if (sta && sta->qos) {
		/* Use the data classifier to determine the 802.1d priority. */
		skb->priority = cfg80211_classify8021d(skb, NULL) &
				IEEE80211_QOS_CTL_TAG1D_MASK;
		if (sta->acm)
			aicwf_downgrade_ac(sta, skb);

		txq = aicwf_txq_sta_get(sta, skb->priority, aicwf_hw);
		netdev_queue = txq->ndev_idx;
	} else if (sta) {
		skb->priority = 0xFF;
		txq = aicwf_txq_sta_get(sta, 0, aicwf_hw);
		netdev_queue = txq->ndev_idx;
	} else {
		/*
		 * Select an active fallback queue so xmit can drop packets for an
		 * interface without an associated station.
		 */
		skb->priority = PRIO_STA_NULL;
		netdev_queue = NX_BCMC_TXQ_NDEV_IDX;
	}

	WARN_ON_ONCE(netdev_queue >= NX_NB_NDEV_TXQ);

	return netdev_queue;
}

/**
 * aicwf_set_more_data_flag - Update MORE_DATA flag in tx sw desc
 *
 * @aicwf_hw: Driver main data
 * @sw_txhdr: Header for pkt to be pushed
 *
 * If STA is in PS mode
 *  - Set EOSP in case the packet is the last of the UAPSD service period
 *  - Set MORE_DATA flag if more pkt are ready for this sta
 *  - Update TIM if this is the last pkt buffered for this sta
 *
 * note: tx_lock already taken.
 */
static void aicwf_set_more_data_flag(struct aicwf_hw *aicwf_hw,
				     struct aicwf_sw_txhdr *sw_txhdr)
{
	struct aicwf_sta *sta = sw_txhdr->aicwf_sta;
	struct aicwf_txq *txq = sw_txhdr->txq;

	if (unlikely(sta->ps.active)) {
		sta->ps.pkt_ready[txq->ps_id]--;
		sta->ps.sp_cnt[txq->ps_id]--;

		if (txq->ps_id == UAPSD_ID &&
		    !sta->ps.sp_cnt[txq->ps_id]) {
			sw_txhdr->desc.host.flags |= TXU_CNTRL_EOSP;
		}

		if (sta->ps.pkt_ready[txq->ps_id])
			sw_txhdr->desc.host.flags |= TXU_CNTRL_MORE_DATA;
		else
			aicwf_set_traffic_status(aicwf_hw, sta, false, txq->ps_id);
	}
}

/**
 * aicwf_get_tx_priv - Get STA and tid for one skb
 *
 * @aicwf_vif: vif ptr
 * @skb: skb
 * @tid: pointer updated with the tid to use for this skb
 *
 * Return: pointer on the destination STA (may be NULL)
 *
 * skb has already been parsed in aicwf_select_queue function
 * simply re-read information form skb.
 */
static struct aicwf_sta *aicwf_get_tx_priv(struct aicwf_vif *aicwf_vif,
					   struct sk_buff *skb, u8 *tid)
{
	struct aicwf_hw *aicwf_hw = aicwf_vif->aicwf_hw;
	struct aicwf_sta *sta;
	int sta_idx;

	*tid = skb->priority;
	if (unlikely(skb->priority == PRIO_STA_NULL))
		return NULL;

	int ndev_idx = skb_get_queue_mapping(skb);

	if (ndev_idx == NX_BCMC_TXQ_NDEV_IDX)
		sta_idx = NX_REMOTE_STA_MAX + master_vif_idx(aicwf_vif);
	else
		sta_idx = ndev_idx / NX_NB_TID_PER_STA;
	sta = &aicwf_hw->sta_table[sta_idx];

	return sta;
}

/**
 *  aicwf_tx_push - Push one packet to fw
 *
 * @aicwf_hw: Driver main data
 * @txhdr: tx desc of the buffer to push
 * @flags: push flags (see @aicwf_push_flags)
 *
 * Push one packet to fw. Sw desc of the packet has already been updated.
 * Only MORE_DATA flag will be set if needed.
 */
void aicwf_tx_push(struct aicwf_hw *aicwf_hw, struct aicwf_txhdr *txhdr, int flags)
{
	struct aicwf_sw_txhdr *sw_txhdr = txhdr->sw_hdr;
	struct sk_buff *skb = sw_txhdr->skb;
	struct aicwf_txq *txq = sw_txhdr->txq;
	u16 hw_queue = txq->hwq->id;

	lockdep_assert_held(&aicwf_hw->tx_lock);

	/* RETRY flag is not always set so retest here */
	if (txq->nb_retry) {
		flags |= AICWF_PUSH_RETRY;
		txq->nb_retry--;
		if (txq->nb_retry == 0) {
			WARN(skb != txq->last_retry_skb,
			     "last retry buffer is not the expected one");
			txq->last_retry_skb = NULL;
		}
	} else if (!(flags & AICWF_PUSH_RETRY)) {
		txq->pkt_sent++;
	}

	/*
	 * Wait here to update hw_queue, as for multicast STA hwq may change
	 * between queue and push (because of PS)
	 */
	sw_txhdr->hw_queue = hw_queue;

	sw_txhdr->desc.host.ac = hw_queue; /* use ac field for hw_txq */

	if (sw_txhdr->aicwf_sta)
		aicwf_set_more_data_flag(aicwf_hw, sw_txhdr);

	txq->pkt_pushed[0]++;

	if (txq->push_limit)
		txq->push_limit--;

	if (((sw_txhdr->desc.host.flags & TXU_CNTRL_MGMT) &&
	     (*(skb->data + sw_txhdr->headroom) == 0xd0 ||
	      *(skb->data + sw_txhdr->headroom) == 0x10 ||
	      *(skb->data + sw_txhdr->headroom) == 0x30)) ||
		    sw_txhdr->desc.host.ethertype == cpu_to_be16(ETH_P_PAE) ||
		    sw_txhdr->desc.host.ethertype == cpu_to_be16(0x88b4)) {
		sw_txhdr->need_cfm = 1;
		sw_txhdr->desc.host.hostid =
			(BIT(31) | aicwf_hw->sdio_env.txdesc_free_idx[0]);
		aicwf_sdio_host_txdesc_push(&aicwf_hw->sdio_env, 0, (long)skb);
		dev_dbg(aicwf_hw->dev, "need cfm ethertype:%8x,user_idx=%d, skb=%p\n",
			sw_txhdr->desc.host.ethertype,
			aicwf_hw->sdio_env.txdesc_free_idx[0], skb);
	} else {
		sw_txhdr->need_cfm = 0;
		sw_txhdr->desc.host.hostid = 0;

		sw_txhdr->aicwf_vif->net_stats.tx_packets++;
		sw_txhdr->aicwf_vif->net_stats.tx_bytes += sw_txhdr->frame_len;
		aicwf_hw->stats.last_tx = jiffies;
	}
	aicwf_frame_tx((void *)(aicwf_hw->sdiodev), skb);
	aicwf_hw->stats.cfm_balance[hw_queue]++;
}

/**
 * aicwf_tx_retry - Push an AMPDU pkt that need to be retried
 *
 * @aicwf_hw: Driver main data
 * @skb: pkt to re-push
 * @txhdr: tx desc of the pkt to re-push
 * @sw_retry: Indicates if fw decide to retry this buffer
 *            (i.e. it has never been transmitted over the air)
 *
 * Called when a packet needs to be repushed to the firmware.
 * First update sw descriptor and then queue it in the retry list.
 */
static void aicwf_tx_retry(struct aicwf_hw *aicwf_hw, struct sk_buff *skb,
			   struct aicwf_txhdr *txhdr, bool sw_retry)
{
	struct aicwf_sw_txhdr *sw_txhdr = txhdr->sw_hdr;
	struct tx_cfm_tag *cfm = &txhdr->hw_hdr.cfm;
	struct aicwf_txq *txq = sw_txhdr->txq;

	if (!sw_retry) {
		/* update sw desc */
		sw_txhdr->desc.host.flags |= TXU_CNTRL_RETRY;
	}

	/* MORE_DATA will be re-set if needed when pkt will be repushed */
	sw_txhdr->desc.host.flags &= ~TXU_CNTRL_MORE_DATA;

	cfm->status.value = 0;

	txq->credits++;
	if (txq->credits > 0)
		aicwf_txq_start(txq, AICWF_TXQ_STOP_FULL);

	/* Queue the buffer */
	aicwf_txq_queue_skb(skb, txq, aicwf_hw, true);
}

/*
 * netdev_tx_t (*ndo_start_xmit)(struct sk_buff *skb,
 *                               struct net_device *dev);
 *	Called when a packet needs to be transmitted.
 *	Must return NETDEV_TX_OK , NETDEV_TX_BUSY.
 *        (can also return NETDEV_TX_LOCKED if NETIF_F_LLTX)
 *
 *  - Initialize the descriptor for this pkt (stored in skb before data)
 *  - Push the pkt in the corresponding Txq
 *  - If possible (i.e. credit available and not in PS) the pkt is pushed
 *    to fw
 */
netdev_tx_t aicwf_start_xmit(struct sk_buff *skb, struct net_device *dev)
{
	struct aicwf_vif *aicwf_vif = netdev_priv(dev);
	struct aicwf_hw *aicwf_hw = aicwf_vif->aicwf_hw;
	struct aicwf_txhdr *txhdr;
	struct aicwf_sw_txhdr *sw_txhdr;
	struct txdesc_api *desc;
	struct aicwf_sta *sta;
	struct aicwf_txq *txq;
	int headroom;
	int max_headroom;
	int hdr_pads;

	u16 frame_len;
	u8 tid;

	struct ethhdr eth_t;

	if (unlikely(READ_ONCE(aicwf_hw->regdom_failed)))
		goto free;

	sk_pacing_shift_update(skb->sk, aicwf_hw->tcp_pacing_shift);
	max_headroom = sizeof(struct aicwf_txhdr);

	/* check whether the current skb can be used */
	if (skb_shared(skb) || (skb_headroom(skb) < max_headroom) ||
	    (skb_cloned(skb) && (dev->priv_flags & IFF_BRIDGE_PORT))) {
		struct sk_buff *newskb =
			skb_copy_expand(skb, max_headroom, 0, GFP_ATOMIC);
		if (unlikely(!newskb))
			goto free;

		dev_kfree_skb_any(skb);

		skb = newskb;
	}

	memcpy(&eth_t, skb->data, sizeof(struct ethhdr));

	/* Get the STA id and TID information */
	sta = aicwf_get_tx_priv(aicwf_vif, skb, &tid);
	if (!sta)
		goto free;

	txq = aicwf_txq_sta_get(sta, tid, aicwf_hw);
	if (txq->idx == TXQ_INACTIVE)
		goto free;

	/* Remove the Ethernet header before reserving the driver TX header. */
	skb_pull(skb, 14);
	hdr_pads = AICWF_SWTXHDR_ALIGN_PADS((long)skb->data);
	headroom = sizeof(struct aicwf_txhdr) + hdr_pads;

	skb_push(skb, headroom);

	txhdr = (struct aicwf_txhdr *)skb->data;
	sw_txhdr = kmem_cache_alloc(aicwf_hw->sw_txhdr_cache, GFP_ATOMIC);
	if (unlikely(!sw_txhdr))
		goto free;
	txhdr->sw_hdr = sw_txhdr;
	desc = &sw_txhdr->desc;

	frame_len = (u16)skb->len - headroom;

	sw_txhdr->txq = txq;
	sw_txhdr->frame_len = frame_len;
	sw_txhdr->aicwf_sta = sta;
	sw_txhdr->aicwf_vif = aicwf_vif;
	sw_txhdr->skb = skb;
	sw_txhdr->headroom = headroom;

	/* Fill-in the descriptor */
	memcpy(&desc->host.eth_dest_addr, eth_t.h_dest, ETH_ALEN);
	memcpy(&desc->host.eth_src_addr, eth_t.h_source, ETH_ALEN);
	desc->host.ethertype = eth_t.h_proto;
	desc->host.staid = sta->sta_idx;
	desc->host.tid = tid;
	desc->host.vif_idx = aicwf_vif->vif_index;

	if (aicwf_vif->use_4addr && sta->sta_idx < NX_REMOTE_STA_MAX)
		desc->host.flags = TXU_CNTRL_USE_4ADDR;
	else
		desc->host.flags = 0;

	desc->host.packet_len = frame_len;

	txhdr->hw_hdr.cfm.status.value = 0;

	spin_lock_bh(&aicwf_hw->tx_lock);
	if (aicwf_txq_queue_skb(skb, txq, aicwf_hw, false))
		aicwf_hwq_process(aicwf_hw, txq->hwq);
	spin_unlock_bh(&aicwf_hw->tx_lock);

	return NETDEV_TX_OK;

free:
	dev_kfree_skb_any(skb);

	return NETDEV_TX_OK;
}

/**
 * aicwf_start_mgmt_xmit - Transmit a management frame
 *
 * @vif: Vif that send the frame
 * @sta: Destination of the frame. May be NULL if the destiantion is unknown
 *       to the AP.
 * @params: Mgmt frame parameters
 * @offchan: Indicate whether the frame must be send via the offchan TXQ.
 *           (is is redundant with params->offchan ?)
 * @cookie: identifies the frame with upper layers
 *
 * Return: 0 on success, or a negative error code.
 */

int aicwf_start_mgmt_xmit(struct aicwf_vif *vif, struct aicwf_sta *sta,
			  struct cfg80211_mgmt_tx_params *params, bool offchan,
			  u64 cookie)
{
	struct aicwf_hw *aicwf_hw = vif->aicwf_hw;
	struct aicwf_txhdr *txhdr;
	struct aicwf_sw_txhdr *sw_txhdr;
	struct txdesc_api *desc;
	struct sk_buff *skb;
	u16 frame_len, headroom;
	u8 *data;
	struct aicwf_txq *txq;
	bool robust;
	const u8 *buf = params->buf;
	size_t len = params->len;
	bool no_cck = params->no_cck;

	if (READ_ONCE(aicwf_hw->regdom_failed))
		return -EIO;

	dev_dbg(aicwf_hw->dev, "mgmt xmit %x %x ", buf[0], buf[1]);

	headroom = sizeof(struct aicwf_txhdr);
	frame_len = len;

	/* Set TID and Queues indexes */
	if (sta) {
		txq = aicwf_txq_sta_get(sta, 8, aicwf_hw);
	} else {
		if (offchan)
			txq = &aicwf_hw->txq[NX_OFF_CHAN_TXQ_IDX];
		else
			txq = aicwf_txq_vif_get(vif, NX_UNK_TXQ_TYPE);
	}

	/* Ensure that TXQ is active */
	if (txq->idx == TXQ_INACTIVE) {
		netdev_dbg(vif->ndev, "txq inactive\n");
		return -EBUSY;
	}

	/*
	 * Create a SK Buff object that will contain the provided data
	 */
	skb = dev_alloc_skb(headroom + frame_len);

	if (!skb)
		return -ENOMEM;

	/*
	 * Move skb->data pointer in order to reserve room for aicwf_txhdr
	 * headroom value will be equal to sizeof(struct aicwf_txhdr)
	 */
	skb_reserve(skb, headroom);

	/*
	 * Extend the buffer data area in order to contain the provided packet
	 * len value (for skb) will be equal to param->len
	 */
	data = skb_put(skb, frame_len);
	/* Copy the provided data */
	memcpy(data, buf, frame_len);

	robust = ieee80211_is_robust_mgmt_frame(skb);

	/*
	 * Go back to the beginning of the allocated data area
	 * skb->data pointer will move backward
	 */
	skb_push(skb, headroom);

	/* Fill the TX Header */
	txhdr = (struct aicwf_txhdr *)skb->data;

	txhdr->hw_hdr.cfm.status.value = 0;

	/* Fill the SW TX Header */
	sw_txhdr = kmem_cache_alloc(aicwf_hw->sw_txhdr_cache, GFP_ATOMIC);
	if (unlikely(!sw_txhdr)) {
		dev_kfree_skb(skb);
		return -ENOMEM;
	}
	txhdr->sw_hdr = sw_txhdr;

	sw_txhdr->txq = txq;
	sw_txhdr->frame_len = frame_len;
	sw_txhdr->cookie = cookie;
	sw_txhdr->aicwf_sta = sta;
	sw_txhdr->aicwf_vif = vif;
	sw_txhdr->skb = skb;
	sw_txhdr->headroom = headroom;

	/* Fill the Descriptor to be provided to the MAC SW */
	desc = &sw_txhdr->desc;

	desc->host.ethertype = 0;
	desc->host.staid = (sta) ? sta->sta_idx : 0xFF;
	desc->host.vif_idx = vif->vif_index;
	desc->host.tid = 0xFF;
	desc->host.flags = TXU_CNTRL_MGMT;
	if (robust)
		desc->host.flags |= TXU_CNTRL_MGMT_ROBUST;

	desc->host.packet_len = frame_len;

	if (no_cck)
		desc->host.flags |= TXU_CNTRL_MGMT_NO_CCK;

	spin_lock_bh(&aicwf_hw->tx_lock);
	if (aicwf_txq_queue_skb(skb, txq, aicwf_hw, false))
		aicwf_hwq_process(aicwf_hw, txq->hwq);
	spin_unlock_bh(&aicwf_hw->tx_lock);

	return 0;
}

/**
 * aicwf_txdatacfm - FW callback for TX confirmation
 * @pthis: Main driver data
 * @host_id: Socket buffer associated with the confirmation
 *
 * Context: Called with the TX lock held.
 * Return: 0 when the confirmation was handled, or a negative error code.
 */
int aicwf_txdatacfm(void *pthis, void *host_id)
{
	struct aicwf_hw *aicwf_hw = (struct aicwf_hw *)pthis;
	struct sk_buff *skb = host_id;
	struct aicwf_txhdr *txhdr;
	union aicwf_hw_txstatus aicwf_txst;
	struct aicwf_sw_txhdr *sw_txhdr;
	struct aicwf_hwq *hwq;
	struct aicwf_txq *txq;
	int headroom;

	txhdr = (struct aicwf_txhdr *)skb->data;
	sw_txhdr = txhdr->sw_hdr;

	/* Read status in the TX control header */
	aicwf_txst = txhdr->hw_hdr.cfm.status;

	/* Check status in the header. If status is null, it means that the buffer
	 * was not transmitted and we have to return immediately
	 */
	if (aicwf_txst.value == 0)
		return -1;

	if (aicwf_hw->sdiodev->bus_if->state == BUS_DOWN_ST) {
		headroom = sw_txhdr->headroom;
		kmem_cache_free(aicwf_hw->sw_txhdr_cache, sw_txhdr);
		skb_pull(skb, headroom);
		consume_skb(skb);
		return 0;
	}

	txq = sw_txhdr->txq;
	/* don't use txq->hwq as it may have changed between push and confirm */
	hwq = &aicwf_hw->hwq[sw_txhdr->hw_queue];
	aicwf_txq_confirm_any(aicwf_hw, txq, hwq);

	/* Update txq and HW queue credits */
	if (sw_txhdr->desc.host.flags & TXU_CNTRL_MGMT) {
		pr_debug("done=%d retry_required=%d sw_retry_required=%d acknowledged=%d\n",
			 aicwf_txst.tx_done, aicwf_txst.retry_required,
			 aicwf_txst.sw_retry_required, aicwf_txst.acknowledged);

		/* Confirm transmission to CFG80211 */
		cfg80211_mgmt_tx_status(&sw_txhdr->aicwf_vif->wdev, sw_txhdr->cookie,
					(skb->data + sw_txhdr->headroom),
					sw_txhdr->frame_len, aicwf_txst.acknowledged,
					GFP_ATOMIC);
	} else if ((txq->idx != TXQ_INACTIVE) &&
			   (aicwf_txst.retry_required || aicwf_txst.sw_retry_required)) {
		bool sw_retry = (aicwf_txst.sw_retry_required) ? true : false;

		/* Reset the status */
		txhdr->hw_hdr.cfm.status.value = 0;

		/* The confirmed packet was part of an AMPDU and not acked
		 * correctly, so reinject it in the TX path to be retried
		 */
		aicwf_tx_retry(aicwf_hw, skb, txhdr, sw_retry);
		return 0;
	}

	/* STA may have disconnect (and txq stopped) when buffers were stored
	 * in fw. In this case do nothing when they're returned
	 */
	if (txq->idx != TXQ_INACTIVE) {
		/* continue service period */
		if (unlikely(txq->push_limit && !aicwf_txq_is_full(txq)))
			aicwf_txq_add_to_hw_list(txq);
	}

	if (txhdr->hw_hdr.cfm.ampdu_size)
		aicwf_hw->stats.ampdus_tx[txhdr->hw_hdr.cfm.ampdu_size - 1]++;

	/* Update statistics */
	sw_txhdr->aicwf_vif->net_stats.tx_packets++;
	sw_txhdr->aicwf_vif->net_stats.tx_bytes += sw_txhdr->frame_len;

	/* Release SKBs */
	headroom = sw_txhdr->headroom;
	kmem_cache_free(aicwf_hw->sw_txhdr_cache, sw_txhdr);
	skb_pull(skb, headroom);
	consume_skb(skb);

	return 0;
}

/**
 * aicwf_txq_credit_update - Update credit for one txq
 *
 * @aicwf_hw: Driver main data
 * @sta_idx: STA idx
 * @tid: TID
 * @update: offset to apply in txq credits
 *
 * Called when fw send ME_TX_CREDITS_UPDATE_IND message.
 * Apply @update to txq credits, and stop/start the txq if needed
 */
void aicwf_txq_credit_update(struct aicwf_hw *aicwf_hw, int sta_idx, u8 tid,
			     s8 update)
{
	struct aicwf_sta *sta;
	struct aicwf_txq *txq;

	if (sta_idx < 0 || sta_idx >= ARRAY_SIZE(aicwf_hw->sta_table))
		return;

	spin_lock_bh(&aicwf_hw->tx_lock);

	sta = &aicwf_hw->sta_table[sta_idx];
	if (!sta->valid || sta->sta_idx != sta_idx)
		goto out;
	if (is_multicast_sta(sta_idx) &&
	    sta->vif_idx >= NX_VIRT_DEV_MAX)
		goto out;

	txq = aicwf_txq_sta_get(sta, tid, aicwf_hw);
	if (txq->idx != TXQ_INACTIVE && txq->sta == sta) {
		if (txq->credits <= 0)
			aicwf_txq_stop(txq, AICWF_TXQ_STOP_FULL);
		else
			aicwf_txq_start(txq, AICWF_TXQ_STOP_FULL);
	}

out:
	spin_unlock_bh(&aicwf_hw->tx_lock);
}
