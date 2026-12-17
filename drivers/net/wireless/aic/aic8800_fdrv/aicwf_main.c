// SPDX-License-Identifier: GPL-2.0
/*
 *
 * Copyright (C) 2020 AIC semiconductor.
 *
 * Entry point of the driver
 *
 */

#include "hal_desc.h"
#include "aicwf_defs.h"
#include "aicwf_msg_tx.h"
#include <linux/ctype.h>
#include <linux/etherdevice.h>
#include <linux/if_arp.h>
#include <linux/inetdevice.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/pm.h>
#include <linux/vmalloc.h>
#include <generated/utsrelease.h>
#include <net/cfg80211.h>
#include <net/ip.h>
#include <net/netlink.h>
#include "aicwf_txrxif.h"
#include "aicwf_config.h"
#include "aicwf_main.h"
#include "aicwf_sdio.h"
#include "aicwf_compat_8800d80.h"
#include "aicwf_chip_ops.h"

#define RW_DRV_DESCRIPTION "RivieraWaves 11nac driver for Linux cfg80211"
#define RW_DRV_COPYRIGHT   "Copyright(c) 2015-2017 RivieraWaves"
#define RW_DRV_AUTHOR      "RivieraWaves S.A.S"

#define AICWF_HT_CAPABILITIES								\
	{										\
		.ht_supported = true,							\
		.cap = 0,								\
		.ampdu_factor = IEEE80211_HT_MAX_AMPDU_64K,				\
		.ampdu_density = IEEE80211_HT_MPDU_DENSITY_16,				\
		.mcs =									\
		{									\
			.rx_mask =							\
				{							\
					0xff,						\
					0,						\
					0,						\
					0,						\
					0,						\
					0,						\
					0,						\
					0,						\
					0,						\
					0,						\
				},							\
			.rx_highest = cpu_to_le16(65),					\
			.tx_params = IEEE80211_HT_MCS_TX_DEFINED,			\
		},									\
	}

#define AICWF_VHT_CAPABILITIES									\
	{											\
		.vht_supported = false,								\
		.cap = (7 << IEEE80211_VHT_CAP_MAX_A_MPDU_LENGTH_EXPONENT_SHIFT),		\
		.vht_mcs = {									\
			.rx_mcs_map = cpu_to_le16(IEEE80211_VHT_MCS_SUPPORT_0_9 << 0 |		\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 2 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 4 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 6 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 8 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 10 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 12 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 14),	\
			.tx_mcs_map = cpu_to_le16(IEEE80211_VHT_MCS_SUPPORT_0_9 << 0 |		\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 2 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 4 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 6 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 8 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 10 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 12 |	\
						  IEEE80211_VHT_MCS_NOT_SUPPORTED << 14),	\
		}										\
	}

#define AICWF_HE_CAPABILITIES									\
	{											\
		.has_he = false,								\
		.he_cap_elem = {								\
				.mac_cap_info[0] = 0,						\
				.mac_cap_info[1] = 0,						\
				.mac_cap_info[2] = 0,						\
				.mac_cap_info[3] = 0,						\
				.mac_cap_info[4] = 0,						\
				.mac_cap_info[5] = 0,						\
				.phy_cap_info[0] = 0,						\
				.phy_cap_info[1] = 0,						\
				.phy_cap_info[2] = 0,						\
				.phy_cap_info[3] = 0,						\
				.phy_cap_info[4] = 0,						\
				.phy_cap_info[5] = 0,						\
				.phy_cap_info[6] = 0,						\
				.phy_cap_info[7] = 0,						\
				.phy_cap_info[8] = 0,						\
				.phy_cap_info[9] = 0,						\
				.phy_cap_info[10] = 0,						\
			},									\
		.he_mcs_nss_supp = {								\
				.rx_mcs_80 = cpu_to_le16(0xfffa),				\
				.tx_mcs_80 = cpu_to_le16(0xfffa),				\
				.rx_mcs_160 = cpu_to_le16(0xffff),				\
				.tx_mcs_160 = cpu_to_le16(0xffff),				\
				.rx_mcs_80p80 = cpu_to_le16(0xffff),				\
				.tx_mcs_80p80 = cpu_to_le16(0xffff),				\
			},									\
		.ppe_thres = {0x08, 0x1c, 0x07},						\
	}

#define RATE(_bitrate, _hw_rate, _flags)							\
	{											\
		.bitrate = (_bitrate),								\
		.flags = (_flags),								\
		.hw_value = (_hw_rate),								\
	}

#define CHAN(_freq)										\
	{											\
		.center_freq = (_freq), .max_power = 30, /* FIXME */				\
	}

static struct ieee80211_rate aicwf_ratetable[] = {
	RATE(10, 0x00, 0),
	RATE(20, 0x01, IEEE80211_RATE_SHORT_PREAMBLE),
	RATE(55, 0x02, IEEE80211_RATE_SHORT_PREAMBLE),
	RATE(110, 0x03, IEEE80211_RATE_SHORT_PREAMBLE),
	RATE(60, 0x04, 0),
	RATE(90, 0x05, 0),
	RATE(120, 0x06, 0),
	RATE(180, 0x07, 0),
	RATE(240, 0x08, 0),
	RATE(360, 0x09, 0),
	RATE(480, 0x0A, 0),
	RATE(540, 0x0B, 0),
};

/* The channels indexes here are not used anymore */
static struct ieee80211_channel aicwf_2ghz_channels[] = {
	CHAN(2412),
	CHAN(2417),
	CHAN(2422),
	CHAN(2427),
	CHAN(2432),
	CHAN(2437),
	CHAN(2442),
	CHAN(2447),
	CHAN(2452),
	CHAN(2457),
	CHAN(2462),
	CHAN(2467),
	CHAN(2472),
	CHAN(2484),
};

static struct ieee80211_channel aicwf_5ghz_channels[] = {
	CHAN(5180), /* 36 -   20MHz */
	CHAN(5200), /* 40 -   20MHz */
	CHAN(5220), /* 44 -   20MHz */
	CHAN(5240), /* 48 -   20MHz */
	CHAN(5260), /* 52 -   20MHz */
	CHAN(5280), /* 56 -   20MHz */
	CHAN(5300), /* 60 -   20MHz */
	CHAN(5320), /* 64 -   20MHz */
	CHAN(5500), /* 100 -  20MHz */
	CHAN(5520), /* 104 -  20MHz */
	CHAN(5540), /* 108 -  20MHz */
	CHAN(5560), /* 112 -  20MHz */
	CHAN(5580), /* 116 -  20MHz */
	CHAN(5600), /* 120 -  20MHz */
	CHAN(5620), /* 124 -  20MHz */
	CHAN(5640), /* 128 -  20MHz */
	CHAN(5660), /* 132 -  20MHz */
	CHAN(5680), /* 136 -  20MHz */
	CHAN(5700), /* 140 -  20MHz */
	CHAN(5720), /* 144 -  20MHz */
	CHAN(5745), /* 149 -  20MHz */
	CHAN(5765), /* 153 -  20MHz */
	CHAN(5785), /* 157 -  20MHz */
	CHAN(5805), /* 161 -  20MHz */
	CHAN(5825), /* 165 -  20MHz */
};

static const struct ieee80211_sband_iftype_data aicwf_he_capa[1] = {
	{
		.types_mask = BIT(NL80211_IFTYPE_STATION),
		.he_cap = AICWF_HE_CAPABILITIES,
	},
};

static const struct ieee80211_supported_band aicwf_band_2ghz = {
	.channels = aicwf_2ghz_channels,
	.n_channels = ARRAY_SIZE(aicwf_2ghz_channels),
	.bitrates = aicwf_ratetable,
	.n_bitrates = ARRAY_SIZE(aicwf_ratetable),
	.ht_cap = AICWF_HT_CAPABILITIES,
	.vht_cap = AICWF_VHT_CAPABILITIES,
};

static const struct ieee80211_supported_band aicwf_band_5ghz = {
	.channels = aicwf_5ghz_channels,
	.n_channels = ARRAY_SIZE(aicwf_5ghz_channels),
	.bitrates = &aicwf_ratetable[4],
	.n_bitrates = ARRAY_SIZE(aicwf_ratetable) - 4,
	.ht_cap = AICWF_HT_CAPABILITIES,
	.vht_cap = AICWF_VHT_CAPABILITIES,
};

/* There isn't a lot of sense in it, but you can transmit anything you like */
static const struct ieee80211_txrx_stypes
	aicwf_default_mgmt_stypes[NUM_NL80211_IFTYPES] = {
		[NL80211_IFTYPE_STATION] = {
			.tx = 0xffff,
			.rx = (BIT(IEEE80211_STYPE_ACTION >> 4) |
			       BIT(IEEE80211_STYPE_PROBE_REQ >> 4) |
			       BIT(IEEE80211_STYPE_AUTH >> 4)),
		},
};

static const u32 aicwf_cipher_suites[] = {
	WLAN_CIPHER_SUITE_WEP40,
	WLAN_CIPHER_SUITE_WEP104,
	WLAN_CIPHER_SUITE_TKIP,
	WLAN_CIPHER_SUITE_CCMP,
	WLAN_CIPHER_SUITE_AES_CMAC,
	WLAN_CIPHER_SUITE_SMS4,
};

static const int aicwf_ac2hwq[1][NL80211_NUM_ACS] = {
	{[NL80211_TXQ_Q_VO] = AICWF_HWQ_VO,
	 [NL80211_TXQ_Q_VI] = AICWF_HWQ_VI,
	 [NL80211_TXQ_Q_BE] = AICWF_HWQ_BE,
	 [NL80211_TXQ_Q_BK] = AICWF_HWQ_BK}};

const int aicwf_tid2hwq[IEEE80211_NUM_TIDS] = {
	AICWF_HWQ_BE,
	AICWF_HWQ_BK,
	AICWF_HWQ_BK,
	AICWF_HWQ_BE,
	AICWF_HWQ_VI,
	AICWF_HWQ_VI,
	AICWF_HWQ_VO,
	AICWF_HWQ_VO,
	/* TID_8 is used for management frames */
	AICWF_HWQ_VO,
	/* At the moment, all others TID are mapped to BE */
	AICWF_HWQ_BE,
	AICWF_HWQ_BE,
	AICWF_HWQ_BE,
	AICWF_HWQ_BE,
	AICWF_HWQ_BE,
	AICWF_HWQ_BE,
	AICWF_HWQ_BE,
};

/*
 * helper
 */
struct aicwf_sta *aicwf_get_sta(struct aicwf_hw *aicwf_hw, const u8 *mac_addr)
{
	int i;

	for (i = 0; i < NX_REMOTE_STA_MAX; i++) {
		struct aicwf_sta *sta = &aicwf_hw->sta_table[i];

		if (sta->valid && memcmp(mac_addr, &sta->mac_addr, 6) == 0)
			return sta;
	}
	return NULL;
}

void aicwf_enable_wapi(struct aicwf_hw *aicwf_hw)
{
	aicwf_hw->wiphy->n_cipher_suites++;
	aicwf_hw->wiphy->flags |= WIPHY_FLAG_CONTROL_PORT_PROTOCOL;
}

/*
 * Link channel ctxt to a vif and thus increments count for this context.
 */
void aicwf_chanctx_link(struct aicwf_vif *vif, u8 ch_idx,
			struct cfg80211_chan_def *chandef)
{
	struct aicwf_chanctx *ctxt;

	if (ch_idx >= NX_CHAN_CTXT_CNT) {
		WARN(1, "Invalid channel ctxt id %d", ch_idx);
		return;
	}

	vif->ch_index = ch_idx;
	ctxt = &vif->aicwf_hw->chanctx_table[ch_idx];
	ctxt->count++;

	/* For now chandef is NULL for STATION interface */
	if (chandef && !ctxt->chan_def.chan)
		ctxt->chan_def = *chandef;
}

/*
 * Unlink channel ctxt from a vif and thus decrements count for this context
 */
void aicwf_chanctx_unlink(struct aicwf_vif *vif)
{
	struct aicwf_chanctx *ctxt;

	if (vif->ch_index == AICWF_CH_NOT_SET)
		return;

	ctxt = &vif->aicwf_hw->chanctx_table[vif->ch_index];

	if (ctxt->count == 0)
		WARN(1, "Chan ctxt ref count is already 0");
	else
		ctxt->count--;

	if (ctxt->count == 0) {
		/* set chan to null, so that if this ctxt is relinked to a vif that
		 * don't have channel information, don't use wrong information
		 */
		ctxt->chan_def.chan = NULL;
	}
	vif->ch_index = AICWF_CH_NOT_SET;
}

