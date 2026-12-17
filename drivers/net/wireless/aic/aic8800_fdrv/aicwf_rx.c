// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * RX handle
 *
 */

#include <linux/etherdevice.h>
#include <linux/ieee80211.h>

#include "aicwf_txrxif.h"
#include "aicwf_config.h"
#include "aicwf_defs.h"
#include "aicwf_rx.h"
#include "aicwf_tx.h"
#include "aicwf_msg_tx.h"
#include <linux/ip.h>
#include <linux/udp.h>
#include <net/ip.h>

const u16 tx_legrates_lut_rate[AICWF_LEGACY_RATE_COUNT] = {
	10, 20, 55, 110, 60, 90, 120, 180, 240, 360, 480, 540,
};

const struct aicwf_legrate legrates_lut[] = {
	[0] = {.idx = 0, .rate = 10},    [1] = {.idx = 1, .rate = 20},
	[2] = {.idx = 2, .rate = 55},    [3] = {.idx = 3, .rate = 110},
	[4] = {.idx = -1, .rate = 0},    [5] = {.idx = -1, .rate = 0},
	[6] = {.idx = -1, .rate = 0},    [7] = {.idx = -1, .rate = 0},
	[8] = {.idx = 10, .rate = 480},  [9] = {.idx = 8, .rate = 240},
	[10] = {.idx = 6, .rate = 120},  [11] = {.idx = 4, .rate = 60},
	[12] = {.idx = 11, .rate = 540}, [13] = {.idx = 9, .rate = 360},
	[14] = {.idx = 7, .rate = 180},  [15] = {.idx = 5, .rate = 90},
};

/**
 * aicwf_rx_get_vif - Return pointer to the destination vif
 *
 * @aicwf_hw: main driver data
 * @vif_idx: vif index present in rx descriptor
 *
 * Select the vif that should receive this frame. Returns NULL if the
 * destination vif is not active or vif is not specified in the descriptor.
 *
 * Return: The active destination VIF, or %NULL if none was selected.
 */
static struct aicwf_vif *aicwf_rx_get_vif(struct aicwf_hw *aicwf_hw,
					  int vif_idx)
{
	struct aicwf_vif *aicwf_vif = NULL;

	if (vif_idx >= 0 && vif_idx < NX_VIRT_DEV_MAX) {
		aicwf_vif = aicwf_hw->vif_table[vif_idx];

		if (!aicwf_vif) {
			dev_err(aicwf_hw->dev, "aicwf_hw->vif_table[%d] NULL\n",
				vif_idx);
			return NULL;
		} else if (!aicwf_vif->up) {
			dev_err(aicwf_hw->dev, "aicwf_hw->vif_table[%d] is down\n", vif_idx);
			return NULL;
		}
	}

	return aicwf_vif;
}

/**
 * aicwf_rx_vector_convert - Convert a legacy RX vector into a new RX vector
 * format
 *
 * @aicwf_hw: main driver data.
 * @rx_vect1: Rx vector 1 descriptor of the received frame.
 * @rx_vect2: Rx vector 2 descriptor of the received frame.
 */
static void aicwf_rx_vector_convert(struct aicwf_hw *aicwf_hw,
				    struct rx_vector_1 *rx_vect1,
				    struct rx_vector_2 *rx_vect2)
{
	struct rx_vector_1_old rx_vect1_leg;
	struct rx_vector_2_old rx_vect2_leg;
	u32 phy_vers = aicwf_hw->version_cfm.version_phy_2;

	/* Check if we need to do the conversion. Only if old modem is used */
	if (__MDM_MAJOR_VERSION(phy_vers) > 0) {
		rx_vect1->rssi1 = rx_vect1->rssi_leg;
		return;
	}
	/* Copy the received vector locally */
	memcpy(&rx_vect1_leg, rx_vect1, sizeof(struct rx_vector_1_old));

	/* Reset it */
	memset(rx_vect1, 0, sizeof(struct rx_vector_1));

	/* Perform the conversion */
	rx_vect1->format_mod = rx_vect1_leg.format_mod;
	rx_vect1->ch_bw = rx_vect1_leg.ch_bw;
	rx_vect1->antenna_set = rx_vect1_leg.antenna_set;
	rx_vect1->leg_length = rx_vect1_leg.leg_length;
	rx_vect1->leg_rate = rx_vect1_leg.leg_rate;
	rx_vect1->rssi1 = rx_vect1_leg.rssi1;

	switch (rx_vect1->format_mod) {
	case FORMATMOD_NON_HT:
	case FORMATMOD_NON_HT_DUP_OFDM:
		rx_vect1->leg.lsig_valid = rx_vect1_leg.lsig_valid;
		rx_vect1->leg.chn_bw_in_non_ht = rx_vect1_leg.num_extn_ss;
		rx_vect1->leg.dyn_bw_in_non_ht = rx_vect1_leg.dyn_bw;
		break;
	case FORMATMOD_HT_MF:
	case FORMATMOD_HT_GF:
		rx_vect1->ht.aggregation = rx_vect1_leg.aggregation;
		rx_vect1->ht.fec = rx_vect1_leg.fec_coding;
		rx_vect1->ht.lsig_valid = rx_vect1_leg.lsig_valid;
		rx_vect1->ht.length = rx_vect1_leg.ht_length;
		rx_vect1->ht.mcs = rx_vect1_leg.mcs;
		rx_vect1->ht.num_extn_ss = rx_vect1_leg.num_extn_ss;
		rx_vect1->ht.short_gi = rx_vect1_leg.short_gi;
		rx_vect1->ht.smoothing = rx_vect1_leg.smoothing;
		rx_vect1->ht.sounding = rx_vect1_leg.sounding;
		rx_vect1->ht.stbc = rx_vect1_leg.stbc;
		break;
	case FORMATMOD_VHT:
		rx_vect1->vht.beamformed = !rx_vect1_leg.smoothing;
		rx_vect1->vht.fec = rx_vect1_leg.fec_coding;
		rx_vect1->vht.length = rx_vect1_leg.ht_length | rx_vect1_leg._ht_length	<< 8;
		rx_vect1->vht.mcs = rx_vect1_leg.mcs & 0x0F;
		rx_vect1->vht.nss =
			rx_vect1_leg.stbc ? rx_vect1_leg.n_sts / 2 : rx_vect1_leg.n_sts;
		rx_vect1->vht.doze_not_allowed = rx_vect1_leg.doze_not_allowed;
		rx_vect1->vht.short_gi = rx_vect1_leg.short_gi;
		rx_vect1->vht.sounding = rx_vect1_leg.sounding;
		rx_vect1->vht.stbc = rx_vect1_leg.stbc;
		rx_vect1->vht.group_id = rx_vect1_leg.group_id;
		rx_vect1->vht.partial_aid = rx_vect1_leg.partial_aid;
		rx_vect1->vht.first_user = rx_vect1_leg.first_user;
		break;
	}

	if (!rx_vect2)
		return;

	/* Copy the received vector 2 locally */
	memcpy(&rx_vect2_leg, rx_vect2, sizeof(struct rx_vector_2_old));

	/* Reset it */
	memset(rx_vect2, 0, sizeof(struct rx_vector_2));

	rx_vect2->rcpi1 = rx_vect2_leg.rcpi;
	rx_vect2->rcpi2 = rx_vect2_leg.rcpi;
	rx_vect2->rcpi3 = rx_vect2_leg.rcpi;
	rx_vect2->rcpi4 = rx_vect2_leg.rcpi;

	rx_vect2->evm1 = rx_vect2_leg.evm1;
	rx_vect2->evm2 = rx_vect2_leg.evm2;
	rx_vect2->evm3 = rx_vect2_leg.evm3;
	rx_vect2->evm4 = rx_vect2_leg.evm4;
}

/**
 * aicwf_rx_statistic - save some statistics about received frames
 *
 * @aicwf_hw: main driver data.
 * @hw_rxhdr: Rx Hardware descriptor of the received frame.
 * @sta: STA that sent the frame.
 */
