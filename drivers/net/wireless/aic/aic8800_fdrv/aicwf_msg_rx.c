// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * RX function definitions
 *
 */

#include "aicwf_defs.h"
#include "aicwf_tx.h"
#include "aicwf_rx.h"
#include <linux/rtnetlink.h>
#include <linux/vmalloc.h>
#include "aicwf_msg_tx.h"
#include "aicwf_txrxif.h"
#include "aicwf_sdio.h"
#include "aicwf_config.h"
#include "aicwf_msg_rx.h"
#include "aicwf_mod_params.h"
#include <linux/pm.h>

void aicwf_cfg80211_unlink_bss(struct aicwf_hw *aicwf_hw,
			       struct aicwf_vif *aicwf_vif);

static int aicwf_freq_to_idx(struct aicwf_hw *aicwf_hw, int freq)
{
	struct ieee80211_supported_band *sband = NULL;
	int band, ch, idx = 0;

	for (band = NL80211_BAND_2GHZ; band < NUM_NL80211_BANDS; band++) {
		sband = aicwf_hw->wiphy->bands[band];
		if (!sband)
			continue;

		for (ch = 0; ch < sband->n_channels; ch++, idx++) {
			if (sband->channels[ch].center_freq == freq)
				return idx;
		}
	}

	return -ENOENT;
}

/*
 * Messages from MM task
 */
static int aicwf_rx_chan_pre_switch_ind(struct aicwf_hw *aicwf_hw,
					struct aicwf_cmd *cmd,
					struct ipc_e2a_msg *msg)
{
	struct aicwf_vif *aicwf_vif;
	int chan_idx = ((struct mm_channel_pre_switch_ind *)msg->param)->chan_index;

	list_for_each_entry(aicwf_vif, &aicwf_hw->vifs, list) {
		if (aicwf_vif->up && aicwf_vif->ch_index == chan_idx)
			aicwf_txq_vif_stop(aicwf_vif, AICWF_TXQ_STOP_CHAN, aicwf_hw);
	}

	return 0;
}

static int aicwf_rx_chan_switch_ind(struct aicwf_hw *aicwf_hw,
				    struct aicwf_cmd *cmd,
				    struct ipc_e2a_msg *msg)
{
	struct aicwf_vif *aicwf_vif;
	int chan_idx = ((struct mm_channel_switch_ind *)msg->param)->chan_index;
	bool roc = ((struct mm_channel_switch_ind *)msg->param)->roc;
	bool roc_tdls = ((struct mm_channel_switch_ind *)msg->param)->roc_tdls;

	/* TDLS switches must not start normal STA or ROC traffic. */
	if (roc_tdls)
		goto update_chanctx;

	if (!roc) {
		list_for_each_entry(aicwf_vif, &aicwf_hw->vifs, list) {
			if (aicwf_vif->up && aicwf_vif->ch_index == chan_idx)
				aicwf_txq_vif_start(aicwf_vif, AICWF_TXQ_STOP_CHAN, aicwf_hw);
		}
	} else {
		/* Retrieve the allocated RoC element */
		struct aicwf_roc_elem *roc_elem = aicwf_hw->roc_elem;

		if (roc_elem) {
			/* If mgmt_roc is true, remain on channel has been started by
			 * ourself
			 */
			if (!roc_elem->mgmt_roc) {
				/* Inform the host that we have switch on the indicated
				 * off-channel
				 */
				cfg80211_ready_on_channel(roc_elem->wdev,
							  roc_elem->cookie,
							  roc_elem->chan, roc_elem->duration,
							  GFP_ATOMIC);
			}

			/* Keep in mind that we have switched on the channel */
			roc_elem->on_chan = true;
		} else {
			dev_dbg(aicwf_hw->dev, "roc_elem == null\n");
		}
		/* Enable traffic on OFF channel queue */
		aicwf_txq_offchan_start(aicwf_hw);
	}

update_chanctx:
	tasklet_schedule(&aicwf_hw->task);

	aicwf_hw->cur_chanctx = chan_idx;

	return 0;
}

static int aicwf_rx_remain_on_channel_exp_ind(struct aicwf_hw *aicwf_hw,
					      struct aicwf_cmd *cmd,
					      struct ipc_e2a_msg *msg)
{
	/* Retrieve the allocated RoC element */
	struct aicwf_roc_elem *roc_elem = aicwf_hw->roc_elem;
	/* Get VIF on which RoC has been started */
	struct aicwf_vif *aicwf_vif;

	if (!roc_elem)
		return 0;

	aicwf_vif = container_of(roc_elem->wdev, struct aicwf_vif, wdev);

	/* If mgmt_roc is true, remain on channel has been started by ourself */
	/* If RoC has been cancelled before we switched on channel, do not call
	 * cfg80211
	 */
	if (!roc_elem->mgmt_roc && roc_elem->on_chan) {
		/* Inform the host that off-channel period has expired */
		cfg80211_remain_on_channel_expired(roc_elem->wdev,
						   roc_elem->cookie,
						   roc_elem->chan, GFP_ATOMIC);
	}