int aicwf_chanctx_valid(struct aicwf_hw *aicwf_hw, u8 ch_idx)
{
	if (ch_idx >= NX_CHAN_CTXT_CNT ||
	    !aicwf_hw->chanctx_table[ch_idx].chan_def.chan) {
		return 0;
	}

	return 1;
}

/**
 * aicwf_external_auth_enable - Enable external authentication on a vif
 *
 * @vif: VIF on which external authentication must be enabled
 *
 * External authentication requires to start TXQ for unknown STA in
 * order to send auth frame pusehd by user space.
 * Note: It is assumed that fw is on the correct channel.
 */
void aicwf_external_auth_enable(struct aicwf_vif *vif)
{
	vif->sta.external_auth = true;
	aicwf_txq_unk_vif_init(vif);
	aicwf_txq_start(aicwf_txq_vif_get(vif, NX_UNK_TXQ_TYPE), 0);
}

/**
 * aicwf_external_auth_disable - Disable external authentication on a vif
 *
 * @vif: VIF on which external authentication must be disabled
 */
void aicwf_external_auth_disable(struct aicwf_vif *vif)
{
	if (!vif->sta.external_auth)
		return;

	vif->sta.external_auth = false;
	aicwf_txq_unk_vif_deinit(vif);
}

static const char *const s_conn_state[] = {
	"AICWF_DRV_STATUS_DISCONNECTED",
	"AICWF_DRV_STATUS_DISCONNECTING",
	"AICWF_DRV_STATUS_CONNECTING",
	"AICWF_DRV_STATUS_CONNECTED",
	"AICWF_DRV_STATUS_ROAMING",
};

void aicwf_set_conn_state(atomic_t *drv_conn_state, int state)
{
	if ((int)atomic_read(drv_conn_state) != state) {
		pr_debug("drv_conn_state:%p %s --> %s\n",
			 drv_conn_state,
			 s_conn_state[(int)atomic_read(drv_conn_state)],
			 s_conn_state[state]);
		atomic_set(drv_conn_state, state);
	}
}

/*
 * netdev callbacks
 */
/*
 * int (*ndo_open)(struct net_device *dev);
 *     This function is called when network device transistions to the up
 *     state.
 *
 * - Start FW if this is the first interface opened
 * - Add interface at fw level
 */
static int aicwf_open(struct net_device *dev)
{
	struct aicwf_vif *aicwf_vif = netdev_priv(dev);
	struct aicwf_hw *aicwf_hw = aicwf_vif->aicwf_hw;
	struct mm_add_if_cfm add_if_cfm;
	int error = 0;
	u8 aicwf_rx_gain = 0x0E;
	int waiting_counter = 10;

	while (test_bit(AICWF_DEV_STARTED, &aicwf_vif->drv_flags)) {
		msleep(100);
		dev_dbg(&dev->dev, "waiting for aicwf_close\n");
		waiting_counter--;
		if (waiting_counter == 0) {
			dev_err(aicwf_hw->dev, "error waiting for close time out\n");
			break;
		}
	}

	if (READ_ONCE(aicwf_hw->regdom_failed))
		return -EIO;

	/* Check if it is the first opened VIF */
	if (aicwf_hw->vif_started == 0) {
		error = aicwf_send_me_chan_config_req(aicwf_hw);
		if (error)
			return error;

		/* Start the FW */
		error = aicwf_send_start(aicwf_hw);
		if (error)
			return error;

		error = aic_chip_set_rx_gain(aicwf_hw, aicwf_rx_gain);
		if (error)
			return error;

		/* Device is now started */
	}

	set_bit(AICWF_DEV_STARTED, &aicwf_vif->drv_flags);
	aicwf_set_conn_state(&aicwf_vif->drv_conn_state, AICWF_DRV_STATUS_DISCONNECTED);
	dev_dbg(&dev->dev, "aicwf_vif->drv_flags:%d\n",
		(int)aicwf_vif->drv_flags);

	/* Forward the information to the LMAC,
	 * p2p value not used in FMAC configuration, iftype is sufficient
	 */
	error = aicwf_send_add_if(aicwf_hw, aicwf_vif->wdev.address,
				  AICWF_VIF_TYPE(aicwf_vif), false, &add_if_cfm);
	if (error) {
		dev_dbg(&dev->dev, "add if fail\n");
		return error;
	}

	if (add_if_cfm.status != 0) {
		dev_err(aicwf_hw->dev, "add_if: Status Error(%d)\n", add_if_cfm.status);
		return -EIO;
	}

	/* Save the index retrieved from LMAC */
	spin_lock_bh(&aicwf_hw->cb_lock);
	aicwf_vif->vif_index = add_if_cfm.inst_nbr;
	aicwf_vif->up = true;
	aicwf_hw->vif_started++;
	aicwf_hw->vif_table[add_if_cfm.inst_nbr] = aicwf_vif;
	dev_dbg(&dev->dev, "sta create vif in aicwf_hw->vif_table[%d]\n", aicwf_vif->vif_index);
	spin_unlock_bh(&aicwf_hw->cb_lock);

	netif_start_queue(dev);

	return error;
}

bool aicwf_scan_complete(struct aicwf_hw *aicwf_hw, struct wireless_dev *wdev,
			 bool aborted)
{
	struct cfg80211_scan_info info = { .aborted = aborted };
	struct cfg80211_scan_request *request;

	spin_lock_bh(&aicwf_hw->scan_lock);
	request = aicwf_hw->scan_request;
	if (!request || (wdev && request->wdev != wdev)) {
		spin_unlock_bh(&aicwf_hw->scan_lock);
		return false;
	}

	aicwf_hw->scan_request = NULL;
	WRITE_ONCE(aicwf_hw->scanning, 0);
	/* Serialize notification with ndo_stop and release PM before a new scan. */
	cfg80211_scan_done(request, &info);
	aicwf_sdio_scan_activity_put(aicwf_hw);
	spin_unlock_bh(&aicwf_hw->scan_lock);

	return true;
}

static bool aicwf_scan_pending(struct aicwf_hw *aicwf_hw,
			       struct wireless_dev *wdev)
{
	bool pending;

	spin_lock_bh(&aicwf_hw->scan_lock);
	pending = aicwf_hw->scan_request &&
		  aicwf_hw->scan_request->wdev == wdev;
	spin_unlock_bh(&aicwf_hw->scan_lock);

	return pending;
}

/*
 * int (*ndo_stop)(struct net_device *dev);
 *     This function is called when network device transistions to the down
 *     state.
 *
 * - Remove interface at fw level
 * - Reset FW if this is the last interface opened
 */
static int aicwf_close(struct net_device *dev)
{
	struct aicwf_vif *aicwf_vif = netdev_priv(dev);
	struct aicwf_hw *aicwf_hw = aicwf_vif->aicwf_hw;
	int ret;
	struct aicwf_bus *bus_if = NULL;
	struct aic_sdio_dev *sdiodev = NULL;
	int waiting_counter = 20;
	int test_counter = 0;
	bool disconnect;

	test_counter = waiting_counter;
	while (atomic_read(&aicwf_vif->drv_conn_state) == (int)AICWF_DRV_STATUS_DISCONNECTING ||
	       atomic_read(&aicwf_vif->drv_conn_state) == (int)AICWF_DRV_STATUS_CONNECTING) {
		dev_dbg(&dev->dev, "wifi is connecting or disconnecting, waiting 200ms for state to stable\n");
		msleep(200);
		test_counter--;
		if (test_counter == 0) {
			dev_err(aicwf_hw->dev, "connecting or disconnecting, not finish\n");
			break;
		}
	}

	netdev_info(dev, "close\n");

	/* Abort scan request on the vif */
	if (aicwf_scan_complete(aicwf_hw, &aicwf_vif->wdev, true)) {
		ret = aicwf_send_scanu_cancel_req(aicwf_hw, NULL);
		mdelay(35); /* make sure firmware take affect */
		if (ret)
			netdev_warn(dev, "scan cancel failed during close: %d\n", ret);
	}

	if (aicwf_hw->roc_elem && aicwf_hw->roc_elem->wdev == &aicwf_vif->wdev) {
		dev_dbg(&dev->dev, "clear roc\n");
		/* Initialize RoC element pointer to NULL, indicate that RoC can be
		 * started
		 */
		kfree(aicwf_hw->roc_elem);
		aicwf_hw->roc_elem = NULL;
	}

	mutex_lock(&aicwf_vif->conn_mutex);
	aicwf_vif->up = false;
	dev_dbg(&dev->dev, "aicwf_vif[%d] down\n",
		aicwf_vif->vif_index);

	if (netif_carrier_ok(dev)) {
		cfg80211_disconnected(dev, WLAN_REASON_DEAUTH_LEAVING, NULL, 0,
				      true, GFP_ATOMIC);
		netif_tx_stop_all_queues(dev);
		netif_carrier_off(dev);
		usleep_range(1000, 2000);
	}

	mutex_unlock(&aicwf_vif->conn_mutex);

	bus_if = dev_get_drvdata(aicwf_hw->dev);
	if (bus_if)
		sdiodev = bus_if->sdiodev;
	if (sdiodev && sdiodev->bus_if->state != BUS_DOWN_ST) {
		test_counter = waiting_counter;
		mutex_lock(&aicwf_vif->conn_mutex);
		disconnect = atomic_read(&aicwf_vif->drv_conn_state) ==
			     AICWF_DRV_STATUS_CONNECTED;
		if (disconnect)
			aicwf_set_conn_state(&aicwf_vif->drv_conn_state,
					     AICWF_DRV_STATUS_DISCONNECTING);
		mutex_unlock(&aicwf_vif->conn_mutex);
		if (disconnect) {
			aicwf_send_sm_disconnect_req(aicwf_hw, aicwf_vif, 3);
			while (atomic_read(&aicwf_vif->drv_conn_state) ==
			       (int)AICWF_DRV_STATUS_DISCONNECTING) {
				dev_dbg(&dev->dev, "wifi is disconnecting, waiting 100ms for state to stable\n");
				msleep(100);
				test_counter--;
				if (test_counter == 0)
					break;
			}
		}
		aicwf_send_remove_if(aicwf_hw, aicwf_vif->vif_index, false);
	}
	/* Ensure that we won't process disconnect ind */
	spin_lock_bh(&aicwf_hw->cb_lock);

	aicwf_hw->vif_table[aicwf_vif->vif_index] = NULL;

	aicwf_chanctx_unlink(aicwf_vif);

	aicwf_hw->vif_started--;
	spin_unlock_bh(&aicwf_hw->cb_lock);

	if (aicwf_hw->vif_started == 0) {
		/* This also lets both ipc sides remain in sync before resetting */
		if (sdiodev->bus_if->state != BUS_DOWN_ST) {
			ret = aicwf_send_reset(aicwf_hw);
			if (!ret)
				ret = aicwf_send_me_config_req(aicwf_hw);
			if (!ret && !READ_ONCE(aicwf_hw->regdom_failed))
				ret = aicwf_send_me_chan_config_req(aicwf_hw);
			if (ret) {
				WRITE_ONCE(aicwf_hw->regdom_failed, true);
				wiphy_err(aicwf_hw->wiphy,
					  "Failed to restore firmware configuration: %d\n",
					  ret);
			}
		}
	}

	clear_bit(AICWF_DEV_STARTED, &aicwf_vif->drv_flags);
	dev_dbg(&dev->dev, "aicwf_vif->drv_flags:%d\n",
		(int)aicwf_vif->drv_flags);

	return 0;
}

/*
 * struct net_device_stats* (*ndo_get_stats)(struct net_device *dev);
 *	Called when a user wants to get the network device usage
 *	statistics. Drivers must do one of the following:
 *	1. Define @ndo_get_stats64 to fill in a zero-initialised
 *	rtnl_link_stats64 structure passed by the caller.
 *	2. Define @ndo_get_stats to update a net_device_stats structure
 *	(which should normally be dev->stats) and return a pointer to
 *	it. The structure may be changed asynchronously only if each
 *	field is written atomically.
 *	3. Update dev->stats asynchronously and atomically, and define
 *	neither operation.
 */