static void aicwf_rx_statistic(struct aicwf_hw *aicwf_hw,
			       struct hw_rxhdr *hw_rxhdr, struct aicwf_sta *sta)
{
	struct aicwf_stats *stats = &aicwf_hw->stats;
	struct aicwf_rx_rate_stats *rate_stats = &sta->stats.rx_rate;
	struct rx_vector_1 *rxvect = &hw_rxhdr->hwvect.rx_vect1;
	int mpdu, ampdu, mpdu_prev, rate_idx;

	/* save complete hwvect */
	sta->stats.last_rx = hw_rxhdr->hwvect;

	/* update ampdu rx stats */
	mpdu = hw_rxhdr->hwvect.mpdu_cnt;
	ampdu = hw_rxhdr->hwvect.ampdu_cnt;
	mpdu_prev = stats->ampdus_rx_map[ampdu];

	if (mpdu_prev < mpdu)
		stats->ampdus_rx_miss += mpdu - mpdu_prev - 1;
	else
		stats->ampdus_rx[mpdu_prev]++;
	stats->ampdus_rx_map[ampdu] = mpdu;

	/* update rx rate statistic */
	if (!rate_stats->size)
		return;

	if (rxvect->format_mod > FORMATMOD_NON_HT_DUP_OFDM) {
		int mcs;
		int bw = rxvect->ch_bw;
		int sgi;
		int nss;

		switch (rxvect->format_mod) {
		case FORMATMOD_HT_MF:
		case FORMATMOD_HT_GF:
			mcs = rxvect->ht.mcs % 8;
			nss = rxvect->ht.mcs / 8;
			sgi = rxvect->ht.short_gi;
			rate_idx = N_CCK + N_OFDM + nss * 32 + mcs * 4 + bw * 2 + sgi;
			break;
		case FORMATMOD_VHT:
			mcs = rxvect->vht.mcs;
			nss = rxvect->vht.nss;
			sgi = rxvect->vht.short_gi;
			rate_idx =
				N_CCK + N_OFDM + N_HT + nss * 80 + mcs * 8 + bw * 2 + sgi;
			break;
		case FORMATMOD_HE_SU:
			mcs = rxvect->he.mcs;
			nss = rxvect->he.nss;
			sgi = rxvect->he.gi_type;
			rate_idx = N_CCK + N_OFDM + N_HT + N_VHT + nss * 144 + mcs * 12 +
					   bw * 3 + sgi;
			break;
		default:
			mcs = rxvect->he.mcs;
			nss = rxvect->he.nss;
			sgi = rxvect->he.gi_type;
			rate_idx = N_CCK + N_OFDM + N_HT + N_VHT + N_HE_SU + nss * 216 +
					   mcs * 18 + rxvect->he.ru_size * 3 + sgi;
			break;
		}
	} else {
		int idx = legrates_lut[rxvect->leg_rate].idx;

		if (idx < 4)
			rate_idx = idx * 2 + rxvect->pre_type;
		else
			rate_idx = N_CCK + idx - 4;
	}
	if (rate_idx >= 0 && rate_idx < rate_stats->size) {
		if (!rate_stats->table[rate_idx])
			rate_stats->rate_cnt++;
		rate_stats->table[rate_idx]++;
		rate_stats->cpt++;
	} else {
		wiphy_err(aicwf_hw->wiphy, "RX: Invalid index conversion => %d/%d\n",
			  rate_idx, rate_stats->size);
	}
}

bool aicwf_rx_data_skb(struct aicwf_hw *aicwf_hw, struct aicwf_vif *aicwf_vif,
		       struct sk_buff *skb, struct hw_rxhdr *rxhdr)
{
	struct sk_buff_head list;
	struct sk_buff *rx_skb;
	bool amsdu = rxhdr->flags_is_amsdu;

	skb->dev = aicwf_vif->ndev;

	__skb_queue_head_init(&list);

	if (amsdu) {
		aicwf_rxdata_process_amsdu
			(aicwf_hw, skb, rxhdr->flags_vif_idx,
			&list); /* rxhdr not used below since skb free! */
	} else {
		aicwf_hw->stats.amsdus_rx[0]++;
		__skb_queue_head(&list, skb);
	}

	if (skb_queue_empty(&list))
		return true;

	while (!skb_queue_empty(&list)) {
		rx_skb = __skb_dequeue(&list);

		/* Update statistics */
		aicwf_vif->net_stats.rx_packets++;
		aicwf_vif->net_stats.rx_bytes += rx_skb->len;

		rx_skb->protocol = eth_type_trans(rx_skb, aicwf_vif->ndev);
		if (AICWF_VIF_TYPE(aicwf_vif) == NL80211_IFTYPE_STATION)
			arpoffload_proc(rx_skb, aicwf_vif);
		memset(rx_skb->cb, 0, sizeof(rx_skb->cb));

		local_bh_disable();
		netif_receive_skb(rx_skb);
		local_bh_enable();

		aicwf_hw->stats.last_rx = jiffies;
	}

	return true;
}

/*
 * aicwf_rx_mgmt - Process one 802.11 management frame
 *
 * @aicwf_hw: main driver data
 * @aicwf_vif: vif to upload the buffer to
 * @skb: skb received
 * @rxhdr: HW rx descriptor
 *
 * Forward the management frame to a given interface.
 */
static void aicwf_rx_mgmt(struct aicwf_hw *aicwf_hw, struct aicwf_vif *aicwf_vif,
			  struct sk_buff *skb, struct hw_rxhdr *hw_rxhdr)
{
	struct ieee80211_mgmt *mgmt = (struct ieee80211_mgmt *)skb->data;
	struct rx_vector_1 *rxvect = &hw_rxhdr->hwvect.rx_vect1;

	if (ieee80211_is_mgmt(mgmt->frame_control) &&
	    (skb->len <= 24 || skb->len > 768)) {
		dev_dbg(aicwf_hw->dev, "mgmt err\n");
		return;
	}
	if (ieee80211_is_beacon(mgmt->frame_control)) {
		if (skb->len < offsetof(struct ieee80211_mgmt, u.beacon.variable))
			return;
		cfg80211_report_obss_beacon(aicwf_hw->wiphy, skb->data, skb->len,
					    hw_rxhdr->phy_info.phy_prim20_freq,
					    rxvect->rssi1);
	} else if (skb->len >= offsetofend(struct ieee80211_mgmt, u.deauth.reason_code) &&
		   (ieee80211_is_deauth(mgmt->frame_control) ||
				ieee80211_is_disassoc(mgmt->frame_control)) &&
				   (le16_to_cpu(mgmt->u.deauth.reason_code) ==
					WLAN_REASON_CLASS2_FRAME_FROM_NONAUTH_STA ||
					le16_to_cpu(mgmt->u.deauth.reason_code) ==
					WLAN_REASON_CLASS3_FRAME_FROM_NONASSOC_STA)) {
		cfg80211_rx_unprot_mlme_mgmt(aicwf_vif->ndev, skb->data, skb->len);
	} else if ((AICWF_VIF_TYPE(aicwf_vif) == NL80211_IFTYPE_STATION) &&
			   (ieee80211_is_action(mgmt->frame_control) &&
				(mgmt->u.action.category == 6))) {
		struct cfg80211_ft_event_params ft_event;

		ft_event.target_ap = (uint8_t *)&mgmt->u.action + ETH_ALEN + 2;
		ft_event.ies = (uint8_t *)&mgmt->u.action + ETH_ALEN * 2 + 2;
		if (skb->len < ft_event.ies - (uint8_t *)mgmt)
			return;
		ft_event.ies_len = skb->len - (ft_event.ies - (uint8_t *)mgmt);
		ft_event.ric_ies = NULL;
		ft_event.ric_ies_len = 0;
		cfg80211_ft_event(aicwf_vif->ndev, &ft_event);
	} else {
		cfg80211_rx_mgmt(&aicwf_vif->wdev, hw_rxhdr->phy_info.phy_prim20_freq,
				 rxvect->rssi1, skb->data, skb->len, 0);
	}
}