	/* De-init offchannel TX queue */
	aicwf_txq_offchan_deinit(aicwf_vif);

	/* Free the allocated RoC element */
	kfree(roc_elem);
	aicwf_hw->roc_elem = NULL;

	return 0;
}

static int aicwf_rx_channel_survey_ind(struct aicwf_hw *aicwf_hw,
				       struct aicwf_cmd *cmd,
				       struct ipc_e2a_msg *msg)
{
	struct mm_channel_survey_ind *ind =
		(struct mm_channel_survey_ind *)msg->param;
	struct aicwf_survey_info *aicwf_survey;
	int idx;

	if (msg->param_len < sizeof(*ind))
		return 0;

	idx = aicwf_freq_to_idx(aicwf_hw, ind->freq);
	if (idx < 0 || idx >= ARRAY_SIZE(aicwf_hw->survey))
		return 0;

	aicwf_survey = &aicwf_hw->survey[idx];

	/* Store the received parameters */
	aicwf_survey->chan_time_ms = ind->chan_time_ms;
	aicwf_survey->chan_time_busy_ms = ind->chan_time_busy_ms;
	aicwf_survey->noise_dbm = ind->noise_dbm;
	aicwf_survey->filled = (SURVEY_INFO_TIME | SURVEY_INFO_TIME_BUSY);

	if (ind->noise_dbm != 0)
		aicwf_survey->filled |= SURVEY_INFO_NOISE_DBM;

	return 0;
}

static int aicwf_rx_rssi_status_ind(struct aicwf_hw *aicwf_hw,
				    struct aicwf_cmd *cmd,
				    struct ipc_e2a_msg *msg)
{
	struct mm_rssi_status_ind *ind = (struct mm_rssi_status_ind *)msg->param;
	int vif_idx = ind->vif_index;
	bool rssi_status = ind->rssi_status;

	struct aicwf_vif *vif_entry;

	vif_entry = aicwf_hw->vif_table[vif_idx];
	if (vif_entry) {
		cfg80211_cqm_rssi_notify(vif_entry->ndev,
					 rssi_status ? NL80211_CQM_RSSI_THRESHOLD_EVENT_LOW
					 : NL80211_CQM_RSSI_THRESHOLD_EVENT_HIGH,
					 ind->rssi, GFP_ATOMIC);
	}

	return 0;
}

static int aicwf_rx_pktloss_notify_ind(struct aicwf_hw *aicwf_hw,
				       struct aicwf_cmd *cmd,
				       struct ipc_e2a_msg *msg)
{
	struct mm_pktloss_ind *ind = (struct mm_pktloss_ind *)msg->param;
	struct aicwf_vif *vif_entry;
	int vif_idx = ind->vif_index;

	vif_entry = aicwf_hw->vif_table[vif_idx];
	if (vif_entry) {
		cfg80211_cqm_pktloss_notify(vif_entry->ndev,
					    (const u8 *)ind->mac_addr.array,
					    ind->num_packets, GFP_ATOMIC);
	}

	return 0;
}

static struct sk_buff *arp_80211_to_8023(struct sk_buff *skb, u8 hdrlen)
{
	struct ethhdr *eth;
	size_t payload_len;
	struct sk_buff *new_skb = NULL;
	char *llc;
	u8 da[MAC_ADDR_LEN] = {0};
	u8 sa[MAC_ADDR_LEN] = {0};

	if (skb->len <= hdrlen) {
		pr_err("skb_len err1\n");
		return NULL;
	}

	memcpy(da, &skb->data[4], 6);
	memcpy(sa, &skb->data[16], 6);

	skb_pull(skb, hdrlen);
	llc = skb->data;
	if (llc[0] == 0xAA && llc[1] == 0xAA && llc[2] == 0x03) {
		if (skb->len < 8) {
			pr_err("skb_len err2\n");
			return NULL;
		}
		skb_pull(skb, 8);
	}
	payload_len = skb->len;

	new_skb = __dev_alloc_skb(ETH_HLEN + payload_len, GFP_ATOMIC);
	if (!new_skb)
		return NULL;

	skb_reserve(new_skb, ETH_HLEN);
	skb_put(new_skb, payload_len);
	memcpy(new_skb->data, skb->data, payload_len);

	eth = (struct ethhdr *)skb_push(new_skb, ETH_HLEN);

	memcpy(eth->h_dest, da, ETH_ALEN);
	memcpy(eth->h_source, sa, ETH_ALEN);

	eth->h_proto = htons(ETH_P_ARP);

	new_skb->protocol = eth->h_proto;
	new_skb->dev = skb->dev;

	return new_skb;
}

static int aicwf_arp_announcement_ind(struct aicwf_hw *aicwf_hw,
				      struct aicwf_cmd *cmd,
				      struct ipc_e2a_msg *msg)
{
	struct aicwf_vif *vif;
	struct sk_buff *skb = NULL;
	struct sk_buff *new_skb = NULL;
	struct hw_rxhdr rxhdr;
	int hdrlen = 24;
	struct rxu_arp_announcement_ind *ind = (struct rxu_arp_announcement_ind *)msg->param;