static struct net_device_stats *aicwf_get_stats(struct net_device *dev)
{
	struct aicwf_vif *vif = netdev_priv(dev);

	return &vif->net_stats;
}

/*
 * u16 (*ndo_select_queue)(struct net_device *dev, struct sk_buff *skb,
 *                         struct net_device *sb_dev);
 *	Called to decide which queue to when device supports multiple
 *	transmit queues.
 */

static u16 aicwf_select_queue(struct net_device *dev,
			      struct sk_buff *skb,
			      struct net_device *sb_dev)
{
	struct aicwf_vif *aicwf_vif = netdev_priv(dev);

	return aicwf_select_txq(aicwf_vif, skb);
}

static int aicwf_set_mac_address(struct net_device *dev, void *addr)
{
	struct aicwf_vif *aicwf_vif = netdev_priv(dev);
	int ret;

	ret = eth_mac_addr(dev, addr);
	if (ret)
		return ret;

	/* aicwf_open() passes this address to the firmware. */
	ether_addr_copy(aicwf_vif->wdev.address, dev->dev_addr);

	return 0;
}

static const struct net_device_ops aicwf_netdev_ops = {
	.ndo_open = aicwf_open,
	.ndo_stop = aicwf_close,
	.ndo_start_xmit = aicwf_start_xmit,
	.ndo_get_stats = aicwf_get_stats,
	.ndo_select_queue = aicwf_select_queue,
	.ndo_set_mac_address = aicwf_set_mac_address,
};

static void aicwf_netdev_setup(struct net_device *dev)
{
	ether_setup(dev);
	dev->priv_flags &= ~IFF_TX_SKB_SHARING;
	dev->netdev_ops = &aicwf_netdev_ops;
	dev->needs_free_netdev = true;
	dev->watchdog_timeo = AICWF_TX_LIFETIME_MS;

	dev->needed_headroom = sizeof(struct aicwf_txhdr) + AICWF_SWTXHDR_ALIGN_SZ;

	dev->hw_features = 0;
}

/*
 * Cfg80211 callbacks (and helper)
 */
static struct aicwf_vif *aicwf_interface_add(struct aicwf_hw *aicwf_hw,
					     const char *name,
					     unsigned char name_assign_type,
					     enum nl80211_iftype type,
					     struct vif_params *params)
{
	struct net_device *ndev;
	struct aicwf_vif *vif;
	int min_idx, max_idx;
	int vif_idx = -1;
	int i;

	if (type != NL80211_IFTYPE_STATION)
		return NULL;

	dev_dbg(aicwf_hw->dev, "%s, %d\n", name, type);
	/* Look for an available VIF */

	min_idx = 0;
	max_idx = NX_VIRT_DEV_MAX;

	for (i = min_idx; i < max_idx; i++) {
		if (aicwf_hw->avail_idx_map & BIT_ULL(i)) {
			vif_idx = i;
			break;
		}
	}
	if (vif_idx < 0)
		return NULL;

	ndev = alloc_netdev_mqs(sizeof(*vif), name, name_assign_type,
				aicwf_netdev_setup, NX_NB_NDEV_TXQ, 1);

	if (!ndev)
		return NULL;

	vif = netdev_priv(ndev);
	mutex_init(&vif->conn_mutex);
	vif->key_has_add = 0;
	ndev->ieee80211_ptr = &vif->wdev;
	vif->wdev.wiphy = aicwf_hw->wiphy;
	vif->aicwf_hw = aicwf_hw;
	vif->ndev = ndev;
	vif->drv_vif_index = vif_idx;
	SET_NETDEV_DEV(ndev, wiphy_dev(vif->wdev.wiphy));
	vif->wdev.netdev = ndev;
	vif->wdev.iftype = type;
	vif->up = false;
	vif->ch_index = AICWF_CH_NOT_SET;
	memset(&vif->net_stats, 0, sizeof(vif->net_stats));

	vif->sta.ap = NULL;
	vif->sta.external_auth = false;

	unsigned char mac_addr[6];

	memcpy(mac_addr, aicwf_hw->wiphy->perm_addr, ETH_ALEN);
	mac_addr[5] ^= vif_idx;
	eth_hw_addr_set(ndev, mac_addr);
	memcpy(vif->wdev.address, mac_addr, ETH_ALEN);

	dev_dbg(aicwf_hw->dev, "interface add:%x %x %x %x %x %x\n", vif->wdev.address[0],
		vif->wdev.address[1], vif->wdev.address[2], vif->wdev.address[3],
		vif->wdev.address[4], vif->wdev.address[5]);

	if (params) {
		vif->use_4addr = params->use_4addr;
		ndev->ieee80211_ptr->use_4addr = params->use_4addr;
	} else {
		vif->use_4addr = false;
	}
	if (cfg80211_register_netdevice(ndev))
		goto err;

	spin_lock_bh(&aicwf_hw->cb_lock);
	list_add_tail(&vif->list, &aicwf_hw->vifs);
	spin_unlock_bh(&aicwf_hw->cb_lock);
	aicwf_hw->avail_idx_map &= ~BIT_ULL(vif_idx);

	return vif;

err:
	free_netdev(ndev);
	return NULL;
}

/*
 * @add_virtual_intf: create a new virtual interface with the given name,
 *	must set the struct wireless_dev's iftype. Beware: You must create
 *	the new netdev in the wiphy's network namespace! Returns the struct
 *	wireless_dev, or an ERR_PTR.
 */
static struct wireless_dev *
aicwf_cfg80211_add_iface(struct wiphy *wiphy, const char *name,
			 unsigned char name_assign_type,
			 enum nl80211_iftype type, struct vif_params *params)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *vif;

	if (type != NL80211_IFTYPE_STATION)
		return ERR_PTR(-EOPNOTSUPP);

	vif = aicwf_interface_add(aicwf_hw, name, name_assign_type, type, params);
	if (!vif)
		return ERR_PTR(-EINVAL);

	return &vif->wdev;
}

/*
 * @del_virtual_intf: remove the virtual interface
 */
static int aicwf_cfg80211_del_iface(struct wiphy *wiphy,
				    struct wireless_dev *wdev)
{
	struct net_device *dev = wdev->netdev;
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *aicwf_vif = container_of(wdev, struct aicwf_vif, wdev);

	dev_dbg(&wiphy->dev, "del_iface: %p, %x\n", wdev, wdev->address[5]);

	netdev_info(dev, "remove interface\n");

	if (dev->reg_state == NETREG_REGISTERED) {
		/* Will call aicwf_close if interface is UP */
		cfg80211_unregister_netdevice(dev);
	}

	spin_lock_bh(&aicwf_hw->cb_lock);
	list_del(&aicwf_vif->list);
	spin_unlock_bh(&aicwf_hw->cb_lock);
	aicwf_hw->avail_idx_map |= BIT_ULL(aicwf_vif->drv_vif_index);
	aicwf_vif->ndev = NULL;

	/* Clear the priv in adapter */
	dev->ieee80211_ptr = NULL;

	return 0;
}

/*
 * @change_virtual_intf: change type/configuration of virtual interface,
 *	keep the struct wireless_dev's iftype updated.
 */
static int aicwf_cfg80211_change_iface(struct wiphy *wiphy,
				       struct net_device *dev,
				       enum nl80211_iftype type,
				       struct vif_params *params)
{
	struct aicwf_vif *vif = netdev_priv(dev);
	struct mm_add_if_cfm add_if_cfm;
	int ret;

	dev_dbg(&wiphy->dev, "change_if: %d to %d, %d, %d", vif->wdev.iftype, type,
		NL80211_IFTYPE_P2P_CLIENT, NL80211_IFTYPE_STATION);

	if (type != NL80211_IFTYPE_STATION)
		return -EOPNOTSUPP;

	dev->type = ARPHRD_ETHER;
	dev->netdev_ops = &aicwf_netdev_ops;

	mutex_lock(&vif->conn_mutex);
	vif->sta.ap = NULL;
	vif->sta.external_auth = false;
	mutex_unlock(&vif->conn_mutex);

	vif->wdev.iftype = type;
	if (params->use_4addr != -1)
		vif->use_4addr = params->use_4addr;

	if (vif->up) {
		/* Abort scan request on the vif */
		if (aicwf_scan_pending(vif->aicwf_hw, &vif->wdev)) {
			ret = aicwf_send_scanu_cancel_req(vif->aicwf_hw, NULL);
			if (ret) {
				dev_err(&wiphy->dev, "scanu_cancel fail\n");
				return ret;
			}
		}
		ret = aicwf_send_remove_if(vif->aicwf_hw, vif->vif_index, false);
		if (ret) {
			dev_dbg(&wiphy->dev, "remove_if fail\n");
			return ret;
		}
		vif->aicwf_hw->vif_table[vif->vif_index] = NULL;
		dev_dbg(&wiphy->dev, "change_if from %d\n", vif->vif_index);
		ret = aicwf_send_add_if(vif->aicwf_hw, vif->wdev.address,
					AICWF_VIF_TYPE(vif), false, &add_if_cfm);
		if (ret) {
			dev_dbg(&wiphy->dev, "add if fail\n");
			return ret;
		}
		if (add_if_cfm.status != 0) {
			dev_dbg(&wiphy->dev, "add if status fail\n");
			return -EIO;
		}

		dev_dbg(&wiphy->dev, "change_if to %d\n", add_if_cfm.inst_nbr);
		/* Save the index retrieved from LMAC */
		spin_lock_bh(&vif->aicwf_hw->cb_lock);
		vif->vif_index = add_if_cfm.inst_nbr;
		vif->aicwf_hw->vif_table[add_if_cfm.inst_nbr] = vif;
		spin_unlock_bh(&vif->aicwf_hw->cb_lock);
	}

	return 0;
}

/*
 * @scan: Request to do a scan. If returning zero, the scan request is given
 *	the driver, and will be valid until passed to cfg80211_scan_done().
 *	For scan results, call cfg80211_inform_bss(); you can call this outside
 *	the scan/scan_done bracket too.
 */
static int aicwf_cfg80211_scan(struct wiphy *wiphy,
			       struct cfg80211_scan_request *request)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *aicwf_vif =
		container_of(request->wdev, struct aicwf_vif, wdev);
	int error;

	if ((int)atomic_read(&aicwf_vif->drv_conn_state) == (int)AICWF_DRV_STATUS_CONNECTING) {
		dev_err(&wiphy->dev, "wifi is connecting, return it\n");
		return -EBUSY;
	}

	if (aicwf_vif->sta.external_auth) {
		dev_err(&wiphy->dev, "scan about: external auth\n");
		return -EBUSY;
	}

	spin_lock_bh(&aicwf_hw->scan_lock);
	if (aicwf_hw->scan_request || !aicwf_sdio_scan_activity_get(aicwf_hw)) {
		spin_unlock_bh(&aicwf_hw->scan_lock);
		return -EBUSY;
	}

	aicwf_hw->scan_request = request;
	WRITE_ONCE(aicwf_hw->scanning, 1);
	spin_unlock_bh(&aicwf_hw->scan_lock);

	error = aicwf_send_scanu_req(aicwf_hw, aicwf_vif, request);
	if (error) {
		spin_lock_bh(&aicwf_hw->scan_lock);
		if (aicwf_hw->scan_request == request) {
			aicwf_hw->scan_request = NULL;
			WRITE_ONCE(aicwf_hw->scanning, 0);
			aicwf_sdio_scan_activity_put(aicwf_hw);
		} else {
			/* A completion already accepted this request; do not reject it. */
			error = 0;
		}
		spin_unlock_bh(&aicwf_hw->scan_lock);
		return error;
	}

	return 0;
}

/*
 * @add_key: add a key with the given parameters. @mac_addr will be %NULL
 *	when adding a group key.
 */