/*
 * aicwf_rx_mgmt_any - Process one 802.11 management frame
 *
 * @aicwf_hw: main driver data
 * @skb: skb received
 * @rxhdr: HW rx descriptor
 *
 * Process the management frame and free the corresponding skb.
 * If vif is not specified in the rx descriptor, the frame is uploaded
 * on all active vifs.
 */
static void aicwf_rx_mgmt_any(struct aicwf_hw *aicwf_hw, struct sk_buff *skb,
			      struct hw_rxhdr *hw_rxhdr)
{
	struct aicwf_vif *aicwf_vif;
	int vif_idx = hw_rxhdr->flags_vif_idx;

	if (vif_idx == AICWF_INVALID_VIF) {
		list_for_each_entry(aicwf_vif, &aicwf_hw->vifs, list) {
			if (!aicwf_vif->up)
				continue;
			aicwf_rx_mgmt(aicwf_hw, aicwf_vif, skb, hw_rxhdr);
		}
	} else {
		aicwf_vif = aicwf_rx_get_vif(aicwf_hw, vif_idx);
		if (aicwf_vif)
			aicwf_rx_mgmt(aicwf_hw, aicwf_vif, skb, hw_rxhdr);
	}

	dev_kfree_skb(skb);
}

static void handle_dhcp_ack(u8 *option, u16 offset, struct dhcpinfo *dhcph,
			    struct aicwf_vif *aicwf_vif)
{
	if (option[offset] == DHCP_OPTION_MESSAGE_TYPE &&
	    option[offset + 2] == DHCP_ACK) {
		struct aicwf_hw *aicwf_hw = aicwf_vif->aicwf_hw;

		if (aicwf_hw)
			dev_dbg(aicwf_hw->dev, "paired=%x, should=%x\n",
				aicwf_vif->sta.paired_cipher_type,
				WLAN_CIPHER_SUITE_CCMP);

		if (aicwf_vif->sta.paired_cipher_type == WLAN_CIPHER_SUITE_CCMP ||
		    aicwf_vif->sta.paired_cipher_type == WLAN_CIPHER_SUITE_AES_CMAC ||
		    (aicwf_vif->sta.group_cipher_type == 0xff &&
		     aicwf_vif->sta.paired_cipher_type == 0xff)) {
			aicwf_send_arpoffload_en_req(aicwf_vif->aicwf_hw, aicwf_vif,
						     dhcph->yiaddr, 1);
		} else {
			aicwf_send_arpoffload_en_req(aicwf_vif->aicwf_hw, aicwf_vif,
						     dhcph->yiaddr, 0);
		}
	}
}

void arpoffload_proc(struct sk_buff *skb, struct aicwf_vif *aicwf_vif)
{
	struct iphdr *iphead;
	struct udphdr *udph;
	struct dhcpinfo *dhcph;
	unsigned int ip_len, ip_hdr_len, udp_len, length, offset = 0;
	u8 *option;

	if (skb->protocol != htons(ETH_P_IP) ||
	    !pskb_may_pull(skb, sizeof(*iphead)))
		return;

	iphead = (struct iphdr *)skb->data;
	if (iphead->version != 4 || iphead->ihl < 5 ||
	    iphead->protocol != IPPROTO_UDP || ip_is_fragment(iphead))
		return;

	ip_hdr_len = iphead->ihl * 4;
	ip_len = ntohs(iphead->tot_len);
	if (ip_len > skb->len || ip_len < ip_hdr_len + sizeof(*udph) ||
	    !pskb_may_pull(skb, ip_hdr_len + sizeof(*udph)))
		return;

	udph = (struct udphdr *)(skb->data + ip_hdr_len);
	udp_len = ntohs(udph->len);
	if (udph->source != htons(SERVER_PORT) ||
	    udph->dest != htons(CLIENT_PORT) ||
	    udp_len > ip_len - ip_hdr_len ||
	    udp_len < sizeof(*udph) + offsetof(struct dhcpinfo, options) ||
	    !pskb_may_pull(skb, ip_hdr_len + udp_len))
		return;

	dhcph = (struct dhcpinfo *)(skb->data + ip_hdr_len + sizeof(*udph));
	if (dhcph->cookie != htonl(DHCP_MAGIC) || dhcph->op != 2 ||
	    memcmp(dhcph->chaddr, aicwf_vif->ndev->dev_addr, ETH_ALEN))
		return;

	length = udp_len - sizeof(*udph) - offsetof(struct dhcpinfo, options);
	option = (u8 *)dhcph + offsetof(struct dhcpinfo, options);
	while (offset < length) {
		u8 code = option[offset];
		u8 option_len;

		if (code == DHCP_OPTION_END)
			break;
		if (!code) { /* DHCP padding is a single byte. */
			offset++;
			continue;
		}
		if (length - offset < 2)
			break;
		option_len = option[offset + 1];
		if (option_len > length - offset - 2)
			break;
		if (code == DHCP_OPTION_MESSAGE_TYPE && option_len == 1)
			handle_dhcp_ack(option, offset, dhcph, aicwf_vif);
		offset += 2 + option_len;
	}
}

void reord_rxframe_free(spinlock_t *lock, struct list_head *q,
			struct list_head *list)
{
	spin_lock_bh(lock);
	list_add(list, q);
	spin_unlock_bh(lock);
}

struct recv_msdu *reord_rxframe_alloc(spinlock_t *lock, struct list_head *q)
{
	struct recv_msdu *rxframe;

	spin_lock_bh(lock);
	if (list_empty(q)) {
		spin_unlock_bh(lock);
		return NULL;
	}
	rxframe = list_entry(q->next, struct recv_msdu, rxframe_list);
	list_del_init(q->next);
	spin_unlock_bh(lock);
	return rxframe;
}

struct reord_ctrl_info *reord_init_sta(struct aicwf_rx_priv *rx_priv,
				       const u8 *mac_addr)
{
	u8 i = 0;
	struct reord_ctrl *preorder_ctrl = NULL;
	struct reord_ctrl_info *reord_info;
	struct aicwf_bus *bus_if = rx_priv->sdiodev->bus_if;

	if (bus_if->state == BUS_DOWN_ST || !rx_priv) {
		dev_err(bus_if->dev, "bad stat!\n");
		return NULL;
	}

	pr_debug("%pM\n", mac_addr);
	reord_info = kmalloc_obj(*reord_info, GFP_ATOMIC);
	if (!reord_info)
		return NULL;

	memcpy(reord_info->mac_addr, mac_addr, ETH_ALEN);
	for (i = 0; i < 8; i++) {
		preorder_ctrl = &reord_info->preorder_ctrl[i];
		preorder_ctrl->enable = true;
		preorder_ctrl->ind_sn = 0xffff;
		preorder_ctrl->wsize_b = AICWF_REORDER_WINSIZE;
		preorder_ctrl->rx_priv = rx_priv;
		INIT_LIST_HEAD(&preorder_ctrl->reord_list);
		spin_lock_init(&preorder_ctrl->reord_list_lock);
		timer_setup(&preorder_ctrl->reord_timer, reord_timeout_handler, 0);
		INIT_WORK(&preorder_ctrl->reord_timer_work, reord_timeout_worker);
	}

	return reord_info;
}