	dev_dbg(aicwf_hw->dev, "vif: %d, length: %d, offset: %d\n",
		ind->vif_index, ind->length, ind->offset);

	vif = aicwf_hw->vif_table[ind->vif_index];
	rxhdr.flags_is_amsdu = false;
	rxhdr.flags_dst_idx = 0xff;

	if (ind->payload[0] & 0x80)
		hdrlen += 2;

	switch ((ind->rx_status >> 2) & 0x7) {
	case AICWF_RX_HD_DECR_CCMP128:
		hdrlen += 8;
		break;
	case AICWF_RX_HD_DECR_TKIP:
		hdrlen += 8;
		break;
	case AICWF_RX_HD_DECR_WEP:
		hdrlen += 4;
		break;
	case AICWF_RX_HD_DECR_WAPI:
		hdrlen += 18;
		break;
	default:
		break;
	}

	skb = __dev_alloc_skb(ind->length, GFP_ATOMIC);
	if (!skb)
		return -1;
	skb_put(skb, ind->length);
	memcpy(skb->data, ind->payload, ind->length);
	skb->dev = vif->ndev;

	new_skb = arp_80211_to_8023(skb, hdrlen);
	if (!new_skb) {
		dev_err(aicwf_hw->dev, "arp_80211_to_8023 fail\n");
		dev_kfree_skb(skb);
		return -1;
	}
	if (!aicwf_rx_data_skb(aicwf_hw, vif, new_skb, &rxhdr)) {
		dev_err(aicwf_hw->dev, "aicwf_rx_data_skb fail\n");
		dev_kfree_skb(new_skb);
		dev_kfree_skb(skb);
		return -1;
	}

	dev_kfree_skb(skb);
	return 0;
}

static int aicwf_rx_csa_finish_ind(struct aicwf_hw *aicwf_hw,
				   struct aicwf_cmd *cmd,
				   struct ipc_e2a_msg *msg)
{
	struct mm_csa_finish_ind *ind = (struct mm_csa_finish_ind *)msg->param;
	struct aicwf_vif *vif;
	bool found = false;

	/* Look for VIF entry */
	list_for_each_entry(vif, &aicwf_hw->vifs, list) {
		if (vif->vif_index == ind->vif_index) {
			found = true;
			break;
		}
	}

	if (found) {
		if (ind->status == 0) {
			aicwf_chanctx_unlink(vif);
			aicwf_chanctx_link(vif, ind->chan_idx, NULL);
			if (aicwf_hw->cur_chanctx == ind->chan_idx)
				aicwf_txq_vif_start(vif, AICWF_TXQ_STOP_CHAN, aicwf_hw);
			else
				aicwf_txq_vif_stop(vif, AICWF_TXQ_STOP_CHAN, aicwf_hw);
		}
	}

	return 0;
}

static int aicwf_rx_csa_traffic_ind(struct aicwf_hw *aicwf_hw,
				    struct aicwf_cmd *cmd,
				    struct ipc_e2a_msg *msg)
{
	struct mm_csa_traffic_ind *ind = (struct mm_csa_traffic_ind *)msg->param;
	struct aicwf_vif *vif;
	bool found = false;

	/* Look for VIF entry */
	list_for_each_entry(vif, &aicwf_hw->vifs, list) {
		if (vif->vif_index == ind->vif_index) {
			found = true;
			break;
		}
	}

	if (found) {
		if (ind->enable)
			aicwf_txq_vif_start(vif, AICWF_TXQ_STOP_CSA, aicwf_hw);
		else
			aicwf_txq_vif_stop(vif, AICWF_TXQ_STOP_CSA, aicwf_hw);
	}

	return 0;
}

static int aicwf_rx_ps_change_ind(struct aicwf_hw *aicwf_hw,
				  struct aicwf_cmd *cmd,
				  struct ipc_e2a_msg *msg)
{
	struct mm_ps_change_ind *ind = (struct mm_ps_change_ind *)msg->param;
	struct aicwf_sta *sta = &aicwf_hw->sta_table[ind->sta_idx];

	if (ind->sta_idx >= (NX_REMOTE_STA_MAX + NX_VIRT_DEV_MAX)) {
		wiphy_err(aicwf_hw->wiphy, "Invalid sta index reported by fw %d\n",
			  ind->sta_idx);
		return 1;
	}

	netdev_dbg(aicwf_hw->vif_table[sta->vif_idx]->ndev,
		   "sta %d, change ps mode to %s\n", sta->sta_idx,
		   ind->ps_state ? "on" : "off");

	if (sta->valid) {
		aicwf_ps_bh_enable(aicwf_hw, sta, ind->ps_state);
	} else {
		if (aicwf_hw->vif_table[sta->vif_idx] &&
		    aicwf_hw->vif_table[sta->vif_idx]->ndev)
			netdev_err(aicwf_hw->vif_table[sta->vif_idx]->ndev,
				   "ignore ps mode change on invalid sta\n");
	}