static int aicwf_cfg80211_add_key(struct wiphy *wiphy, struct wireless_dev *wdev,
				  int link_id,
				  u8 key_index, enum nl80211_key_type key_type,
				  const u8 *mac_addr, struct key_params *params)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct net_device *netdev = wdev->netdev;
	struct aicwf_vif *vif = netdev_priv(netdev);
	int i, error = 0;
	struct mm_key_add_cfm key_add_cfm;
	u8 cipher = 0;
	struct aicwf_sta *sta = NULL;
	struct aicwf_key *aicwf_key;

	if (key_type != NL80211_KEYTYPE_GROUP &&
	    key_type != NL80211_KEYTYPE_PAIRWISE)
		return -EOPNOTSUPP;

	if (mac_addr) {
		sta = aicwf_get_sta(aicwf_hw, mac_addr);
		if (!sta)
			return -EINVAL;
		aicwf_key = &sta->key;
		vif->sta.paired_cipher_type = params->cipher;
	} else {
		aicwf_key = &vif->key[key_index];
		vif->key_has_add = 1;
		vif->sta.group_cipher_type = params->cipher;
	}

	/* Retrieve the cipher suite selector */
	switch (params->cipher) {
	case WLAN_CIPHER_SUITE_WEP40:
		cipher = MAC_CIPHER_WEP40;
		break;
	case WLAN_CIPHER_SUITE_WEP104:
		cipher = MAC_CIPHER_WEP104;
		break;
	case WLAN_CIPHER_SUITE_TKIP:
		cipher = MAC_CIPHER_TKIP;
		break;
	case WLAN_CIPHER_SUITE_CCMP:
		cipher = MAC_CIPHER_CCMP;
		break;
	case WLAN_CIPHER_SUITE_AES_CMAC:
		cipher = MAC_CIPHER_BIP_CMAC_128;
		break;
	case WLAN_CIPHER_SUITE_SMS4: {
		/* Need to reverse key order */
		u8 tmp, *key = (u8 *)params->key;

		cipher = MAC_CIPHER_WPI_SMS4;
		for (i = 0; i < WPI_SUBKEY_LEN / 2; i++) {
			tmp = key[i];
			key[i] = key[WPI_SUBKEY_LEN - 1 - i];
			key[WPI_SUBKEY_LEN - 1 - i] = tmp;
		}
		for (i = 0; i < WPI_SUBKEY_LEN / 2; i++) {
			tmp = key[i + WPI_SUBKEY_LEN];
			key[i + WPI_SUBKEY_LEN] = key[WPI_KEY_LEN - 1 - i];
			key[WPI_KEY_LEN - 1 - i] = tmp;
		}
		break;
	}
	default:
		return -EINVAL;
	}

	vif->key_flag = false;
	error = aicwf_send_key_add(aicwf_hw, vif->vif_index,
				   (sta ? sta->sta_idx : 0xFF),
				   key_type == NL80211_KEYTYPE_PAIRWISE,
				   (u8 *)params->key, params->key_len,
				   key_index, cipher, &key_add_cfm);
	if (error)
		return error;

	if (key_add_cfm.status != 0) {
		dev_err(&wiphy->dev, "key_add: Status Error(%d)\n", key_add_cfm.status);
		return -EIO;
	}

	/* Save the index retrieved from LMAC */
	aicwf_key->hw_idx = key_add_cfm.hw_key_idx;

	return 0;
}

/*
 * @get_key: get information about the key with the given parameters.
 *	@mac_addr will be %NULL when requesting information for a group
 *	key. All pointers given to the @callback function need not be valid
 *	after it returns. This function should return an error if it is
 *	not possible to retrieve the key, -ENOENT if it doesn't exist.
 *
 */
static int aicwf_cfg80211_get_key(struct wiphy *wiphy, struct wireless_dev *wdev,
				  int link_id,
				  u8 key_index, enum nl80211_key_type key_type,
				  const u8 *mac_addr, void *cookie,
				  void (*callback)(void *cookie, struct key_params *))
{
	return -1;
}

/*
 * @del_key: remove a key given the @mac_addr (%NULL for a group key)
 *	and @key_index, return -ENOENT if the key doesn't exist.
 */
static int aicwf_cfg80211_del_key(struct wiphy *wiphy, struct wireless_dev *wdev,
				  int link_id,
				  u8 key_index, enum nl80211_key_type key_type,
				  const u8 *mac_addr)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct net_device *netdev = wdev->netdev;
	struct aicwf_vif *vif = netdev_priv(netdev);
	int error;
	struct aicwf_sta *sta = NULL;
	struct aicwf_key *aicwf_key;

	if (!vif->key_flag)
		return 0;

	if (mac_addr) {
		sta = aicwf_get_sta(aicwf_hw, mac_addr);
		if (!sta)
			return -EINVAL;
		aicwf_key = &sta->key;
		vif->sta.paired_cipher_type = 0xff;
	} else {
		aicwf_key = &vif->key[key_index];
		vif->key_has_add = 0;
		vif->sta.group_cipher_type = 0xff;
	}

	error = aicwf_send_key_del(aicwf_hw, aicwf_key->hw_idx);

	aicwf_key->hw_idx = 0;
	return error;
}

/*
 * @set_default_key: set the default key on an interface
 */
static int aicwf_cfg80211_set_default_key(struct wiphy *wiphy,
					  struct net_device *netdev,
					  int link_id,
					  u8 key_index, bool unicast,
					  bool multicast)
{
	return 0;
}

/*
 * @set_default_mgmt_key: set the default management frame key on an interface
 */
static int aicwf_cfg80211_set_default_mgmt_key(struct wiphy *wiphy,
					       struct wireless_dev *wdev,
					       int link_id,
					       u8 key_index)
{
	return 0;
}

/*
 * @connect: Connect to the ESS with the specified parameters. When connected,
 *	call cfg80211_connect_result() with status code %WLAN_STATUS_SUCCESS.
 *	If the connection fails for some reason, call cfg80211_connect_result()
 *	with the status from the AP.
 *	(invoked with the wireless_dev mutex held)
 */
static int aicwf_cfg80211_connect(struct wiphy *wiphy, struct net_device *dev,
				  struct cfg80211_connect_params *sme)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *aicwf_vif = netdev_priv(dev);
	struct sm_connect_cfm sm_connect_cfm = { .status = CO_FAIL };
	typeof(aicwf_vif->sta) old_sta;
	enum nl80211_auth_type old_auth_type;
	bool old_wep_enabled, old_wep_auth_err;
	int old_state, pending_state;
	int error;
	bool is_wep = sme->crypto.cipher_group == WLAN_CIPHER_SUITE_WEP40 ||
		      sme->crypto.cipher_group == WLAN_CIPHER_SUITE_WEP104 ||
		      (sme->crypto.n_ciphers_pairwise &&
		       (sme->crypto.ciphers_pairwise[0] == WLAN_CIPHER_SUITE_WEP40 ||
			sme->crypto.ciphers_pairwise[0] == WLAN_CIPHER_SUITE_WEP104));

	if (sme->auth_type == NL80211_AUTHTYPE_SAE &&
	    !(sme->flags & CONNECT_REQ_EXTERNAL_AUTH_SUPPORT))
		return -EINVAL;

	mutex_lock(&aicwf_vif->conn_mutex);
	old_state = atomic_read(&aicwf_vif->drv_conn_state);
	if (old_state != AICWF_DRV_STATUS_DISCONNECTED &&
	    old_state != AICWF_DRV_STATUS_CONNECTED) {
		mutex_unlock(&aicwf_vif->conn_mutex);
		return -EBUSY;
	}

	old_sta = aicwf_vif->sta;
	old_wep_enabled = aicwf_vif->wep_enabled;
	old_wep_auth_err = aicwf_vif->wep_auth_err;
	old_auth_type = aicwf_vif->last_auth_type;
	aicwf_vif->connect_result_reported = false;
	aicwf_vif->sta.is_roam = old_state == AICWF_DRV_STATUS_CONNECTED;
	pending_state = aicwf_vif->sta.is_roam ? AICWF_DRV_STATUS_ROAMING :
					       AICWF_DRV_STATUS_CONNECTING;
	aicwf_set_conn_state(&aicwf_vif->drv_conn_state, pending_state);

	if (is_wep) {
		if (sme->auth_type == NL80211_AUTHTYPE_AUTOMATIC) {
			if (aicwf_vif->wep_enabled && aicwf_vif->wep_auth_err) {
				if (aicwf_vif->last_auth_type == NL80211_AUTHTYPE_SHARED_KEY)
					sme->auth_type = NL80211_AUTHTYPE_OPEN_SYSTEM;
				else
					sme->auth_type = NL80211_AUTHTYPE_SHARED_KEY;
			} else {
				if (aicwf_vif->wep_enabled && !aicwf_vif->wep_auth_err)
					sme->auth_type = aicwf_vif->last_auth_type;
				else
					sme->auth_type = NL80211_AUTHTYPE_SHARED_KEY;
			}
			dev_dbg(&wiphy->dev, "auto: use sme->auth_type = %d\n",
				sme->auth_type);
		} else {
			if (aicwf_vif->wep_enabled && aicwf_vif->wep_auth_err &&
			    sme->auth_type == aicwf_vif->last_auth_type) {
				if (sme->auth_type == NL80211_AUTHTYPE_SHARED_KEY) {
					sme->auth_type = NL80211_AUTHTYPE_OPEN_SYSTEM;
					dev_dbg(&wiphy->dev, "start connect, auth_type changed, shared --> open\n");
				} else if (sme->auth_type == NL80211_AUTHTYPE_OPEN_SYSTEM) {
					sme->auth_type = NL80211_AUTHTYPE_SHARED_KEY;
					dev_dbg(&wiphy->dev, "start connect, auth_type changed, open --> shared\n");
				}
			}
		}
	}

	mutex_unlock(&aicwf_vif->conn_mutex);

	/* For SHARED-KEY authentication, must install key first. */
	if (sme->auth_type == NL80211_AUTHTYPE_SHARED_KEY && sme->key) {
		struct key_params key_params = {
			.key = sme->key,
			.key_len = sme->key_len,
			.cipher = sme->crypto.cipher_group,
		};

		error = aicwf_cfg80211_add_key(wiphy, &aicwf_vif->wdev, 0,
					       sme->key_idx, NL80211_KEYTYPE_GROUP,
					       NULL, &key_params);
		if (error)
			goto rollback;
	}

	/* The helper releases conn_mutex before waiting for the confirmation. */
	error = aicwf_send_sm_connect_req(aicwf_hw, aicwf_vif, sme, &sm_connect_cfm);
	if (error)
		goto rollback;

	switch (sm_connect_cfm.status) {
	case CO_OK:
		return 0;
	case CO_BUSY:
		error = -EINPROGRESS;
		break;
	case CO_OP_IN_PROGRESS:
		error = -EALREADY;
		break;
	default:
		error = -EIO;
		break;
	}

rollback:
	mutex_lock(&aicwf_vif->conn_mutex);
	/* An indication may have completed the request before the CFM failed. */
	if (aicwf_vif->connect_result_reported) {
		error = 0;
		goto unlock;
	}
	if (atomic_read(&aicwf_vif->drv_conn_state) != pending_state)
		goto unlock;

	if (old_state == AICWF_DRV_STATUS_CONNECTED && old_sta.ap &&
	    aicwf_vif->sta.ap == old_sta.ap && old_sta.ap->valid) {
		/* Restore only the connection parameters changed by this request. */
		memcpy(aicwf_vif->sta.ssid, old_sta.ssid, sizeof(old_sta.ssid));
		aicwf_vif->sta.ssid_len = old_sta.ssid_len;
		ether_addr_copy(aicwf_vif->sta.bssid, old_sta.bssid);
		aicwf_vif->sta.auth_type = old_sta.auth_type;
		aicwf_vif->sta.paired_cipher_type = old_sta.paired_cipher_type;
		aicwf_vif->sta.group_cipher_type = old_sta.group_cipher_type;
		aicwf_vif->wep_enabled = old_wep_enabled;
		aicwf_vif->wep_auth_err = old_wep_auth_err;
		aicwf_vif->last_auth_type = old_auth_type;
		aicwf_set_conn_state(&aicwf_vif->drv_conn_state,
				     AICWF_DRV_STATUS_CONNECTED);
	} else {
		aicwf_set_conn_state(&aicwf_vif->drv_conn_state,
				     AICWF_DRV_STATUS_DISCONNECTED);
		aicwf_external_auth_disable(aicwf_vif);
		/* The old AP may already have been removed during reassociation. */
		if (old_state == AICWF_DRV_STATUS_CONNECTED && aicwf_vif->up)
			cfg80211_disconnected(dev, WLAN_REASON_UNSPECIFIED,
					      NULL, 0, true, GFP_KERNEL);
	}
	aicwf_vif->sta.is_roam = false;