int reord_flush_tid(struct aicwf_rx_priv *rx_priv, struct sk_buff *skb, u8 tid)
{
	struct reord_ctrl_info *reord_info;
	struct reord_ctrl *preorder_ctrl;
	struct aicwf_vif *aicwf_vif = (struct aicwf_vif *)rx_priv->aicwf_vif;
	struct ethhdr *eh = (struct ethhdr *)(skb->data);
	u8 *mac;
	u8 found = 0;
	struct list_head *phead, *plist;
	struct recv_msdu *prframe;

	if (!aicwf_vif || skb->len < ETH_HLEN ||
	    tid >= ARRAY_SIZE(reord_info->preorder_ctrl))
		return -EINVAL;

	if (aicwf_vif->wdev.iftype == NL80211_IFTYPE_STATION) {
		mac = eh->h_dest;
	} else {
		struct aicwf_hw *aicwf_hw = aicwf_vif->aicwf_hw;

		if (aicwf_hw)
			dev_err(aicwf_hw->dev, "error mode:%d!\n", aicwf_vif->wdev.iftype);
		return -1;
	}

	mutex_lock(&rx_priv->stas_reord_mutex);
	list_for_each_entry(reord_info, &rx_priv->stas_reord_list, list) {
		if (!memcmp(mac, reord_info->mac_addr, ETH_ALEN)) {
			found = 1;
			preorder_ctrl = &reord_info->preorder_ctrl[tid];
			break;
		}
	}
	if (!found)
		goto out;

	if (!preorder_ctrl->enable)
		goto out;
	spin_lock_bh(&preorder_ctrl->reord_list_lock);
	phead = &preorder_ctrl->reord_list;
	while (1) {
		if (list_empty(phead))
			break;
		plist = phead->next;
		prframe = list_entry(plist, struct recv_msdu, reord_pending_list);
		list_del_init(&prframe->reord_pending_list);
		reord_single_frame_ind(rx_priv, prframe);
	}

	pr_debug("flush:tid=%d", tid);
	preorder_ctrl->enable = false;
	spin_unlock_bh(&preorder_ctrl->reord_list_lock);
	timer_delete_sync(&preorder_ctrl->reord_timer);
	cancel_work_sync(&preorder_ctrl->reord_timer_work);

out:
	mutex_unlock(&rx_priv->stas_reord_mutex);
	return 0;
}

void reord_deinit_sta(struct aicwf_rx_priv *rx_priv,
		      struct reord_ctrl_info *reord_info)
{
	u8 i = 0;
	struct reord_ctrl *preorder_ctrl = NULL;

	if (!rx_priv) {
		pr_err("bad rx_priv!\n");
		return;
	}

	list_del_init(&reord_info->list);

	for (i = 0; i < 8; i++) {
		struct recv_msdu *req, *next;

		preorder_ctrl = &reord_info->preorder_ctrl[i];
		timer_shutdown_sync(&preorder_ctrl->reord_timer);
		cancel_work_sync(&preorder_ctrl->reord_timer_work);
		spin_lock_bh(&preorder_ctrl->reord_list_lock);
		preorder_ctrl->enable = false;
		list_for_each_entry_safe(req, next, &preorder_ctrl->reord_list,
					 reord_pending_list) {
			list_del_init(&req->reord_pending_list);
			if (req->pkt)
				dev_kfree_skb(req->pkt);
			req->pkt = NULL;
			reord_rxframe_free(&rx_priv->freeq_lock,
					   &rx_priv->rxframes_freequeue,
					   &req->rxframe_list);
		}
		spin_unlock_bh(&preorder_ctrl->reord_list_lock);
	}
	kfree(reord_info);
}

int reord_single_frame_ind(struct aicwf_rx_priv *rx_priv,
			   struct recv_msdu *prframe)
{
	struct list_head *rxframes_freequeue = NULL;
	struct sk_buff *skb = NULL;
	struct aicwf_vif *aicwf_vif = (struct aicwf_vif *)rx_priv->aicwf_vif;
	struct sk_buff_head list;
	struct sk_buff *rx_skb;

	rxframes_freequeue = &rx_priv->rxframes_freequeue;
	skb = prframe->pkt;

	if (!skb) {
		struct aicwf_hw *aicwf_hw = aicwf_vif->aicwf_hw;

		if (aicwf_hw)
			dev_err(aicwf_hw->dev, "skb is NULL\n");
		return -1;
	}

	if (!prframe->forward) {
		dev_kfree_skb(skb);
		prframe->pkt = NULL;
		reord_rxframe_free(&rx_priv->freeq_lock, rxframes_freequeue,
				   &prframe->rxframe_list);
		return 0;
	}

	__skb_queue_head_init(&list);
	if (prframe->is_amsdu) {
		aicwf_rxdata_process_amsdu
			(aicwf_vif->aicwf_hw, skb, aicwf_vif->vif_index,
			 &list); /* rxhdr not used below since skb free! */
	} else {
		__skb_queue_head(&list, skb);
	}

	while (!skb_queue_empty(&list)) {
		rx_skb = __skb_dequeue(&list);

		aicwf_vif->net_stats.rx_packets++;
		aicwf_vif->net_stats.rx_bytes += rx_skb->len;

		rx_skb->dev = aicwf_vif->ndev;
		rx_skb->protocol = eth_type_trans(rx_skb, aicwf_vif->ndev);

		if (AICWF_VIF_TYPE(aicwf_vif) == NL80211_IFTYPE_STATION)
			arpoffload_proc(rx_skb, aicwf_vif);
		memset(rx_skb->cb, 0, sizeof(rx_skb->cb));

		local_bh_disable();
		netif_receive_skb(rx_skb);
		local_bh_enable();
	}

	prframe->pkt = NULL;
	reord_rxframe_free(&rx_priv->freeq_lock, rxframes_freequeue,
			   &prframe->rxframe_list);

	return 0;
}

bool reord_rxframes_process(struct aicwf_rx_priv *rx_priv,
			    struct reord_ctrl *preorder_ctrl, int bforced)
{
	struct list_head *phead, *plist;
	struct recv_msdu *prframe;
	bool b_pkt_in_buf = false;

	if (bforced) {
		phead = &preorder_ctrl->reord_list;
		if (list_empty(phead))
			return false;

		plist = phead->next;
		prframe = list_entry(plist, struct recv_msdu, reord_pending_list);
		preorder_ctrl->ind_sn = prframe->seq_num;
	}

	phead = &preorder_ctrl->reord_list;
	if (list_empty(phead))
		return b_pkt_in_buf;

	list_for_each_entry(prframe, phead, reord_pending_list)	{
		if (!SN_LESS(preorder_ctrl->ind_sn, prframe->seq_num)) {
			if (SN_EQUAL(preorder_ctrl->ind_sn, prframe->seq_num))
				preorder_ctrl->ind_sn = (preorder_ctrl->ind_sn + 1) & 0xFFF;
		} else {
			b_pkt_in_buf = true;
			break;
		}
	}

	return b_pkt_in_buf;
}

void reord_rxframes_ind(struct aicwf_rx_priv *rx_priv,
			struct reord_ctrl *preorder_ctrl)
{
	struct list_head *phead, *plist;
	struct recv_msdu *prframe;

	phead = &preorder_ctrl->reord_list;
	while (1) {
		if (list_empty(phead))
			break;

		plist = phead->next;
		prframe = list_entry(plist, struct recv_msdu, reord_pending_list);

		if (!SN_LESS(preorder_ctrl->ind_sn, prframe->seq_num)) {
			list_del_init(&prframe->reord_pending_list);
			reord_single_frame_ind(rx_priv, prframe);
		} else {
			break;
		}
	}
}

void reord_timeout_handler(struct timer_list *t)
{
	struct reord_ctrl *preorder_ctrl = timer_container_of(preorder_ctrl, t, reord_timer);

	if (!work_pending(&preorder_ctrl->reord_timer_work))
		schedule_work(&preorder_ctrl->reord_timer_work);
}

void reord_timeout_worker(struct work_struct *work)
{
	struct reord_ctrl *preorder_ctrl =
		container_of(work, struct reord_ctrl, reord_timer_work);
	struct aicwf_rx_priv *rx_priv = preorder_ctrl->rx_priv;

	spin_lock_bh(&preorder_ctrl->reord_list_lock);
	if (reord_rxframes_process(rx_priv, preorder_ctrl, true) == true) {
		mod_timer(&preorder_ctrl->reord_timer,
			  jiffies + msecs_to_jiffies(REORDER_UPDATE_TIME));
	}

	reord_rxframes_ind(rx_priv, preorder_ctrl);
	spin_unlock_bh(&preorder_ctrl->reord_list_lock);
}