	return 0;
}

static int aicwf_rx_traffic_req_ind(struct aicwf_hw *aicwf_hw,
				    struct aicwf_cmd *cmd,
				    struct ipc_e2a_msg *msg)
{
	struct mm_traffic_req_ind *ind = (struct mm_traffic_req_ind *)msg->param;
	struct aicwf_sta *sta = &aicwf_hw->sta_table[ind->sta_idx];

	netdev_dbg(aicwf_hw->vif_table[sta->vif_idx]->ndev,
		   "sta %d asked for %d pkt\n", sta->sta_idx, ind->pkt_cnt);

	aicwf_ps_bh_traffic_req(aicwf_hw, sta, ind->pkt_cnt,
				ind->uapsd ? UAPSD_ID : LEGACY_PS_ID);

	return 0;
}

/*
 * Messages from SCANU task
 */

static int aicwf_rx_scanu_start_cfm(struct aicwf_hw *aicwf_hw,
				    struct aicwf_cmd *cmd,
				    struct ipc_e2a_msg *msg)
{
	aicwf_scan_complete(aicwf_hw, NULL, false);

	return 0;
}

static int aicwf_rx_scanu_result_ind(struct aicwf_hw *aicwf_hw,
				     struct aicwf_cmd *cmd,
				     struct ipc_e2a_msg *msg)
{
	struct cfg80211_bss *bss = NULL;
	struct ieee80211_channel *chan;
	struct scanu_result_ind *ind = (struct scanu_result_ind *)msg->param;
	struct ieee80211_mgmt *mgmt = (struct ieee80211_mgmt *)ind->payload;
	u64 tsf;

	chan = ieee80211_get_channel(aicwf_hw->wiphy, ind->center_freq);

	if (chan) {
		struct timespec64 ts;

		ts = ktime_to_timespec64(ktime_get_boottime());
		tsf = (u64)ts.tv_sec * 1000000 + div_u64(ts.tv_nsec, 1000);
		mgmt->u.probe_resp.timestamp = cpu_to_le64(tsf);

		bss =
		cfg80211_inform_bss_frame(aicwf_hw->wiphy, chan,
					  (struct ieee80211_mgmt *)ind->payload,
					  ind->length, ind->rssi * 100, GFP_ATOMIC);
	}
	if (bss)
		cfg80211_put_bss(aicwf_hw->wiphy, bss);
	return 0;
}

/*
 * Messages from ME task
 */
static int aicwf_rx_me_tkip_mic_failure_ind(struct aicwf_hw *aicwf_hw,
					    struct aicwf_cmd *cmd,
					    struct ipc_e2a_msg *msg)
{
	struct me_tkip_mic_failure_ind *ind =
		(struct me_tkip_mic_failure_ind *)msg->param;
	struct aicwf_vif *aicwf_vif = aicwf_hw->vif_table[ind->vif_idx];
	struct net_device *dev = aicwf_vif->ndev;

	cfg80211_michael_mic_failure(dev, (u8 *)&ind->addr,
				     (ind->ga ? NL80211_KEYTYPE_GROUP : NL80211_KEYTYPE_PAIRWISE),
				     ind->keyid, (u8 *)&ind->tsc, GFP_ATOMIC);

	return 0;
}

static int aicwf_rx_me_tx_credits_update_ind(struct aicwf_hw *aicwf_hw,
					     struct aicwf_cmd *cmd,
					     struct ipc_e2a_msg *msg)
{
	struct me_tx_credits_update_ind *ind =
		(struct me_tx_credits_update_ind *)msg->param;

	if (msg->param_len < sizeof(*ind))
		return 0;

	aicwf_txq_credit_update(aicwf_hw, ind->sta_idx, ind->tid, ind->credits);

	return 0;
}

/*
 * Messages from SM task
 */
static int aicwf_rx_sm_connect_ind(struct aicwf_hw *aicwf_hw,
				   struct aicwf_cmd *cmd,
				   struct ipc_e2a_msg *msg)
{
	struct sm_connect_ind *ind = (struct sm_connect_ind *)msg->param;
	struct aicwf_vif *aicwf_vif = aicwf_hw->vif_table[ind->vif_idx];
	struct net_device *dev;
	const u8 *req_ie, *rsp_ie;
	struct ieee80211_channel *chan;
	const u8 *ht_ie = NULL;
	const u8 *vht_ie = NULL;

	if (!aicwf_vif)
		return 0;

	mutex_lock(&aicwf_vif->conn_mutex);
	dev = aicwf_vif->ndev;
	/* Retrieve IE addresses and lengths */
	req_ie = (const u8 *)ind->assoc_ie_buf;
	rsp_ie = req_ie + ind->assoc_req_ie_len;

	/* Fill-in the AP information */
	dev_dbg(aicwf_hw->dev, "ind->status_code:%d\n",
		ind->status_code);