unlock:
	mutex_unlock(&aicwf_vif->conn_mutex);
	return error;
}

/*
 * @disconnect: Disconnect from the BSS/ESS.
 *	(invoked with the wireless_dev mutex held)
 */
static int aicwf_cfg80211_disconnect(struct wiphy *wiphy, struct net_device *dev,
				     u16 reason_code)
{
	int ret = 0;
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *aicwf_vif = netdev_priv(dev);

	dev_dbg(&wiphy->dev, "drv_vif_index:%d disconnect reason:%d\n",
		aicwf_vif->drv_vif_index, reason_code);

	mutex_lock(&aicwf_vif->conn_mutex);
	if (atomic_read(&aicwf_vif->drv_conn_state) == AICWF_DRV_STATUS_DISCONNECTED) {
		dev_err(&wiphy->dev, "this\n");
		WARN_ON(1);
		mutex_unlock(&aicwf_vif->conn_mutex);
		return -EBUSY;
	}

	if (atomic_read(&aicwf_vif->drv_conn_state) == AICWF_DRV_STATUS_DISCONNECTING) {
		dev_err(&wiphy->dev, "wifi is disconnecting, return it:%d\n", reason_code);
		mutex_unlock(&aicwf_vif->conn_mutex);
		return -EBUSY;
	}

	if (atomic_read(&aicwf_vif->drv_conn_state) == AICWF_DRV_STATUS_CONNECTED ||
	    atomic_read(&aicwf_vif->drv_conn_state) == AICWF_DRV_STATUS_CONNECTING ||
	    atomic_read(&aicwf_vif->drv_conn_state) == AICWF_DRV_STATUS_ROAMING) {
		aicwf_set_conn_state(&aicwf_vif->drv_conn_state, AICWF_DRV_STATUS_DISCONNECTING);
		aicwf_vif->key_flag = true;
		mutex_unlock(&aicwf_vif->conn_mutex);
		ret = aicwf_send_sm_disconnect_req(aicwf_hw, aicwf_vif, reason_code);
		if (aicwf_hw->sdiodev->bus_if->state == BUS_DOWN_ST) {
			dev_dbg(&wiphy->dev, "bus is down %d\n", ret);
			mutex_lock(&aicwf_vif->conn_mutex);
			aicwf_set_conn_state(&aicwf_vif->drv_conn_state,
					     AICWF_DRV_STATUS_DISCONNECTED);
			mutex_unlock(&aicwf_vif->conn_mutex);
		}
		return ret;
	}

	mutex_unlock(&aicwf_vif->conn_mutex);
	return 0;
}

/*
 * @external_auth: indicates result of offloaded authentication processing from
 *     user space
 */
static int
aicwf_cfg80211_external_auth(struct wiphy *wiphy, struct net_device *dev,
			     struct cfg80211_external_auth_params *params)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *aicwf_vif = netdev_priv(dev);

	mutex_lock(&aicwf_vif->conn_mutex);
	if (!aicwf_vif->sta.external_auth) {
		mutex_unlock(&aicwf_vif->conn_mutex);
		return -EINVAL;
	}

	aicwf_external_auth_disable(aicwf_vif);
	mutex_unlock(&aicwf_vif->conn_mutex);
	return aicwf_send_sm_external_auth_required_rsp(aicwf_hw, aicwf_vif,
						       params->status);
}

/*
 * @change_station: Modify a given station. Note that flags changes are not much
 *	validated in cfg80211, in particular the auth/assoc/authorized flags
 *	might come to the driver in invalid combinations -- make sure to check
 *	them, also against the existing state! Drivers must call
 *	cfg80211_check_station_change() to validate the information.
 */
static int __maybe_unused aicwf_cfg80211_change_station(struct wiphy *wiphy,
							struct wireless_dev *wdev,
							const u8 *mac,
							struct station_parameters *params)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_sta *sta;

	if (params->sta_flags_set & BIT(NL80211_STA_FLAG_TDLS_PEER))
		return -EOPNOTSUPP;

	sta = aicwf_get_sta(aicwf_hw, mac);
	if (!sta)
		return -EINVAL;

	if (params->sta_flags_mask & BIT(NL80211_STA_FLAG_AUTHORIZED))
		aicwf_send_me_set_control_port_req
		(aicwf_hw,
		 (params->sta_flags_set & BIT(NL80211_STA_FLAG_AUTHORIZED)) != 0,
		 sta->sta_idx);

	return 0;
}

/*
 * @set_wiphy_params: Notify that wiphy parameters have changed;
 *	@changed bitfield (see &enum wiphy_params_flags) describes which values
 *	have changed. The actual parameter values are available in
 *	struct wiphy. If returning an error, no value should be changed.
 */
static int aicwf_cfg80211_set_wiphy_params(struct wiphy *wiphy, int radio_idx,
					   u32 changed)
{
	return 0;
}

/*
 * @set_tx_power: set the transmit power according to the parameters,
 *	the power passed is in mBm, to get dBm use MBM_TO_DBM(). The
 *	wdev may be %NULL if power was set for the wiphy, and will
 *	always be %NULL unless the driver supports per-vif TX power
 *	(as advertised by the nl80211 feature flag.)
 */
static int aicwf_cfg80211_set_tx_power(struct wiphy *wiphy,
				       struct wireless_dev *wdev,
				       int radio_idx,
				       enum nl80211_tx_power_setting type,
				       int mbm)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *vif;
	int limit, ret;

	if (READ_ONCE(aicwf_hw->regdom_failed))
		return -EIO;

	switch (type) {
	case NL80211_TX_POWER_AUTOMATIC:
		limit = S8_MAX;
		break;
	case NL80211_TX_POWER_LIMITED:
		if (mbm < DBM_TO_MBM(S8_MIN) || mbm >= DBM_TO_MBM(S8_MAX))
			return -ERANGE;
		/* Round down so the firmware never exceeds the requested limit. */
		limit = mbm < 0 ? -DIV_ROUND_UP(-mbm, 100) : MBM_TO_DBM(mbm);
		break;
	case NL80211_TX_POWER_FIXED:
		/* The per-channel firmware interface only specifies upper limits. */
		return -EOPNOTSUPP;
	default:
		return -EINVAL;
	}

	WRITE_ONCE(aicwf_hw->tx_power_limit, limit);
	ret = aicwf_send_me_chan_config_req(aicwf_hw);
	if (ret) {
		list_for_each_entry(vif, &aicwf_hw->vifs, list) {
			if (vif->up)
				cfg80211_stop_iface(wiphy, &vif->wdev, GFP_KERNEL);
		}
	}
	return ret;
}

static int aicwf_cfg80211_set_txq_params(struct wiphy *wiphy,
					 struct net_device *dev,
					 struct ieee80211_txq_params *params)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *aicwf_vif = netdev_priv(dev);
	u8 hw_queue, aifs, cwmin, cwmax;
	u32 param;

	hw_queue = aicwf_ac2hwq[0][params->ac];

	aifs = params->aifs;
	cwmin = fls(params->cwmin);
	cwmax = fls(params->cwmax);

	/* Store queue information in general structure */
	param = (u32)(aifs << 0);
	param |= (u32)(cwmin << 4);
	param |= (u32)(cwmax << 8);
	param |= (u32)(params->txop) << 12;

	/* Send the MM_SET_EDCA_REQ message to the FW */
	return aicwf_send_set_edca(aicwf_hw, hw_queue, param, false,
				  aicwf_vif->vif_index);
}

/*
 * @remain_on_channel: Request the driver to remain awake on the specified
 *	channel for the specified duration to complete an off-channel
 *	operation (e.g., public action frame exchange). When the driver is
 *	ready on the requested channel, it must indicate this with an event
 *	notification by calling cfg80211_ready_on_channel().
 */
static int aicwf_cfg80211_remain_on_channel_(struct wiphy *wiphy,
					     struct wireless_dev *wdev,
					     struct ieee80211_channel *chan,
					     unsigned int duration, u64 cookie,
					     bool mgmt_roc_flag)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *aicwf_vif = container_of(wdev, struct aicwf_vif, wdev);
	struct aicwf_roc_elem *roc_elem;
	struct mm_remain_on_channel_cfm roc_cfm;
	int error;

	/* Check that no other RoC procedure has been launched */
	if (aicwf_hw->roc_elem) {
		usleep_range(2000, 4000);
		if (aicwf_hw->roc_elem) {
			dev_dbg(&wiphy->dev, "remain_on_channel fail\n");
			return -EBUSY;
		}
	}

	dev_dbg(&wiphy->dev, "remain: vif %d\n", aicwf_vif->vif_index);
	/* Allocate a temporary RoC element */
	roc_elem = kmalloc_obj(*roc_elem, GFP_KERNEL);

	/* Verify that element has well been allocated */
	if (!roc_elem)
		return -ENOMEM;

	/* Initialize the RoC information element */
	roc_elem->wdev = wdev;
	roc_elem->chan = chan;
	roc_elem->duration = duration;
	roc_elem->cookie = cookie;
	roc_elem->mgmt_roc = mgmt_roc_flag;
	roc_elem->on_chan = false;

	/* Initialize the OFFCHAN TX queue to allow off-channel transmissions */
	aicwf_txq_offchan_init(aicwf_vif);

	/* Forward the information to the FMAC */
	aicwf_hw->roc_elem = roc_elem;
	error = aicwf_send_roc(aicwf_hw, aicwf_vif, chan, duration, &roc_cfm);

	/* If no error, keep all the information for handling of end of procedure */
	if (error == 0) {
		if (roc_cfm.status) {
			/* failed to roc */
			aicwf_hw->roc_elem = NULL;
			kfree(roc_elem);
			aicwf_txq_offchan_deinit(aicwf_vif);
			return -EBUSY;
		}
	} else {
		/* Free the allocated element */
		aicwf_hw->roc_elem = NULL;
		kfree(roc_elem);
		aicwf_txq_offchan_deinit(aicwf_vif);
	}

	return error;
}

static int aicwf_cfg80211_remain_on_channel(struct wiphy *wiphy,
					    struct wireless_dev *wdev,
					    struct ieee80211_channel *chan,
					    unsigned int duration, u64 cookie,
					    const u8 *rx_addr)
{
	return aicwf_cfg80211_remain_on_channel_(wiphy, wdev, chan,
						duration, cookie, false);
}

/*
 * @cancel_remain_on_channel: Cancel an on-going remain-on-channel operation.
 *	This allows the operation to be terminated prior to timeout based on
 *	the duration value.
 */
static int aicwf_cfg80211_cancel_remain_on_channel(struct wiphy *wiphy,
						   struct wireless_dev *wdev,
						   u64 cookie)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);

	/* Check if a RoC procedure is pending */
	if (!aicwf_hw->roc_elem)
		return 0;

	/* Forward the information to the FMAC */
	return aicwf_send_cancel_roc(aicwf_hw);
}

static bool IS_2P4GHZ(int freq)
{
	return (freq >= 2412 && freq <= 2484);
}

static bool IS_5GHZ(int freq)
{
	return (freq >= 4000 && freq <= 5895);
}

#define DEFAULT_NOISE_FLOOR_2GHZ (-89)
#define DEFAULT_NOISE_FLOOR_5GHZ (-92)

/*
 * @dump_survey: get site survey information.
 */