int reord_process_unit(struct aicwf_rx_priv *rx_priv, struct sk_buff *skb,
		       u16 seq_num, u8 tid, u8 forward, u8 is_amsdu)
{
	int ret = 0;
	u8 *mac;
	struct recv_msdu *pframe;
	struct reord_ctrl *preorder_ctrl;
	struct reord_ctrl_info *reord_info;
	struct aicwf_vif *aicwf_vif = (struct aicwf_vif *)rx_priv->aicwf_vif;
	struct ethhdr *eh = (struct ethhdr *)(skb->data);
	u8 is_mcast;

	if (!aicwf_vif || skb->len <= ETH_HLEN ||
	    tid >= ARRAY_SIZE(reord_info->preorder_ctrl)) {
		dev_kfree_skb(skb);
		return -1;
	}

	is_mcast = is_multicast_ether_addr(eh->h_dest);

	pframe =
		reord_rxframe_alloc(&rx_priv->freeq_lock, &rx_priv->rxframes_freequeue);
	if (!pframe) {
		dev_kfree_skb(skb);
		return -1;
	}

	INIT_LIST_HEAD(&pframe->reord_pending_list);
	pframe->seq_num = seq_num;
	pframe->tid = tid;
	pframe->rx_data = skb->data;
	pframe->pkt = skb;
	pframe->forward = forward;
	pframe->is_amsdu = is_amsdu;

	if ((ntohs(eh->h_proto) == ETH_P_PAE) || is_mcast)
		return reord_single_frame_ind(rx_priv, pframe);

	if (aicwf_vif->wdev.iftype == NL80211_IFTYPE_STATION) {
		mac = eh->h_dest;
	} else {
		ret = -1;
		goto fail;
	}

	mutex_lock(&rx_priv->stas_reord_mutex);
	list_for_each_entry(reord_info, &rx_priv->stas_reord_list, list) {
		if (!memcmp(mac, reord_info->mac_addr, ETH_ALEN)) {
			preorder_ctrl = &reord_info->preorder_ctrl[pframe->tid];
			break;
		}
	}

	if (&reord_info->list == &rx_priv->stas_reord_list) {
		reord_info = reord_init_sta(rx_priv, mac);
		if (!reord_info) {
			mutex_unlock(&rx_priv->stas_reord_mutex);
			ret = -1;
			goto fail;
		}
		list_add_tail(&reord_info->list, &rx_priv->stas_reord_list);
		preorder_ctrl = &reord_info->preorder_ctrl[pframe->tid];
	}

	spin_lock_bh(&preorder_ctrl->reord_list_lock);
	if (!preorder_ctrl->enable) {
		preorder_ctrl->enable = true;
		preorder_ctrl->ind_sn = 0xffff;
		preorder_ctrl->wsize_b = AICWF_REORDER_WINSIZE;
		preorder_ctrl->rx_priv = rx_priv;
	}

	if (reord_need_check(preorder_ctrl, pframe->seq_num)) {
		if (skb->len > 42 && pframe->rx_data[42] == 0x80) { /* RTP packet */
			if (pframe->seq_num == preorder_ctrl->ind_sn) {
				pr_debug("pframe->seq_num1:%d\n",
					 pframe->seq_num);
				reord_single_frame_ind(rx_priv, pframe); /* not need to reorder */
			} else {
				pr_debug("free pframe->seq_num:%d\n",
					 pframe->seq_num);
				if (pframe->pkt) {
					dev_kfree_skb(pframe->pkt);
					pframe->pkt = NULL;
				}
				reord_rxframe_free(&rx_priv->freeq_lock,
						   &rx_priv->rxframes_freequeue,
						   &pframe->rxframe_list);
			}
		} else {
			reord_single_frame_ind(rx_priv, pframe); /* not need to reorder */
		}
		spin_unlock_bh(&preorder_ctrl->reord_list_lock);
		goto out;
	}

	if (reord_rxframe_enqueue(preorder_ctrl, pframe)) {
		spin_unlock_bh(&preorder_ctrl->reord_list_lock);
		mutex_unlock(&rx_priv->stas_reord_mutex);
		goto fail;
	}

	if (reord_rxframes_process(rx_priv, preorder_ctrl, false) == true) {
		if (!timer_pending(&preorder_ctrl->reord_timer)) {
			ret = mod_timer(&preorder_ctrl->reord_timer,
					jiffies +
					msecs_to_jiffies(REORDER_UPDATE_TIME));
		}
	} else {
		if (timer_pending(&preorder_ctrl->reord_timer))
			ret = timer_delete(&preorder_ctrl->reord_timer);
	}

	reord_rxframes_ind(rx_priv, preorder_ctrl);
	spin_unlock_bh(&preorder_ctrl->reord_list_lock);

out:
	mutex_unlock(&rx_priv->stas_reord_mutex);
	return 0;

fail:
	if (pframe->pkt) {
		dev_kfree_skb(pframe->pkt);
		pframe->pkt = NULL;
	}
	reord_rxframe_free(&rx_priv->freeq_lock, &rx_priv->rxframes_freequeue,
			   &pframe->rxframe_list);
	return ret;
}

int reord_need_check(struct reord_ctrl *preorder_ctrl, u16 seq_num)
{
	u8 wsize = preorder_ctrl->wsize_b;
	u16 wend = (preorder_ctrl->ind_sn + wsize - 1) & 0xFFF;

	if (preorder_ctrl->ind_sn == 0xFFFF)
		preorder_ctrl->ind_sn = seq_num;

	if (SN_LESS(seq_num, preorder_ctrl->ind_sn))
		return -1;

	if (SN_EQUAL(seq_num, preorder_ctrl->ind_sn)) {
		preorder_ctrl->ind_sn = (preorder_ctrl->ind_sn + 1) & 0xFFF;
	} else if (SN_LESS(wend, seq_num)) {
		if (seq_num >= (wsize - 1))
			preorder_ctrl->ind_sn = seq_num - (wsize - 1);
		else
			preorder_ctrl->ind_sn = 0xFFF - (wsize - (seq_num + 1)) + 1;
	}

	return 0;
}

int reord_rxframe_enqueue(struct reord_ctrl *preorder_ctrl,
			  struct recv_msdu *prframe)
{
	struct list_head *preord_list = &preorder_ctrl->reord_list;
	struct list_head *phead, *plist;
	struct recv_msdu *pnextrframe;

	phead = preord_list;
	plist = phead->next;

	while (phead != plist) {
		pnextrframe = list_entry(plist, struct recv_msdu, reord_pending_list);
		if (SN_LESS(pnextrframe->seq_num, prframe->seq_num)) {
			plist = plist->next;
			continue;
		} else if (SN_EQUAL(pnextrframe->seq_num, prframe->seq_num)) {
			return -1;
		}
		break;
	}
	list_add_tail(&prframe->reord_pending_list, plist);

	return 0;
}

void remove_sec_hdr_mgmt_frame(struct hw_rxhdr *hw_rxhdr, struct sk_buff *skb)
{
	u8 hdr_len = 24;
	u8 mgmt_header[24] = {0};

	if (!hw_rxhdr->hwvect.ga_frame) {
		if (((skb->data[0] & 0x0C) == 0) &&
		    (skb->data[1] & 0x40) == 0x40) { /* protect management frame */
			pr_debug("frame type %x\n", skb->data[0]);
			if (hw_rxhdr->hwvect.decr_status == AICWF_RX_HD_DECR_CCMP128) {
				memcpy(mgmt_header, skb->data, hdr_len);
				skb_pull(skb, 8);
				memcpy(skb->data, mgmt_header, hdr_len);
				hw_rxhdr->hwvect.len -= 8;
			} else {
				pr_debug("unsupport decr_status:%d\n",
					 hw_rxhdr->hwvect.decr_status);
			}
		}
	}
}