	if (ind->status_code == 0) {
		struct aicwf_sta *sta = &aicwf_hw->sta_table[ind->ap_idx];
		u8 txq_status;
		struct cfg80211_chan_def chandef;

		sta->valid = true;
		sta->sta_idx = ind->ap_idx;
		sta->ch_idx = ind->ch_idx;
		sta->vif_idx = ind->vif_idx;
		sta->vlan_idx = sta->vif_idx;
		sta->qos = ind->qos;
		sta->acm = ind->acm;
		sta->ps.active = false;
		sta->aid = ind->aid;
		sta->band = ind->band;
		sta->width = ind->width;
		sta->center_freq = ind->center_freq;
		sta->center_freq1 = ind->center_freq1;
		sta->center_freq2 = ind->center_freq2;
		aicwf_vif->sta.ap = sta;
		chan = ieee80211_get_channel(aicwf_hw->wiphy, ind->center_freq);
		cfg80211_chandef_create(&chandef, chan, NL80211_CHAN_NO_HT);
		if (!aicwf_hw->mod_params->ht_on)
			chandef.width = NL80211_CHAN_WIDTH_20_NOHT;
		else
			chandef.width = chnl2bw[ind->width];
		chandef.center_freq1 = ind->center_freq1;
		chandef.center_freq2 = ind->center_freq2;
		aicwf_chanctx_link(aicwf_vif, ind->ch_idx, &chandef);
		memcpy(sta->mac_addr, ind->bssid.array, ETH_ALEN);
		if (ind->ch_idx == aicwf_hw->cur_chanctx)
			txq_status = 0;
		else
			txq_status = AICWF_TXQ_STOP_CHAN;
		memcpy(sta->ac_param, ind->ac_param, sizeof(sta->ac_param));
		aicwf_txq_sta_init(aicwf_hw, sta, txq_status);

		if (aicwf_vif->wep_enabled)
			aicwf_vif->wep_auth_err = false;

		ht_ie = cfg80211_find_ie(WLAN_EID_HT_CAPABILITY, rsp_ie,
					 ind->assoc_rsp_ie_len);
		if (ht_ie)
			aicwf_vif->sta.ap->ht = true;
		vht_ie = cfg80211_find_ie(WLAN_EID_VHT_CAPABILITY, rsp_ie,
					  ind->assoc_rsp_ie_len);
		if (vht_ie)
			aicwf_vif->sta.ap->vht = true;
	} else if (ind->status_code == WLAN_STATUS_NOT_SUPPORTED_AUTH_ALG) {
		if (aicwf_vif->wep_enabled) {
			aicwf_vif->wep_auth_err = true;
			dev_dbg(aicwf_hw->dev, "con ind wep_auth_err %d\n",
				aicwf_vif->wep_auth_err);
		}
		aicwf_set_conn_state(&aicwf_vif->drv_conn_state,
				     (int)AICWF_DRV_STATUS_DISCONNECTED);
	} else {
		aicwf_set_conn_state(&aicwf_vif->drv_conn_state,
				     (int)AICWF_DRV_STATUS_DISCONNECTED);
	}

	dev_dbg(aicwf_hw->dev, "ind->roamed:%d ind->status_code:%d aicwf_vif->drv_conn_state:%d\n",
		ind->roamed, ind->status_code,
		(int)atomic_read(&aicwf_vif->drv_conn_state));

	if (ind->status_code == 0 &&
	    (int)atomic_read(&aicwf_vif->drv_conn_state) == AICWF_DRV_STATUS_DISCONNECTING) {
		dev_dbg(aicwf_hw->dev, "the disconnection has been requested, return it\n");
		goto exit;
	}

	if (!ind->roamed) { /* not roaming */
		cfg80211_connect_result(dev, (const u8 *)ind->bssid.array,
					req_ie, ind->assoc_req_ie_len,
					rsp_ie, ind->assoc_rsp_ie_len, ind->status_code,
					GFP_ATOMIC);
		if (ind->status_code == 0) {
			aicwf_set_conn_state(&aicwf_vif->drv_conn_state,
					     (int)AICWF_DRV_STATUS_CONNECTED);
			dev_dbg(aicwf_hw->dev,
				"cfg80211_connect_result pass, aicwf_vif->drv_conn_state:%d\n",
				(int)atomic_read(&aicwf_vif->drv_conn_state));
			aicwf_vif->sta.link_time = jiffies;
		} else {
			aicwf_set_conn_state(&aicwf_vif->drv_conn_state,
					     (int)AICWF_DRV_STATUS_DISCONNECTED);
			aicwf_external_auth_disable(aicwf_vif);
		}
	} else { /* roaming */
		if (ind->status_code != 0) {
			dev_dbg(aicwf_hw->dev, "roaming fail to notify disconnect\n");
			cfg80211_disconnected(dev, 0, NULL, 0, 1, GFP_ATOMIC);
			aicwf_set_conn_state(&aicwf_vif->drv_conn_state,
					     (int)AICWF_DRV_STATUS_DISCONNECTED);
			aicwf_external_auth_disable(aicwf_vif);
		} else {
			struct cfg80211_roam_info info;

			memset(&info, 0, sizeof(info));
			if (aicwf_vif->ch_index < NX_CHAN_CTXT_CNT)
				info.links[0].channel =
					aicwf_hw->chanctx_table[aicwf_vif->ch_index].chan_def.chan;
			info.links[0].bssid = (const u8 *)ind->bssid.array;
			info.req_ie = req_ie;
			info.req_ie_len = ind->assoc_req_ie_len;
			info.resp_ie = rsp_ie;
			info.resp_ie_len = ind->assoc_rsp_ie_len;
			cfg80211_roamed(dev, &info, GFP_ATOMIC);
			aicwf_vif->sta.link_time = jiffies;

			aicwf_set_conn_state(&aicwf_vif->drv_conn_state,
					     (int)AICWF_DRV_STATUS_CONNECTED);
			aicwf_vif->sta.link_time = jiffies;
		}
		aicwf_vif->sta.is_roam = false;
	}