static int aicwf_cfg80211_dump_survey(struct wiphy *wiphy,
				      struct net_device *netdev, int idx,
				      struct survey_info *info)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct ieee80211_supported_band *sband;
	struct aicwf_survey_info *aicwf_survey;

	if (idx >= ARRAY_SIZE(aicwf_hw->survey))
		return -ENOENT;

	aicwf_survey = &aicwf_hw->survey[idx];

	/* Check if provided index matches with a supported 2.4GHz channel */
	sband = wiphy->bands[NL80211_BAND_2GHZ];
	if (sband && idx >= sband->n_channels) {
		idx -= sband->n_channels;
		sband = NULL;
	}

	if (aicwf_hw->band_5g_support) {
		if (!sband) {
			/* Check if provided index matches with a supported 5GHz channel */
			sband = wiphy->bands[NL80211_BAND_5GHZ];

			if (!sband || idx >= sband->n_channels)
				return -ENOENT;
		}
	} else {
		if (!sband || idx >= sband->n_channels)
			return -ENOENT;
	}

	/* Fill the survey */
	info->channel = &sband->channels[idx];
	info->filled = aicwf_survey->filled;

	if (aicwf_survey->filled != 0) {
		info->time = (u64)aicwf_survey->chan_time_ms;
		info->time_busy = (u64)aicwf_survey->chan_time_busy_ms;
		info->noise =
			((IS_2P4GHZ(info->channel->center_freq)) ? DEFAULT_NOISE_FLOOR_2GHZ
			 : (IS_5GHZ(info->channel->center_freq))
				 ? DEFAULT_NOISE_FLOOR_5GHZ
				 : DEFAULT_NOISE_FLOOR_5GHZ);

		/* Set the survey report as not used */
		if (info->noise == 0)
			aicwf_survey->filled = 0;
		else
			aicwf_survey->filled |= SURVEY_INFO_NOISE_DBM;
	}

	return 0;
}

/*
 * @get_channel: Get the current operating channel for the virtual interface.
 */
static int aicwf_cfg80211_get_channel(struct wiphy *wiphy,
				      struct wireless_dev *wdev,
				      unsigned int link_id,
				      struct cfg80211_chan_def *chandef)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *aicwf_vif = container_of(wdev, struct aicwf_vif, wdev);
	struct aicwf_chanctx *ctxt;

	if (!aicwf_vif->up)
		return -ENODATA;

	/* Check if channel context is valid */
	if (!aicwf_chanctx_valid(aicwf_hw, aicwf_vif->ch_index))
		return -ENODATA;

	ctxt = &aicwf_hw->chanctx_table[aicwf_vif->ch_index];
	*chandef = ctxt->chan_def;
	return 0;
}

/*
 * @mgmt_tx: Transmit a management frame.
 */

static int aicwf_cfg80211_mgmt_tx(struct wiphy *wiphy, struct wireless_dev *wdev,
				  struct cfg80211_mgmt_tx_params *params,
				  u64 cookie)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *aicwf_vif =
		container_of(wdev, struct aicwf_vif, wdev);
	struct aicwf_sta *aicwf_sta;
	struct ieee80211_channel *channel = params->chan;
	const u8 *buf = params->buf;
	struct ieee80211_mgmt *mgmt = (void *)buf;
	bool offchan = false;

	/* Get STA on which management frame has to be sent */
	aicwf_sta = aicwf_vif->sta.ap;

	if (aicwf_sta)
		goto send_frame;

	/* Not an AP interface sending frame to unknown STA:
	 * This is allowed for external authetication
	 */
	if (aicwf_vif->sta.external_auth && ieee80211_is_auth(mgmt->frame_control))
		goto send_frame;

	/* Otherwise ROC is needed */
	if (!channel) {
		dev_dbg(&wiphy->dev, "mgmt_tx fail since channel\n");
		return -EINVAL;
	}

	/* Check that a RoC is already pending */
	if (aicwf_hw->roc_elem) {
		/* Get VIF used for current ROC */
		struct aicwf_vif *aicwf_roc_vif =
			container_of(aicwf_hw->roc_elem->wdev, struct aicwf_vif,
				     wdev);

		/* Check if RoC channel is the same than the required one */
		if (aicwf_hw->roc_elem->chan->center_freq != channel->center_freq ||
		    aicwf_vif->vif_index != aicwf_roc_vif->vif_index) {
			dev_dbg(&wiphy->dev, "mgmt rx chan invalid: %d, %d",
				aicwf_hw->roc_elem->chan->center_freq, channel->center_freq);
			return -EINVAL;
		}
	} else {
		int error;

		dev_dbg(&wiphy->dev, "mgmt rx remain on chan\n");

		/* Start a ROC procedure for 30ms */
		error = aicwf_cfg80211_remain_on_channel_(wiphy, wdev, channel, 30,
							  cookie, true);
		if (error) {
			dev_dbg(&wiphy->dev, "mgmt rx chan err\n");
			return error;
		}
	}
	offchan = true;

send_frame:
	return aicwf_start_mgmt_xmit(aicwf_vif, aicwf_sta, params, offchan, cookie);
}

/*
 * @update_ft_ies: Provide updated Fast BSS Transition information to the
 *	driver. If the SME is in the driver/firmware, this information can be
 *	used in building Authentication and Reassociation Request frames.
 */
static int aicwf_cfg80211_update_ft_ies(struct wiphy *wiphy, struct net_device *dev,
					struct cfg80211_update_ft_ies_params *ftie)
{
	return 0;
}

/*
 * @set_cqm_rssi_config: Configure connection quality monitor RSSI threshold.
 */
static int aicwf_cfg80211_set_cqm_rssi_config(struct wiphy *wiphy,
					      struct net_device *dev,
					      s32 rssi_thold,
					      u32 rssi_hyst)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	struct aicwf_vif *aicwf_vif = netdev_priv(dev);

	return aicwf_send_cfg_rssi_req(aicwf_hw, aicwf_vif->vif_index, rssi_thold,
				      rssi_hyst);
}

static void aicwf_convert_sta_flags(u32 flags, struct station_info *sinfo)
{
	struct nl80211_sta_flag_update *sfu;

	sinfo->filled |= BIT_ULL(NL80211_STA_INFO_STA_FLAGS);
	sfu = &sinfo->sta_flags;
	sfu->mask = BIT(NL80211_STA_FLAG_WME) | BIT(NL80211_STA_FLAG_AUTHORIZED) |
		    BIT(NL80211_STA_FLAG_ASSOCIATED) |
		    BIT(NL80211_STA_FLAG_AUTHENTICATED);

	if (flags == (u32)AICWF_DRV_STATUS_CONNECTED) {
		sfu->set |= (BIT(NL80211_STA_FLAG_WME) | BIT(NL80211_STA_FLAG_AUTHORIZED) |
			     BIT(NL80211_STA_FLAG_ASSOCIATED) |
			     BIT(NL80211_STA_FLAG_AUTHENTICATED));
	}
	sfu->mask |= BIT(NL80211_STA_FLAG_TDLS_PEER);
	sfu->set &= ~BIT(NL80211_STA_FLAG_TDLS_PEER);
}

static void aicwf_fill_bss_param(struct station_info *sinfo,
				 struct aicwf_vif *vif)
{
	u16 capability = 0;

	sinfo->filled |= BIT_ULL(NL80211_STA_INFO_BSS_PARAM);
	sinfo->bss_param.beacon_interval =
		(vif->sta.b_interval > 0) ? vif->sta.b_interval : 100;
	sinfo->bss_param.dtim_period =
		(vif->sta.dtim_peroid > 0) ? vif->sta.dtim_peroid : 1;

	capability = vif->sta.capability;
	if (capability & WLAN_CAPABILITY_SHORT_PREAMBLE)
		sinfo->bss_param.flags |= BSS_PARAM_FLAGS_SHORT_PREAMBLE;
	if (capability & WLAN_CAPABILITY_SHORT_SLOT_TIME)
		sinfo->bss_param.flags |= BSS_PARAM_FLAGS_SHORT_SLOT_TIME;
}

static int aicwf_fill_station_info(struct aicwf_sta *sta, struct aicwf_vif *vif,
				   struct station_info *sinfo)
{
	struct aicwf_sta_stats *stats = &sta->stats;
	struct rx_vector_1 *rx_vect1 = &stats->last_rx.rx_vect1;
	struct aicwf_hw *aicwf_hw = vif->aicwf_hw;
	union aicwf_rate_ctrl_info *rate_info;
	struct mm_get_sta_info_cfm cfm = {};
	int ret;

	ret = aicwf_send_get_sta_info_req(aicwf_hw, sta->sta_idx, &cfm);
	if (ret)
		return ret;
	sinfo->tx_failed = cfm.txfailed;
	rate_info = (union aicwf_rate_ctrl_info *)&cfm.rate_info;

	if (aicwf_hw)
		dev_dbg(aicwf_hw->dev,
			"modTx%d:%d TxIndex:%d ModRx%d:%d RxHTIndex:%d RxVHTIndex:%d RxHEIndex:%d RSSI:%d\n",
			rate_info->bw_tx, rate_info->format_mod_tx,
			rate_info->mcs_index_tx, rx_vect1->ch_bw, rx_vect1->format_mod,
			rx_vect1->ht.mcs, rx_vect1->vht.mcs, rx_vect1->he.mcs,
			(s8)cfm.rssi);

	switch (rate_info->format_mod_tx) {
	case FORMATMOD_NON_HT:
	case FORMATMOD_NON_HT_DUP_OFDM:
		if (rate_info->mcs_index_tx >= ARRAY_SIZE(tx_legrates_lut_rate))
			return -EBADMSG;
		sinfo->txrate.flags = 0;
		sinfo->txrate.legacy = tx_legrates_lut_rate[rate_info->mcs_index_tx];
		break;
	case FORMATMOD_HT_MF:
	case FORMATMOD_HT_GF:
		sinfo->txrate.flags = RATE_INFO_FLAGS_MCS;
		sinfo->txrate.mcs = rate_info->mcs_index_tx;
		break;
	case FORMATMOD_VHT:
		sinfo->txrate.flags = RATE_INFO_FLAGS_VHT_MCS;
		sinfo->txrate.mcs = rate_info->mcs_index_tx;
		break;
	case FORMATMOD_HE_MU:
	case FORMATMOD_HE_SU:
	case FORMATMOD_HE_ER:
		sinfo->txrate.flags = RATE_INFO_FLAGS_HE_MCS;
		sinfo->txrate.mcs = rate_info->mcs_index_tx;
		break;
	default:
		return -EINVAL;
	}
	switch (rate_info->bw_tx) {
	case PHY_CHNL_BW_20:
		sinfo->txrate.bw = RATE_INFO_BW_20;
		break;
	case PHY_CHNL_BW_40:
		sinfo->txrate.bw = RATE_INFO_BW_40;
		break;
	case PHY_CHNL_BW_80:
		sinfo->txrate.bw = RATE_INFO_BW_80;
		break;
	case PHY_CHNL_BW_160:
		sinfo->txrate.bw = RATE_INFO_BW_160;
		break;
	default:
		sinfo->txrate.bw = RATE_INFO_BW_HE_RU;
		break;
	}

	sinfo->txrate.nss = 1;
	sinfo->filled |=
		(BIT_ULL(NL80211_STA_INFO_TX_BITRATE) |
		 BIT_ULL(NL80211_STA_INFO_TX_FAILED));

	sinfo->connected_time =
		jiffies_to_msecs(jiffies - vif->sta.link_time) / 1000;
	sinfo->filled |= BIT_ULL(NL80211_STA_INFO_CONNECTED_TIME);

	sinfo->inactive_time =
		jiffies_to_msecs(jiffies - vif->aicwf_hw->stats.last_tx);
	sinfo->rx_bytes = vif->net_stats.rx_bytes;
	sinfo->tx_bytes = vif->net_stats.tx_bytes;
	sinfo->tx_packets = vif->net_stats.tx_packets;
	sinfo->rx_packets = vif->net_stats.rx_packets;
	sinfo->signal = (s8)cfm.rssi;
	sinfo->rxrate.nss = 1;

	switch (rx_vect1->ch_bw) {
	case PHY_CHNL_BW_20:
		sinfo->rxrate.bw = RATE_INFO_BW_20;
		break;
	case PHY_CHNL_BW_40:
		sinfo->rxrate.bw = RATE_INFO_BW_40;
		break;
	case PHY_CHNL_BW_80:
		sinfo->rxrate.bw = RATE_INFO_BW_80;
		break;
	case PHY_CHNL_BW_160:
		sinfo->rxrate.bw = RATE_INFO_BW_160;
		break;
	default:
		sinfo->rxrate.bw = RATE_INFO_BW_HE_RU;
		break;
	}