void aicwf_defrag_init(struct aicwf_hw *aicwf_hw)
{
	INIT_LIST_HEAD(&aicwf_hw->defrag_list);
	INIT_LIST_HEAD(&aicwf_hw->defrag_expired_list);
	spin_lock_init(&aicwf_hw->defrag_lock);
	aicwf_hw->defrag_stopping = false;
}

void defrag_timeout_cb(struct timer_list *t)
{
	struct defrag_ctrl_info *defrag_ctrl =
		timer_container_of(defrag_ctrl, t, defrag_timer);
	struct aicwf_hw *aicwf_hw = defrag_ctrl->aicwf_hw;

	spin_lock_bh(&aicwf_hw->defrag_lock);
	if (!list_empty(&defrag_ctrl->list)) {
		dev_kfree_skb(defrag_ctrl->skb);
		defrag_ctrl->skb = NULL;
		/* Keep the timer reachable until another context can join it. */
		list_move_tail(&defrag_ctrl->list, &aicwf_hw->defrag_expired_list);
	}
	spin_unlock_bh(&aicwf_hw->defrag_lock);
}

static void aicwf_defrag_drain(struct aicwf_hw *aicwf_hw, struct list_head *head)
{
	struct defrag_ctrl_info *defrag_ctrl;

	spin_lock_bh(&aicwf_hw->defrag_lock);
	while (!list_empty(head)) {
		defrag_ctrl = list_first_entry(head, struct defrag_ctrl_info, list);
		/* An empty node transfers ownership away from the timer callback. */
		list_del_init(&defrag_ctrl->list);
		spin_unlock_bh(&aicwf_hw->defrag_lock);

		timer_shutdown_sync(&defrag_ctrl->defrag_timer);
		dev_kfree_skb(defrag_ctrl->skb);
		kfree(defrag_ctrl);

		spin_lock_bh(&aicwf_hw->defrag_lock);
	}
	spin_unlock_bh(&aicwf_hw->defrag_lock);
}

void aicwf_defrag_deinit(struct aicwf_hw *aicwf_hw)
{
	/* The caller must join RX before releasing aicwf_hw. */
	spin_lock_bh(&aicwf_hw->defrag_lock);
	aicwf_hw->defrag_stopping = true;
	spin_unlock_bh(&aicwf_hw->defrag_lock);

	aicwf_defrag_drain(aicwf_hw, &aicwf_hw->defrag_list);
	aicwf_defrag_drain(aicwf_hw, &aicwf_hw->defrag_expired_list);
}

void aicwf_rxdata_process_amsdu(struct aicwf_hw *aicwf_hw, struct sk_buff *skb,
				u8 vif_idx, struct sk_buff_head *list)
{
	unsigned int len_alligned = 0;
	unsigned int sublen = 0;
	struct sk_buff *sub_skb = NULL;
	struct aicwf_vif *aicwf_vif;

	/* |amsdu sub1 | amsdu sub2 | ... */
	len_alligned = 0;
	sublen = 0;
	sub_skb = NULL;
	while (skb->len >= ETH_HLEN) {
		sublen = (skb->data[12] << 8) | (skb->data[13]);
		/* The existing conversion removes six LLC bytes. */
		if (sublen < 8 || sublen > skb->len - ETH_HLEN)
			break;
		if (skb->len > (sublen + 14)) {
			len_alligned = roundup(sublen + 14, 4);
		} else if (skb->len == (sublen + 14)) {
			len_alligned = sublen + 14;
		} else {
			dev_dbg(aicwf_hw->dev, "accroding to amsdu: this will not happen\n");
			break;
		}
		sub_skb = __dev_alloc_skb(sublen - 6 + 12, GFP_ATOMIC);
		if (!sub_skb)
			break;
		skb_put(sub_skb, sublen - 6 + 12);
		memcpy(sub_skb->data, skb->data, MAC_ADDR_LEN);
		memcpy(&sub_skb->data[6], &skb->data[6], MAC_ADDR_LEN);
		memcpy(&sub_skb->data[12], &skb->data[14 + 6], sublen - 6);

		aicwf_vif = aicwf_rx_get_vif(aicwf_hw, vif_idx);
		if (!aicwf_vif) {
			dev_dbg(aicwf_hw->dev, "frame received but no active vif %d", vif_idx);
			dev_kfree_skb(sub_skb);
			break;
		}

		__skb_queue_tail(list, sub_skb);

		/* The final subframe need not include alignment padding. */
		skb_pull(skb, min_t(unsigned int, len_alligned, skb->len));
	}
	dev_kfree_skb(skb);
}

static void find_defrag_info(struct aicwf_hw *aicwf_hw, u16 seq_num,
			     u8 tid, u8 sta_idx,
			     struct defrag_ctrl_info **defrag_info,
			     struct defrag_ctrl_info **defrag_info_tmp)
{
	struct defrag_ctrl_info *iter;

	if (!list_empty(&aicwf_hw->defrag_list)) {
		list_for_each_entry(iter, &aicwf_hw->defrag_list, list) {
			if (iter->sn == seq_num &&
			    iter->tid == tid &&
			    iter->sta_idx == sta_idx) {
				*defrag_info_tmp = iter;
				*defrag_info = *defrag_info_tmp;
				break;
			}
		}
	}
}

static int process_fragment_reassembly(struct defrag_ctrl_info *defrag_info,
				       u16 frag_num, struct sk_buff *skb,
				       u8 pull_len, struct aicwf_hw *aicwf_hw,
				       u8 *is_frag)
{
	if (!defrag_info)
		return 1;

	*is_frag = 1;
	if (defrag_info->next_fn != frag_num) {
		dev_dbg(aicwf_hw->dev, "discard:%d:%d\n",
			defrag_info->next_fn, frag_num);
		dev_kfree_skb(skb);
		spin_unlock_bh(&aicwf_hw->defrag_lock);
		return 0;
	}

	if (pull_len < 8 || skb->len < pull_len - 8 ||
	    skb->len - (pull_len - 8) > skb_tailroom(defrag_info->skb)) {
		dev_kfree_skb(skb);
		spin_unlock_bh(&aicwf_hw->defrag_lock);
		return 0;
	}

	skb_put_data(defrag_info->skb, skb->data + pull_len - 8,
		     skb->len - (pull_len - 8));

	defrag_info->frm_len += skb->len - (pull_len - 8);
	defrag_info->next_fn++;

	dev_kfree_skb(skb);
	spin_unlock_bh(&aicwf_hw->defrag_lock);

	return 0;
}

static void find_matching_defrag_info(struct aicwf_hw *aicwf_hw,
				      u16 seq_num, u8 tid, u8 sta_idx,
				      struct defrag_ctrl_info **defrag_info,
				      struct defrag_ctrl_info **defrag_info_tmp)
{
	struct defrag_ctrl_info *iter;

	list_for_each_entry(iter, &aicwf_hw->defrag_list, list) {
		if (iter->sn == seq_num &&
		    iter->tid == tid &&
		    iter->sta_idx == sta_idx) {
			*defrag_info_tmp = iter;
			*defrag_info = *defrag_info_tmp;
			break;
		}
	}
}

static int process_defrag_reassembly(struct aicwf_hw *aicwf_hw,
				     struct defrag_ctrl_info *defrag_info,
				     u16 frag_num,
				     struct sk_buff *skb,
				     u8 pull_len,
				     struct hw_rxhdr *hw_rxhdr,
				     u8 *is_frag,
				     struct aicwf_vif **aicwf_vif,
				     struct sk_buff **skb_tmp)
{
	struct hw_rxhdr hw_rxhdr_copy;

	if (!defrag_info) {
		spin_unlock_bh(&aicwf_hw->defrag_lock);
		return 1;
	}