	aicwf_vif->connect_result_reported = true;
	if (ind->status_code == 0) {
		netif_tx_start_all_queues(dev);
		netif_carrier_on(dev);
	}

exit:
	aicwf_vif->sta.is_roam = false;
	mutex_unlock(&aicwf_vif->conn_mutex);
	return 0;
}

void aicwf_cfg80211_unlink_bss(struct aicwf_hw *aicwf_hw,
			       struct aicwf_vif *aicwf_vif)
{
	struct wiphy *wiphy = aicwf_hw->wiphy;
	struct cfg80211_bss *bss = NULL;

	bss = cfg80211_get_bss(wiphy, NULL /*notify_channel */, aicwf_vif->sta.bssid,
			       aicwf_vif->sta.ssid, aicwf_vif->sta.ssid_len,
			       IEEE80211_BSS_TYPE_ESS,
			       IEEE80211_PRIVACY(true)); /* temp set true */
	if (bss) {
		cfg80211_unlink_bss(wiphy, bss);
		dev_dbg(aicwf_hw->dev, "cfg80211_unlink %*pE\n",
			aicwf_vif->sta.ssid_len, aicwf_vif->sta.ssid);
		cfg80211_put_bss(wiphy, bss);
	} else {
		dev_dbg(aicwf_hw->dev, "cfg80211_unlink error %*pE\n",
			aicwf_vif->sta.ssid_len, aicwf_vif->sta.ssid);
	}
}

static int aicwf_rx_sm_disconnect_ind(struct aicwf_hw *aicwf_hw,
				      struct aicwf_cmd *cmd,
				      struct ipc_e2a_msg *msg)
{
	struct sm_disconnect_ind *ind = (struct sm_disconnect_ind *)msg->param;
	struct aicwf_vif *aicwf_vif = aicwf_hw->vif_table[ind->vif_idx];
	struct net_device *dev;
	struct aicwf_sta *ap;
	struct reord_ctrl_info *reord_info, *tmp;
	u8 *macaddr;
	struct aicwf_rx_priv *rx_priv;

	dev_dbg(aicwf_hw->dev, "reason code:%d\n", ind->reason_code);

	if (!aicwf_vif)
		return 0;

	mutex_lock(&aicwf_vif->conn_mutex);
	if ((int)atomic_read(&aicwf_vif->drv_conn_state) ==
		(int)AICWF_DRV_STATUS_DISCONNECTED) {
		dev_dbg(aicwf_hw->dev, "is already disconnected, drop disconnect ind");
		goto unlock;
	}

	ap = aicwf_vif->sta.ap;
	dev = aicwf_vif->ndev;

	if (!aicwf_vif->sta.is_roam)
		aicwf_cfg80211_unlink_bss(aicwf_hw, aicwf_vif);
	else
		dev_dbg(aicwf_hw->dev, "roaming no aicwf_cfg80211_unlink_bss\n");
	/* if vif is not up, aicwf_close has already been called */
	if (aicwf_vif->up) {
		if (!ind->ft_over_ds && !ind->reassoc) {
			cfg80211_disconnected(dev, ind->reason_code, NULL, 0,
					      (ind->reason_code < 1), GFP_ATOMIC);
			aicwf_vif->connect_result_reported = true;
		}
		netif_tx_stop_all_queues(dev);
		netif_carrier_off(dev);
	}