	switch (rx_vect1->format_mod) {
	case FORMATMOD_NON_HT:
	case FORMATMOD_NON_HT_DUP_OFDM:
		sinfo->rxrate.flags = 0;
		sinfo->rxrate.legacy = legrates_lut[rx_vect1->leg_rate].rate;
		break;
	case FORMATMOD_HT_MF:
	case FORMATMOD_HT_GF:
		sinfo->rxrate.flags = RATE_INFO_FLAGS_MCS;
		if (rx_vect1->ht.short_gi)
			sinfo->rxrate.flags |= RATE_INFO_FLAGS_SHORT_GI;
		sinfo->rxrate.mcs = rx_vect1->ht.mcs;
		break;
	case FORMATMOD_VHT:
		sinfo->rxrate.flags = RATE_INFO_FLAGS_VHT_MCS;
		if (rx_vect1->vht.short_gi)
			sinfo->rxrate.flags |= RATE_INFO_FLAGS_SHORT_GI;
		sinfo->rxrate.mcs = rx_vect1->vht.mcs;
		break;
	case FORMATMOD_HE_MU:
		sinfo->rxrate.he_ru_alloc = rx_vect1->he.ru_size;
		fallthrough;
	case FORMATMOD_HE_SU:
	case FORMATMOD_HE_ER:
		sinfo->rxrate.flags = RATE_INFO_FLAGS_HE_MCS;
		sinfo->rxrate.mcs = rx_vect1->he.mcs;
		sinfo->rxrate.he_gi = rx_vect1->he.gi_type;
		sinfo->rxrate.he_dcm = rx_vect1->he.dcm;
		break;
	default:
		return -EINVAL;
	}
	sinfo->filled |=
		(BIT_ULL(NL80211_STA_INFO_INACTIVE_TIME) |
		 BIT_ULL(NL80211_STA_INFO_RX_BYTES64) | BIT_ULL(NL80211_STA_INFO_TX_BYTES64) |
		 BIT_ULL(NL80211_STA_INFO_RX_PACKETS) | BIT_ULL(NL80211_STA_INFO_TX_PACKETS) |
		 BIT_ULL(NL80211_STA_INFO_SIGNAL) | BIT_ULL(NL80211_STA_INFO_RX_BITRATE));
	return 0;
}

/*
 * @get_station: get station information for the station identified by @mac
 */
static int aicwf_cfg80211_get_station(struct wiphy *wiphy,
				      struct wireless_dev *wdev,
				      const u8 *mac,
				      struct station_info *sinfo)
{
	struct net_device *dev = wdev->netdev;
	struct aicwf_vif *vif = netdev_priv(dev);
	struct aicwf_sta *sta = NULL;

	if (vif->sta.ap && ether_addr_equal(vif->sta.ap->mac_addr, mac))
		sta = vif->sta.ap;
	if (sta) {
		aicwf_convert_sta_flags((u32)atomic_read(&vif->drv_conn_state),
					sinfo);
		aicwf_fill_bss_param(sinfo, vif);
		return aicwf_fill_station_info(sta, vif, sinfo);
	}

	return -ENOENT;
}

/*
 * @dump_station: dump station callback -- resume dump at index @idx
 */
static int aicwf_cfg80211_dump_station(struct wiphy *wiphy,
				       struct wireless_dev *wdev, int idx, u8 *mac,
				       struct station_info *sinfo)
{
	struct net_device *dev = wdev->netdev;
	struct aicwf_vif *aicwf_vif = netdev_priv(dev);
	struct cfg80211_bss *bss = NULL;
	const struct cfg80211_bss_ies *ies;
	const u8 *tim = NULL;

	if (idx == 0) {
		bss = cfg80211_get_bss(wiphy, NULL, aicwf_vif->sta.bssid,
				       aicwf_vif->sta.ssid, aicwf_vif->sta.ssid_len,
				       dev->ieee80211_ptr->conn_bss_type,
				       IEEE80211_PRIVACY_ANY);
		if (bss) {
			aicwf_vif->sta.capability = bss->capability;
			aicwf_vif->sta.b_interval = bss->beacon_interval;
			rcu_read_lock();
			ies = rcu_dereference(bss->beacon_ies);
			if (ies && ies->len > 0) {
				tim = cfg80211_find_ie(WLAN_EID_TIM,
						       ies->data, ies->len);
				if (tim && tim[1] >= 2)
					aicwf_vif->sta.dtim_peroid = *(tim + 3);
			}
			rcu_read_unlock();
			cfg80211_put_bss(wiphy, bss);
		}
		memcpy(mac, aicwf_vif->sta.bssid, ETH_ALEN);
		return aicwf_cfg80211_get_station(wiphy, wdev, mac, sinfo);
	}
	return -ENOENT;
}

static struct cfg80211_ops aicwf_cfg80211_ops = {
	.add_virtual_intf = aicwf_cfg80211_add_iface,
	.del_virtual_intf = aicwf_cfg80211_del_iface,
	.change_virtual_intf = aicwf_cfg80211_change_iface,
	.scan = aicwf_cfg80211_scan,
	.connect = aicwf_cfg80211_connect,
	.disconnect = aicwf_cfg80211_disconnect,
	.add_key = aicwf_cfg80211_add_key,
	.get_key = aicwf_cfg80211_get_key,
	.del_key = aicwf_cfg80211_del_key,
	.set_default_key = aicwf_cfg80211_set_default_key,
	.set_default_mgmt_key = aicwf_cfg80211_set_default_mgmt_key,
	.change_station = aicwf_cfg80211_change_station,
	.mgmt_tx = aicwf_cfg80211_mgmt_tx,
	.set_wiphy_params = aicwf_cfg80211_set_wiphy_params,
	.set_txq_params = aicwf_cfg80211_set_txq_params,
	.set_tx_power = aicwf_cfg80211_set_tx_power,
	.get_station = aicwf_cfg80211_get_station,
	.dump_station = aicwf_cfg80211_dump_station,
	.remain_on_channel = aicwf_cfg80211_remain_on_channel,
	.cancel_remain_on_channel = aicwf_cfg80211_cancel_remain_on_channel,
	.dump_survey = aicwf_cfg80211_dump_survey,
	.get_channel = aicwf_cfg80211_get_channel,
	.update_ft_ies = aicwf_cfg80211_update_ft_ies,
	.set_cqm_rssi_config = aicwf_cfg80211_set_cqm_rssi_config,
	.external_auth = aicwf_cfg80211_external_auth,
};

/*
 * Init/Exit functions
 */
static void aicwf_wdev_unregister(struct aicwf_hw *aicwf_hw)
{
	struct aicwf_vif *aicwf_vif, *tmp;

	rtnl_lock();
	/* ndo_stop still needs TX, RX and firmware confirmations. */
	cfg80211_shutdown_all_interfaces(aicwf_hw->wiphy);
	wiphy_lock(aicwf_hw->wiphy);
	aicwf_sdio_quiesce(aicwf_hw->sdiodev);
	aicwf_platform_off(aicwf_hw);
	aicwf_cmd_mgr_deinit(aicwf_hw->cmd_mgr);
	list_for_each_entry_safe(aicwf_vif, tmp, &aicwf_hw->vifs, list)
		aicwf_cfg80211_del_iface(aicwf_hw->wiphy, &aicwf_vif->wdev);
	wiphy_unlock(aicwf_hw->wiphy);
	rtnl_unlock();
}

static void aicwf_set_vers(struct aicwf_hw *aicwf_hw)
{
	u32 vers = aicwf_hw->version_cfm.version_lmac;

	snprintf(aicwf_hw->wiphy->fw_version, sizeof(aicwf_hw->wiphy->fw_version),
		 "%d.%d.%d.%d", (vers & (0xff << 24)) >> 24,
		 (vers & (0xff << 16)) >> 16, (vers & (0xff << 8)) >> 8,
		 (vers & (0xff << 0)) >> 0);
}

static void aicwf_reg_notifier(struct wiphy *wiphy,
			       struct regulatory_request *request)
{
	struct aicwf_hw *aicwf_hw = wiphy_priv(wiphy);
	int ret;

	/* cfg80211 has already applied the rules to this wiphy's channels. */
	ret = aicwf_send_me_chan_config_req(aicwf_hw);
	if (ret)
		cfg80211_shutdown_all_interfaces(wiphy);
}

/*
 *
 */

int aicwf_ic_system_init(struct aicwf_hw *aicwf_hw)
{
	u32 mem_addr;
	struct dbg_mem_read_cfm rd_mem_addr_cfm;

	mem_addr = 0x40500000;

	if (aicwf_send_dbg_mem_read_req(aicwf_hw, mem_addr, &rd_mem_addr_cfm))
		return -1;

	aicwf_hw->chip_id = (u8)(rd_mem_addr_cfm.memdata >> 16);

	if (aicwf_send_dbg_mem_read_req(aicwf_hw, 0x00000020, &rd_mem_addr_cfm)) {
		dev_err(aicwf_hw->dev, "[0x00000020] rd fail\n");
		return -1;
	}
	aicwf_hw->chip_sub_id = (u8)(rd_mem_addr_cfm.memdata);

	dev_dbg(aicwf_hw->dev, "chip_id=%x, chip_sub_id=%x!!\n", aicwf_hw->chip_id,
		aicwf_hw->chip_sub_id);

	if (aicwf_platform_on(aicwf_hw))
		return -1;
	return 0;
}

int aicwf_ic_rf_init(struct aicwf_hw *aicwf_hw)
{
	struct mm_set_rf_calib_cfm cfm;
	int ret = 0;

	ret = aic_chip_set_rf_config(aicwf_hw, &cfm);
	if (ret)
		return -1;
	return 0;
}

/**
 * aicwf_task - Process the TX hardware queues
 * @data: Driver private data passed to the tasklet
 */
static void aicwf_task(unsigned long data)
{
	struct aicwf_hw *aicwf_hw = (struct aicwf_hw *)data;

	spin_lock_bh(&aicwf_hw->tx_lock);
	aicwf_hwq_process_all(aicwf_hw);
	spin_unlock_bh(&aicwf_hw->tx_lock);
}

static void aicwf_wakeup_sources_deinit(struct aicwf_hw *aicwf_hw)
{
	wakeup_source_unregister(aicwf_hw->ws_tx);
	wakeup_source_unregister(aicwf_hw->ws_rx);
	wakeup_source_unregister(aicwf_hw->ws_irqrx);
	wakeup_source_unregister(aicwf_hw->ws_pwrctrl);
	wakeup_source_unregister(aicwf_hw->ws_scan);
	aicwf_hw->ws_tx = NULL;
	aicwf_hw->ws_rx = NULL;
	aicwf_hw->ws_irqrx = NULL;
	aicwf_hw->ws_pwrctrl = NULL;
	aicwf_hw->ws_scan = NULL;
}

static int aicwf_wakeup_sources_init(struct aicwf_hw *aicwf_hw)
{
	aicwf_hw->ws_tx = wakeup_source_register(aicwf_hw->dev, "aicwf-tx");
	if (!aicwf_hw->ws_tx)
		goto err;

	aicwf_hw->ws_rx = wakeup_source_register(aicwf_hw->dev, "aicwf-rx");
	if (!aicwf_hw->ws_rx)
		goto err;

	aicwf_hw->ws_irqrx = wakeup_source_register(aicwf_hw->dev, "aicwf-irq-rx");
	if (!aicwf_hw->ws_irqrx)
		goto err;

	aicwf_hw->ws_pwrctrl = wakeup_source_register(aicwf_hw->dev, "aicwf-pwrctrl");
	if (!aicwf_hw->ws_pwrctrl)
		goto err;

	aicwf_hw->ws_scan = wakeup_source_register(aicwf_hw->dev, "aicwf-scan");
	if (aicwf_hw->ws_scan)
		return 0;

err:
	aicwf_wakeup_sources_deinit(aicwf_hw);
	return -ENOMEM;
}