	if (defrag_info->next_fn != frag_num) {
		dev_dbg(aicwf_hw->dev, "discard:%d:%d\n",
			defrag_info->next_fn, frag_num);
		dev_kfree_skb(skb);
		spin_unlock_bh(&aicwf_hw->defrag_lock);
		return 0;
	}

	if (pull_len < 8 || skb->len < pull_len - 8 ||
	    skb->len - (pull_len - 8) > skb_tailroom(defrag_info->skb)) {
		dev_kfree_skb(skb);
		spin_unlock_bh(&aicwf_hw->defrag_lock);
		return 0;
	}

	skb_put_data(defrag_info->skb, skb->data + pull_len - 8,
		     skb->len - (pull_len - 8));
	defrag_info->frm_len += skb->len - (pull_len - 8);
	*is_frag = 1;

	*aicwf_vif = aicwf_rx_get_vif(aicwf_hw, hw_rxhdr->flags_vif_idx);
	if (!*aicwf_vif) {
		dev_dbg(aicwf_hw->dev, "frame received but no active vif %d",
			hw_rxhdr->flags_vif_idx);
		dev_kfree_skb(skb);
		spin_unlock_bh(&aicwf_hw->defrag_lock);
		return 0;
	}

	hw_rxhdr_copy = *hw_rxhdr;
	dev_kfree_skb(skb);
	*skb_tmp = defrag_info->skb;
	defrag_info->skb = NULL;
	list_del_init(&defrag_info->list);
	spin_unlock_bh(&aicwf_hw->defrag_lock);
	timer_shutdown_sync(&defrag_info->defrag_timer);
	kfree(defrag_info);

	if (!aicwf_rx_data_skb(aicwf_hw, *aicwf_vif, *skb_tmp, &hw_rxhdr_copy))
		dev_kfree_skb(*skb_tmp);

	return 0;
}