	rx_priv = aicwf_hw->sdiodev->rx_priv;
	if (aicwf_vif->wdev.iftype == NL80211_IFTYPE_STATION) {
		macaddr = (u8 *)aicwf_vif->ndev->dev_addr;
		dev_dbg(aicwf_hw->dev, "deinit:macaddr:%x,%x,%x,%x,%x,%x\n", macaddr[0], macaddr[1],
			macaddr[2], macaddr[3], macaddr[4], macaddr[5]);

		mutex_lock(&rx_priv->stas_reord_mutex);
		list_for_each_entry_safe(reord_info, tmp, &rx_priv->stas_reord_list,
					 list) {
			macaddr = (u8 *)aicwf_vif->ndev->dev_addr;
			dev_dbg(aicwf_hw->dev, "reord_mac:%x,%x,%x,%x,%x,%x\n",
				reord_info->mac_addr[0], reord_info->mac_addr[1],
				reord_info->mac_addr[2], reord_info->mac_addr[3],
				reord_info->mac_addr[4], reord_info->mac_addr[5]);
			if (!memcmp(reord_info->mac_addr, macaddr, 6)) {
				reord_deinit_sta(rx_priv, reord_info);
				break;
			}
		}
		mutex_unlock(&rx_priv->stas_reord_mutex);
	}

	if (ap) {
		aicwf_txq_sta_deinit(aicwf_hw, ap);
		ap->valid = false;
		aicwf_vif->sta.ap = NULL;
	}
	aicwf_external_auth_disable(aicwf_vif);
	aicwf_chanctx_unlink(aicwf_vif);

	if (!aicwf_vif->sta.is_roam || (!ind->ft_over_ds && !ind->reassoc)) {
		aicwf_vif->sta.is_roam = false;
		aicwf_set_conn_state(&aicwf_vif->drv_conn_state,
				     AICWF_DRV_STATUS_DISCONNECTED);
	}

unlock:
	mutex_unlock(&aicwf_vif->conn_mutex);
	return 0;
}

static int aicwf_rx_sm_external_auth_required_ind(struct aicwf_hw *aicwf_hw,
						  struct aicwf_cmd *cmd,
						  struct ipc_e2a_msg *msg)
{
	struct sm_external_auth_required_ind *ind =
		(struct sm_external_auth_required_ind *)msg->param;
	struct aicwf_vif *aicwf_vif = aicwf_hw->vif_table[ind->vif_idx];
	struct net_device *dev = aicwf_vif->ndev;
	struct cfg80211_external_auth_params params;
	int ret = 0;
	struct wireless_dev *wdev = dev->ieee80211_ptr;
	int retry_counter = 10;

	params.action = NL80211_EXTERNAL_AUTH_START;
	memcpy(params.bssid, ind->bssid.array, ETH_ALEN);
	params.ssid.ssid_len = ind->ssid.length;
	memcpy(params.ssid.ssid, ind->ssid.array,
	       min_t(size_t, ind->ssid.length, sizeof(params.ssid.ssid)));
	params.key_mgmt_suite = ind->akm;

	while (wdev->conn_owner_nlportid == 0) {
		dev_dbg(aicwf_hw->dev, "conn_owner_nlportid is 0, sleep 100ms\n");
		msleep(100);
		retry_counter--;
		if (retry_counter == 0)
			break;
	}
	dev_dbg(aicwf_hw->dev, "wdev->conn_owner_nlportid:%d\n",
		(int)wdev->conn_owner_nlportid);
	mutex_lock(&aicwf_vif->conn_mutex);
	ret = cfg80211_external_auth_request(dev, &params, GFP_ATOMIC);
	if (ind->vif_idx > NX_VIRT_DEV_MAX || !aicwf_vif->up ||
	    AICWF_VIF_TYPE(aicwf_vif) != NL80211_IFTYPE_STATION ||
	    ret) {
		wiphy_err(aicwf_hw->wiphy,
			  "Failed to start external auth on vif %d, aicwf_vif->up %d, iftype:%d, ret %d",
			  ind->vif_idx, aicwf_vif->up, AICWF_VIF_TYPE(aicwf_vif), ret);
		mutex_unlock(&aicwf_vif->conn_mutex);
		aicwf_send_sm_external_auth_required_rsp(aicwf_hw, aicwf_vif,
							 WLAN_STATUS_UNSPECIFIED_FAILURE);
		return 0;
	}

	aicwf_external_auth_enable(aicwf_vif);
	mutex_unlock(&aicwf_vif->conn_mutex);
	return 0;
}

/*
 * Messages from DEBUG task
 */
static int aicwf_rx_dbg_error_ind(struct aicwf_hw *aicwf_hw,
				  struct aicwf_cmd *cmd,
				  struct ipc_e2a_msg *msg)
{
	return 0;
}

static const msg_cb_fct mm_hdlrs[MSG_I(MM_MAX)] = {
	[MSG_I(MM_CHANNEL_SWITCH_IND)] = aicwf_rx_chan_switch_ind,
	[MSG_I(MM_CHANNEL_PRE_SWITCH_IND)] = aicwf_rx_chan_pre_switch_ind,
	[MSG_I(MM_REMAIN_ON_CHANNEL_EXP_IND)] = aicwf_rx_remain_on_channel_exp_ind,
	[MSG_I(MM_PS_CHANGE_IND)] = aicwf_rx_ps_change_ind,
	[MSG_I(MM_TRAFFIC_REQ_IND)] = aicwf_rx_traffic_req_ind,
	[MSG_I(MM_CSA_FINISH_IND)] = aicwf_rx_csa_finish_ind,
	[MSG_I(MM_CSA_TRAFFIC_IND)] = aicwf_rx_csa_traffic_ind,
	[MSG_I(MM_CHANNEL_SURVEY_IND)] = aicwf_rx_channel_survey_ind,
	[MSG_I(MM_RSSI_STATUS_IND)] = aicwf_rx_rssi_status_ind,
	[MSG_I(MM_PKTLOSS_IND)] = aicwf_rx_pktloss_notify_ind,
	[MSG_I(MM_ARP_ANNOUNCEMENT_IND)] = aicwf_arp_announcement_ind,
};