int aicwf_cfg80211_init(struct aicwf_plat *aicwf_plat, void **platform_data)
{
	struct aicwf_hw *aicwf_hw;
	int ret = 0;
	struct wiphy *wiphy;
	struct aicwf_vif *vif;
	int i;
	struct mm_get_fw_version_cfm fw_version = {};
	size_t fw_version_len;
	struct mm_get_mac_addr_cfm mac_addr_cfm __aligned(2) = {};
	struct mm_set_stack_start_cfm set_start_cfm;

	/* create a new wiphy for use with cfg80211 */
	pr_debug("sizeof(struct aicwf_hw):%d\n",
		 (int)sizeof(struct aicwf_hw));
	wiphy = wiphy_new(&aicwf_cfg80211_ops, sizeof(struct aicwf_hw));

	if (!wiphy) {
		dev_err(aicwf_platform_get_dev(aicwf_plat),
			"failed to create new wiphy\n");
		ret = -ENOMEM;
		goto err_out;
	}

	aicwf_hw = wiphy_priv(wiphy);
	aicwf_hw->wiphy = wiphy;
	aicwf_hw->plat = aicwf_plat;
	aicwf_hw->dev = aicwf_platform_get_dev(aicwf_plat);
	aicwf_hw->sdiodev = aicwf_plat->sdiodev;
	aicwf_hw->chip_ops = aic_chip_ops_select(aicwf_hw->sdiodev->chipid);
	aicwf_defrag_init(aicwf_hw);
	aicwf_plat->sdiodev->aicwf_hw = aicwf_hw;
	aicwf_hw->cmd_mgr = &aicwf_plat->sdiodev->cmd_mgr;
	aicwf_hw->mod_params = &aicwf_mod_params;
	aicwf_plat_userconfig_init(aicwf_hw);
	aicwf_hw->tcp_pacing_shift = 7;
	atomic_set(&aicwf_hw->scan_activity_held, 0);
	spin_lock_init(&aicwf_hw->scan_lock);

	INIT_LIST_HEAD(&aicwf_hw->vifs);
	mutex_init(&aicwf_hw->reg_lock);
	init_completion(&aicwf_hw->chan_config_complete);
	aicwf_hw->tx_power_limit = S8_MAX;
	mutex_init(&aicwf_hw->mutex);
	spin_lock_init(&aicwf_hw->tx_lock);
	spin_lock_init(&aicwf_hw->cb_lock);

	tasklet_init(&aicwf_hw->task, aicwf_task, (unsigned long)aicwf_hw);

	ret = aicwf_wakeup_sources_init(aicwf_hw);
	if (ret)
		goto err_cache;
	ret = aicwf_init_aic(aicwf_hw);
	if (ret)
		goto err_cache;

	ret = aicwf_bus_start(aicwf_hw->sdiodev->bus_if);
	if (ret)
		goto err_cache;

	ret = aic_chip_fw_download(aicwf_hw);
	if (ret)
		goto err_cache;
	ret = aicwf_sdio_fw_started(aicwf_hw->sdiodev);
	if (ret)
		goto err_cache;

	/* set device pointer for wiphy */
	set_wiphy_dev(wiphy, aicwf_hw->dev);

	/* Create cache to allocate sw_txhdr */
	aicwf_hw->sw_txhdr_cache = KMEM_CACHE(aicwf_sw_txhdr, 0);
	if (!aicwf_hw->sw_txhdr_cache) {
		wiphy_err(wiphy, "Cannot allocate cache for sw TX header\n");
		ret = -ENOMEM;
		goto err_cache;
	}

	aicwf_hw->vif_started = 0;

	for (i = 0; i < NX_VIRT_DEV_MAX + NX_REMOTE_STA_MAX; i++)
		aicwf_hw->avail_idx_map |= BIT_ULL(i);

	aicwf_hwq_init(aicwf_hw);

	for (i = 0; i < NX_NB_TXQ; i++)
		aicwf_hw->txq[i].idx = TXQ_INACTIVE;

	/*
	 * Initialize RoC element pointer to NULL, indicate that RoC can be started
	 */
	aicwf_hw->roc_elem = NULL;

	wiphy->mgmt_stypes = aicwf_default_mgmt_stypes;

	/* init ic system */
	ret = aicwf_ic_system_init(aicwf_hw);
	if (ret)
		goto err_lmac_reqs;

	ret = aic_chip_set_stack_start(aicwf_hw, &set_start_cfm);
	if (ret)
		goto err_lmac_reqs;

	pr_debug("is 5g support = %d, vendor_info = 0x%02X\n",
		 set_start_cfm.is_5g_support, set_start_cfm.vendor_info);
	aicwf_hw->band_5g_support = set_start_cfm.is_5g_support;
	aicwf_hw->vendor_info = set_start_cfm.vendor_info;

	ret = aicwf_send_get_fw_version_req(aicwf_hw, &fw_version);
	if (ret)
		goto err_lmac_reqs;
	if (fw_version.fw_version_len > sizeof(fw_version.fw_version)) {
		dev_err(aicwf_hw->dev, "invalid firmware version length: %u\n",
			fw_version.fw_version_len);
		ret = -EBADMSG;
		goto err_lmac_reqs;
	}
	dev_info(aicwf_hw->dev, "firmware version: %.*s\n",
		 (int)fw_version.fw_version_len, fw_version.fw_version);
	fw_version_len = min_t(size_t, fw_version.fw_version_len,
			       sizeof(wiphy->fw_version) - 1);
	memcpy(wiphy->fw_version, fw_version.fw_version, fw_version_len);
	wiphy->fw_version[fw_version_len] = '\0';
	fw_version_len = min_t(size_t, fw_version.fw_version_len,
			       sizeof(aicwf_hw->fw_version) - 1);
	memcpy(aicwf_hw->fw_version, fw_version.fw_version, fw_version_len);
	aicwf_hw->fw_version[fw_version_len] = '\0';

	memcpy(aicwf_hw->he_capa, aicwf_he_capa, sizeof(aicwf_he_capa));
	aicwf_hw->bands[NL80211_BAND_2GHZ] = aicwf_band_2ghz;
	memcpy(aicwf_hw->channels_2ghz, aicwf_2ghz_channels,
	       sizeof(aicwf_2ghz_channels));
	aicwf_hw->bands[NL80211_BAND_2GHZ].channels = aicwf_hw->channels_2ghz;
	ieee80211_set_sband_iftype_data(&aicwf_hw->bands[NL80211_BAND_2GHZ],
					aicwf_hw->he_capa);
	wiphy->bands[NL80211_BAND_2GHZ] = &aicwf_hw->bands[NL80211_BAND_2GHZ];
	if (aicwf_hw->band_5g_support) {
		aicwf_hw->bands[NL80211_BAND_5GHZ] = aicwf_band_5ghz;
		memcpy(aicwf_hw->channels_5ghz, aicwf_5ghz_channels,
		       sizeof(aicwf_5ghz_channels));
		aicwf_hw->bands[NL80211_BAND_5GHZ].channels = aicwf_hw->channels_5ghz;
		ieee80211_set_sband_iftype_data(&aicwf_hw->bands[NL80211_BAND_5GHZ],
						aicwf_hw->he_capa);
		wiphy->bands[NL80211_BAND_5GHZ] = &aicwf_hw->bands[NL80211_BAND_5GHZ];
	}

	wiphy->interface_modes = BIT(NL80211_IFTYPE_STATION);

	wiphy->flags |= WIPHY_FLAG_HAS_REMAIN_ON_CHANNEL;

	wiphy->max_remain_on_channel_duration = aicwf_hw->mod_params->roc_dur_max;
	wiphy->features |= NL80211_FEATURE_SK_TX_STATUS |
			   NL80211_FEATURE_VIF_TXPOWER;
	wiphy->features |= NL80211_FEATURE_SAE;

	wiphy->reg_notifier = aicwf_reg_notifier;
	wiphy->signal_type = CFG80211_SIGNAL_TYPE_MBM;
	aicwf_enable_wapi(aicwf_hw);
	wiphy->cipher_suites = aicwf_cipher_suites;
	wiphy->n_cipher_suites = ARRAY_SIZE(aicwf_cipher_suites);
	aicwf_hw->ext_capa[0] = WLAN_EXT_CAPA1_EXT_CHANNEL_SWITCHING;
	aicwf_hw->ext_capa[7] = WLAN_EXT_CAPA8_OPMODE_NOTIF;
	wiphy->extended_capabilities = aicwf_hw->ext_capa;
	wiphy->extended_capabilities_mask = aicwf_hw->ext_capa;
	wiphy->extended_capabilities_len = ARRAY_SIZE(aicwf_hw->ext_capa);

	/* init ic rf */
	ret = aicwf_ic_rf_init(aicwf_hw);
	if (ret)
		goto err_lmac_reqs;

	ret = aicwf_send_get_macaddr_req(aicwf_hw, &mac_addr_cfm);
	if (ret)
		goto err_lmac_reqs;

	if (is_valid_ether_addr(mac_addr_cfm.mac_addr)) {
		ether_addr_copy(wiphy->perm_addr, mac_addr_cfm.mac_addr);
		dev_dbg(aicwf_hw->dev, "using EFUSE MAC address %pM\n",
			wiphy->perm_addr);
	} else {
		eth_random_addr(wiphy->perm_addr);
		dev_warn(aicwf_hw->dev,
			 "invalid EFUSE MAC address, using random address %pM\n",
			 wiphy->perm_addr);
	}

	/* Reset FW */
	ret = aicwf_send_reset(aicwf_hw);
	if (ret)
		goto err_lmac_reqs;

	ret = aicwf_send_version_req(aicwf_hw, &aicwf_hw->version_cfm);
	if (ret)
		goto err_lmac_reqs;
	aicwf_set_vers(aicwf_hw);

	ret = aicwf_handle_dynparams(aicwf_hw, aicwf_hw->wiphy);
	if (ret)
		goto err_lmac_reqs;

	/* Set parameters to firmware */
	ret = aicwf_send_me_config_req(aicwf_hw);
	if (ret)
		goto err_lmac_reqs;

	ret = wiphy_register(wiphy);
	if (ret) {
		wiphy_err(wiphy, "Could not register wiphy device\n");
		goto err_register_wiphy;
	}

	/* Do not expose an interface until the effective limits are confirmed. */
	wiphy_lock(wiphy);
	ret = aicwf_send_me_chan_config_req(aicwf_hw);
	wiphy_unlock(wiphy);
	if (ret)
		goto err_add_interface;

	*platform_data = aicwf_hw;

	rtnl_lock();

	/* Add an initial station interface */
	vif = aicwf_interface_add(aicwf_hw, "wlan%d", NET_NAME_UNKNOWN,
				  NL80211_IFTYPE_STATION, NULL);

	rtnl_unlock();

	if (!vif) {
		wiphy_err(wiphy, "Failed to instantiate a network device\n");
		ret = -ENOMEM;
		goto err_add_interface;
	}

	pr_debug("new interface create %s\n", vif->ndev->name);

	return 0;

err_add_interface:
	aicwf_wdev_unregister(aicwf_hw);
	wiphy_unregister(aicwf_hw->wiphy);
err_register_wiphy:
err_lmac_reqs:
err_cache:
	aicwf_sdio_quiesce(aicwf_hw->sdiodev);
	aicwf_platform_off(aicwf_hw);
	aicwf_cmd_mgr_deinit(aicwf_hw->cmd_mgr);
	aicwf_defrag_deinit(aicwf_hw);
	kmem_cache_destroy(aicwf_hw->sw_txhdr_cache);
	aicwf_wakeup_sources_deinit(aicwf_hw);
	aicwf_plat->sdiodev->aicwf_hw = NULL;
	wiphy_free(wiphy);
err_out:
	return ret;
}

void aicwf_cfg80211_deinit(struct aicwf_hw *aicwf_hw)
{
	struct mm_set_stack_start_cfm set_start_cfm;

	if (aicwf_hw->sdiodev->bus_if->state != BUS_DOWN_ST)
		aicwf_send_set_stack_start_req(aicwf_hw, 0, 0, 0, 0, &set_start_cfm);

	aicwf_hw->fwlog_en = 0;

	aicwf_wdev_unregister(aicwf_hw);
	wiphy_unregister(aicwf_hw->wiphy);
	aicwf_defrag_deinit(aicwf_hw);
	kmem_cache_destroy(aicwf_hw->sw_txhdr_cache);
	aicwf_wakeup_sources_deinit(aicwf_hw);
	aicwf_hw->sdiodev->aicwf_hw = NULL;
	wiphy_free(aicwf_hw->wiphy);
}

static int __init aicwf_mod_init(void)
{
	return aicwf_sdio_register();
}

static void __exit aicwf_mod_exit(void)
{
	aicwf_sdio_exit();
}

module_init(aicwf_mod_init);
module_exit(aicwf_mod_exit);

MODULE_DESCRIPTION(RW_DRV_DESCRIPTION);
MODULE_AUTHOR(RW_DRV_COPYRIGHT " " RW_DRV_AUTHOR);
MODULE_LICENSE("GPL");