u8 aicwf_rxdataind(struct aicwf_hw *aicwf_hw, void *hostid, void *rx_priv)
{
	struct hw_rxhdr *hw_rxhdr;
	struct rxdesc_tag *rxdesc = NULL;
	struct aicwf_vif *aicwf_vif;
	struct sk_buff *skb = hostid;
	int msdu_offset = sizeof(struct hw_rxhdr) + 2;
	u16 status = 0;
	struct aicwf_rx_priv *rx_priv_tmp;
	u8 hdr_len = 24;
	u8 ra[MAC_ADDR_LEN] = {0};
	u8 ta[MAC_ADDR_LEN] = {0};
	u8 ether_type[2] = {0};
	u8 pull_len = 0;
	u16 seq_num = 0;
	u8 frag_num = 0;
	u8 tid = 0;
	u8 is_qos = 0;
	u8 is_frag = 0;
	struct defrag_ctrl_info *defrag_info = NULL;
	struct defrag_ctrl_info *defrag_info_tmp = NULL;
	struct sk_buff *skb_tmp = NULL;
	u8 sta_idx = 0;
	u16 frame_ctrl;
	u8 is_amsdu = 0;

	if (skb->len < msdu_offset + 2)
		goto drop;
	hw_rxhdr = (struct hw_rxhdr *)skb->data;
	if (hw_rxhdr->hwvect.len > skb->len - (msdu_offset + 2))
		goto drop;

	if (hw_rxhdr->is_monitor_vif) {
		status = RX_STAT_MONITOR;
		dev_dbg(aicwf_hw->dev, "monitor rx\n");
	}

	if (hw_rxhdr->flags_upload)
		status |= RX_STAT_FORWARD;

	/* Check if we need to delete the buffer */
	if (status & RX_STAT_DELETE) {
		/* Remove the SK buffer from the rxbuf_elems table */
		/* Free the buffer */
		dev_kfree_skb(skb);
		goto end;
	}

	/* No monitor interface can be opened by this driver. */
	if (status & RX_STAT_MONITOR)
		dev_err(aicwf_hw->dev,
			"received monitor frame but there is no monitor interface open\n");

	/* Check if we need to update the length */
	if (status & RX_STAT_LEN_UPDATE) {
		if (rxdesc)
			hw_rxhdr->hwvect.len = rxdesc->frame_len;

		if (status & RX_STAT_ETH_LEN_UPDATE) {
			/* Update Length Field inside the Ethernet Header */
			struct ethhdr *hdr =
				(struct ethhdr *)((u8 *)hw_rxhdr + msdu_offset);

			if (rxdesc)
				hdr->h_proto = htons(rxdesc->frame_len - sizeof(struct ethhdr));
		}

		goto end;
	}

	/* Check if it must be discarded after informing upper layer */
	if (status & RX_STAT_SPURIOUS) {
		struct ieee80211_hdr *hdr;

		hdr = (struct ieee80211_hdr *)(skb->data + msdu_offset);
		aicwf_vif = aicwf_rx_get_vif(aicwf_hw, hw_rxhdr->flags_vif_idx);
		if (aicwf_vif) {
			cfg80211_rx_spurious_frame(aicwf_vif->ndev, hdr->addr2, 0,
						   GFP_ATOMIC);
		}
		goto end;
	}

	/* Check if we need to forward the buffer */
	if (status & RX_STAT_FORWARD) {
		aicwf_rx_vector_convert(aicwf_hw, &hw_rxhdr->hwvect.rx_vect1,
					&hw_rxhdr->hwvect.rx_vect2);
		skb_pull(skb, msdu_offset + 2); /* +2 since sdio align 58->60 */
		if (skb->len < 24)
			goto drop;

#define MAC_FCTRL_MOREFRAG 0x0400
		frame_ctrl = (skb->data[1] << 8) | skb->data[0];
		seq_num = ((skb->data[22] & 0xf0) >> 4) | (skb->data[23] << 4);
		frag_num = (skb->data[22] & 0x0f);
		is_amsdu = 0;

		if ((skb->data[0] & 0x0f) == 0x08) {
			if ((skb->data[0] & 0x80) == 0x80) { /* qos data */
				hdr_len = 26;
				if (skb->len < hdr_len)
					goto drop;
				tid = skb->data[24] & 0x0F;
				is_qos = 1;
				if (skb->data[24] & 0x80)
					is_amsdu = 1;
			}

			if (skb->data[1] & 0x80) /* htc */
				hdr_len += 4;

			if ((skb->data[1] & 0x3) == 0x1) { /* to ds */
				memcpy(ra, &skb->data[16], MAC_ADDR_LEN);
				memcpy(ta, &skb->data[10], MAC_ADDR_LEN);
			} else if ((skb->data[1] & 0x3) == 0x2) { /* from ds */
				memcpy(ta, &skb->data[16], MAC_ADDR_LEN);
				memcpy(ra, &skb->data[4], MAC_ADDR_LEN);
			}

			pull_len += (hdr_len + 8);

			switch (hw_rxhdr->hwvect.decr_status) {
			case AICWF_RX_HD_DECR_CCMP128:
				pull_len += 8; /* ccmp_header */
				break;
			case AICWF_RX_HD_DECR_TKIP:
				pull_len += 8; /* tkip_header */
				break;
			case AICWF_RX_HD_DECR_WEP:
				pull_len += 4; /* wep_header */
				break;
			case AICWF_RX_HD_DECR_WAPI:
				pull_len += 18; /* wapi_header */
				break;

			default:
				break;
			}
			if (skb->len < pull_len - 8)
				goto drop;
			/* Only the first non-A-MSDU fragment carries an LLC header. */
			if (!frag_num && !is_amsdu) {
				if (skb->len < pull_len)
					goto drop;
				memcpy(ether_type, skb->data + pull_len - 2, 2);
			}
			if (is_amsdu)
				hw_rxhdr->flags_is_amsdu = 1;
			else
				hw_rxhdr->flags_is_amsdu = 0;

			if (is_amsdu)
				skb_pull(skb, pull_len - 8);

			if (hw_rxhdr->flags_dst_idx != AICWF_INVALID_STA)
				sta_idx = hw_rxhdr->flags_dst_idx;

			if (!hw_rxhdr->flags_need_reord &&
			    ((frame_ctrl & MAC_FCTRL_MOREFRAG) || frag_num)) {
				aicwf_defrag_drain(aicwf_hw, &aicwf_hw->defrag_expired_list);
				dev_dbg(aicwf_hw->dev, "rxfrag:%d,%d,%d,sn=%d,%d\n",
					(frame_ctrl & MAC_FCTRL_MOREFRAG), frag_num, skb->len,
					seq_num, pull_len);
				if (frame_ctrl & MAC_FCTRL_MOREFRAG) {
					spin_lock_bh(&aicwf_hw->defrag_lock);
					if (aicwf_hw->defrag_stopping) {
						spin_unlock_bh(&aicwf_hw->defrag_lock);
						goto drop;
					}
					if (!list_empty(&aicwf_hw->defrag_list)) {
						find_defrag_info(aicwf_hw, seq_num, tid, sta_idx,
								 &defrag_info, &defrag_info_tmp);
					}
					if (process_fragment_reassembly(defrag_info, frag_num,
									skb, pull_len,
									aicwf_hw, &is_frag) == 0)
						return 0;
					if (frag_num) {
						spin_unlock_bh(&aicwf_hw->defrag_lock);
						goto drop;
					}
					defrag_info =
						kzalloc_obj(struct defrag_ctrl_info, GFP_ATOMIC);
					if (!defrag_info) {
						dev_dbg(aicwf_hw->dev, "no defrag_ctrl_info\n");
						dev_kfree_skb(skb);
						spin_unlock_bh(&aicwf_hw->defrag_lock);
						return 0;
					}
					defrag_info->skb = __dev_alloc_skb(2000, GFP_ATOMIC);
					if (!defrag_info->skb) {
						dev_kfree_skb(skb);
						kfree(defrag_info);
						spin_unlock_bh(&aicwf_hw->defrag_lock);
						return 0;
					}
					is_frag = 1;
					skb_pull(skb, pull_len);
					skb_push(skb, 14);
					memcpy(skb->data, ra, MAC_ADDR_LEN);
					memcpy(&skb->data[6], ta, MAC_ADDR_LEN);
					memcpy(&skb->data[12], ether_type, 2);
					defrag_info->sn = seq_num;
					defrag_info->next_fn = 1;
					defrag_info->tid = tid;
					defrag_info->sta_idx = sta_idx;

					if (skb->len > skb_tailroom(defrag_info->skb)) {
						dev_kfree_skb(defrag_info->skb);
						kfree(defrag_info);
						spin_unlock_bh(&aicwf_hw->defrag_lock);
						goto drop;
					}
					skb_put_data(defrag_info->skb, skb->data, skb->len);
					defrag_info->frm_len = skb->len;
					defrag_info->aicwf_hw = aicwf_hw;
					INIT_LIST_HEAD(&defrag_info->list);
					timer_setup(&defrag_info->defrag_timer,
						    defrag_timeout_cb, 0);
					list_add_tail(&defrag_info->list,
						      &aicwf_hw->defrag_list);
					mod_timer(&defrag_info->defrag_timer,
						  jiffies + msecs_to_jiffies(DEFRAG_MAX_WAIT));
					spin_unlock_bh(&aicwf_hw->defrag_lock);
					dev_kfree_skb(skb);
					return 0;
				}
				spin_lock_bh(&aicwf_hw->defrag_lock);
				if (aicwf_hw->defrag_stopping) {
					spin_unlock_bh(&aicwf_hw->defrag_lock);
					goto drop;
				}
				find_matching_defrag_info(aicwf_hw, seq_num, tid, sta_idx,
							  &defrag_info, &defrag_info_tmp);
				if (process_defrag_reassembly(aicwf_hw, defrag_info, frag_num,
							      skb, pull_len, hw_rxhdr, &is_frag,
							      &aicwf_vif, &skb_tmp) == 0)
					return 0;
			}

			/* A continuation without a matching reassembly cannot be decoded. */
			if (frag_num)
				goto drop;

			if (!is_frag && !is_amsdu) {
				skb_pull(skb, pull_len);
				skb_push(skb, 14);
				memcpy(skb->data, ra, MAC_ADDR_LEN);
				memcpy(&skb->data[6], ta, MAC_ADDR_LEN);
				memcpy(&skb->data[12], ether_type, 2);
			}
		}

		if (hw_rxhdr->flags_is_80211_mpdu) {
			if (!hw_rxhdr->hwvect.ga_frame &&
			    ieee80211_is_mgmt(cpu_to_le16(frame_ctrl)) &&
			    ieee80211_has_protected(cpu_to_le16(frame_ctrl)) &&
			    hw_rxhdr->hwvect.decr_status == AICWF_RX_HD_DECR_CCMP128 &&
			    skb->len < 24 + 8)
				goto drop;
			remove_sec_hdr_mgmt_frame(hw_rxhdr, skb);
			aicwf_rx_mgmt_any(aicwf_hw, skb, hw_rxhdr);
		} else {
			aicwf_vif = aicwf_rx_get_vif(aicwf_hw, hw_rxhdr->flags_vif_idx);

			if (!aicwf_vif) {
				dev_err(aicwf_hw->dev, "frame received but no active vif %d\n",
					hw_rxhdr->flags_vif_idx);
				dev_kfree_skb(skb);
				goto end;
			}

			if ((hw_rxhdr->flags_sta_idx != AICWF_INVALID_STA &&
			     hw_rxhdr->flags_sta_idx >= ARRAY_SIZE(aicwf_hw->sta_table)) ||
			    (hw_rxhdr->flags_dst_idx != AICWF_INVALID_STA &&
			     hw_rxhdr->flags_dst_idx >= ARRAY_SIZE(aicwf_hw->sta_table)))
				goto drop;

			if (hw_rxhdr->flags_sta_idx != AICWF_INVALID_STA) {
				struct aicwf_sta *sta;

				sta = &aicwf_hw->sta_table[hw_rxhdr->flags_sta_idx];
				aicwf_rx_statistic(aicwf_hw, hw_rxhdr, sta);

				if (sta->vlan_idx != aicwf_vif->vif_index) {
					if (sta->vlan_idx >= ARRAY_SIZE(aicwf_hw->vif_table))
						goto drop;
					aicwf_vif = aicwf_hw->vif_table[sta->vlan_idx];
					if (!aicwf_vif) {
						dev_kfree_skb(skb);
						goto end;
					}
				}

				if (hw_rxhdr->flags_is_4addr && !aicwf_vif->use_4addr) {
					cfg80211_rx_unexpected_4addr_frame
						(aicwf_vif->ndev, sta->mac_addr, 0,
						 GFP_ATOMIC);
				}
			}

			skb->priority = 256 + tid;

			rx_priv_tmp = rx_priv;
			rx_priv_tmp->aicwf_vif = (void *)aicwf_vif;

			if (aicwf_vif->wdev.iftype == NL80211_IFTYPE_STATION) {
				if (is_qos && hw_rxhdr->flags_need_reord)
					reord_process_unit((struct aicwf_rx_priv *)rx_priv, skb,
							   seq_num, tid, 1,
							   hw_rxhdr->flags_is_amsdu);
				else if (is_qos && !hw_rxhdr->flags_need_reord) {
					reord_flush_tid((struct aicwf_rx_priv *)rx_priv, skb, tid);
					if (!aicwf_rx_data_skb(aicwf_hw, aicwf_vif,
							       skb, hw_rxhdr) &&
					    !hw_rxhdr->flags_is_amsdu)
						dev_kfree_skb(skb);
				} else {
					if (!aicwf_rx_data_skb(aicwf_hw, aicwf_vif,
							       skb, hw_rxhdr) &&
					    !hw_rxhdr->flags_is_amsdu)
						dev_kfree_skb(skb);
				}
			}
		}
	}

end:
	return 0;

drop:
	dev_kfree_skb(skb);
	return 0;
}