static const msg_cb_fct scan_hdlrs[MSG_I(SCANU_MAX)] = {
	[MSG_I(SCANU_START_CFM)] = aicwf_rx_scanu_start_cfm,
	[MSG_I(SCANU_RESULT_IND)] = aicwf_rx_scanu_result_ind,
};

static int aicwf_rx_me_chan_config_cfm(struct aicwf_hw *aicwf_hw,
				       struct aicwf_cmd *cmd,
				       struct ipc_e2a_msg *msg)
{
	if (cmd)
		complete(&aicwf_hw->chan_config_complete);
	return 0;
}

static const msg_cb_fct me_hdlrs[MSG_I(ME_MAX)] = {
	[MSG_I(ME_CHAN_CONFIG_CFM)] = aicwf_rx_me_chan_config_cfm,
	[MSG_I(ME_TKIP_MIC_FAILURE_IND)] = aicwf_rx_me_tkip_mic_failure_ind,
	[MSG_I(ME_TX_CREDITS_UPDATE_IND)] = aicwf_rx_me_tx_credits_update_ind,
};

static const msg_cb_fct sm_hdlrs[MSG_I(SM_MAX)] = {
	[MSG_I(SM_CONNECT_IND)] = aicwf_rx_sm_connect_ind,
	[MSG_I(SM_DISCONNECT_IND)] = aicwf_rx_sm_disconnect_ind,
	[MSG_I(SM_EXTERNAL_AUTH_REQUIRED_IND)] =
		aicwf_rx_sm_external_auth_required_ind,
};

static const msg_cb_fct apm_hdlrs[MSG_I(APM_MAX)] = {};

static const msg_cb_fct mesh_hdlrs[MSG_I(MESH_MAX)] = {};

static const msg_cb_fct dbg_hdlrs[MSG_I(DBG_MAX)] = {
	[MSG_I(DBG_ERROR_IND)] = aicwf_rx_dbg_error_ind,
};

/* Keep the firmware task range while ignoring unsupported TDLS events. */
static const msg_cb_fct tdls_hdlrs[MSG_I(TDLS_MAX)] = {};

static const struct {
	const msg_cb_fct *handlers;
	unsigned int count;
} msg_hdlrs[] = {
	[TASK_MM] = { mm_hdlrs, ARRAY_SIZE(mm_hdlrs) },
	[TASK_DBG] = { dbg_hdlrs, ARRAY_SIZE(dbg_hdlrs) },
	[TASK_TDLS] = { tdls_hdlrs, ARRAY_SIZE(tdls_hdlrs) },
	[TASK_SCANU] = { scan_hdlrs, ARRAY_SIZE(scan_hdlrs) },
	[TASK_ME] = { me_hdlrs, ARRAY_SIZE(me_hdlrs) },
	[TASK_SM] = { sm_hdlrs, ARRAY_SIZE(sm_hdlrs) },
	[TASK_APM] = { apm_hdlrs, ARRAY_SIZE(apm_hdlrs) },
	[TASK_MESH] = { mesh_hdlrs, ARRAY_SIZE(mesh_hdlrs) },
};

/*
 *
 */
void aicwf_rx_handle_msg(struct aicwf_hw *aicwf_hw, struct ipc_e2a_msg *msg)
{
	unsigned int task = MSG_T(msg->id);
	unsigned int index = MSG_I(msg->id);

	if (task >= ARRAY_SIZE(msg_hdlrs) ||
	    index >= msg_hdlrs[task].count) {
		dev_warn_ratelimited(aicwf_hw->dev,
				     "Invalid firmware message ID 0x%04x (task=%u, index=%u)\n",
				     msg->id, task, index);
		return;
	}

	aicwf_hw->cmd_mgr->msgind(aicwf_hw->cmd_mgr, msg,
			       msg_hdlrs[task].handlers[index]);
}

void aicwf_rx_handle_print(struct aicwf_hw *aicwf_hw, u8 *msg, u32 len)
{
	if (!aicwf_hw) {
		pr_err("aicwf_hw is null!\n");
		return;
	}

	if (!aicwf_hw->fwlog_en) {
		dev_err(aicwf_hw->dev, "fwlog overflow: %.*s\n", (int)len, msg);
		return;
	}

	dev_dbg(aicwf_hw->dev, "fwlog: %.*s\n", (int)len, msg);
}
